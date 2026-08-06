/**
 * WebSocket Client Module for ESP-MIAO Audio Transmission
 *
 * Matches the ESP32 firmware (esp-miao v0.9.0) wire behavior:
 *   - ONE persistent WebSocket connection, reused across wake sessions.
 *   - Per-wake session: audio_start (text) -> PCM binary frames -> audio_end.
 *   - audio_end is sent ONLY on early (VAD silence) stop; on max duration
 *     the server finalizes from audio_start's expected_bytes.
 *   - Server replies are handled asynchronously (logged); sending never
 *     blocks waiting for a response.
 *
 * Thread model: all session calls come from the capture loop thread; the
 * IXWebSocket I/O thread drives the socket and the async message callback.
 */

#include "ws_client.h"

#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXWebSocketSendData.h>
#include <ixwebsocket/IXNetSystem.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <thread>

static const int CONNECT_TIMEOUT_MS = 3000;

static std::string g_server_url;
static std::string g_device_id;
static std::unique_ptr<ix::WebSocket> g_ws;
static std::atomic<bool> g_initialized{false};
static std::atomic<bool> g_session_open{false};

static std::string time_str() {
    time_t now = time(NULL);
    struct tm* t = localtime(&now);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec);
    return std::string(buf);
}

// Async server-response sink. Mirrors the ESP32 firmware's
// handle_server_action: the reply is consumed on the I/O thread and logged,
// never awaited by the capture loop.
static void on_server_message(const std::string& msg) {
    if (msg.find("\"type\":\"time_sync\"") != std::string::npos ||
        msg.find("\"type\": \"time_sync\"") != std::string::npos) {
        return;
    }
    printf("[WebSocket][%s] Server response: %s\n", time_str().c_str(), msg.c_str());
}

static std::unique_ptr<ix::WebSocket> make_ws() {
    auto ws = std::make_unique<ix::WebSocket>();
    ws->setUrl(g_server_url);
    ws->setPingInterval(5); // keep-alive, mirrors ESP32 ping_interval_sec=5
    ws->setOnMessageCallback([](const ix::WebSocketMessagePtr& msg) {
        switch (msg->type) {
            case ix::WebSocketMessageType::Open:
                printf("[WebSocket][%s] Connected\n", time_str().c_str());
                break;
            case ix::WebSocketMessageType::Message:
                if (!msg->str.empty()) on_server_message(msg->str);
                break;
            case ix::WebSocketMessageType::Error:
                printf("[WebSocket][%s] ERROR: %s (HTTP %d)\n",
                       time_str().c_str(), msg->errorInfo.reason.c_str(),
                       msg->errorInfo.http_status);
                break;
            case ix::WebSocketMessageType::Close:
                printf("[WebSocket][%s] Closed (code %d)\n",
                       time_str().c_str(), msg->closeInfo.code);
                break;
            default:
                break;
        }
    });
    return ws;
}

// Tear down any stale socket and bring the connection up with a bounded
// wait. Returns true only when the WebSocket reports ReadyState::Open.
static bool ensure_connected() {
    if (!g_initialized) return false;

    if (g_ws && g_ws->getReadyState() == ix::ReadyState::Open) {
        return true;
    }

    if (g_ws) {
        g_ws->stop();
        g_ws.reset();
    }
    g_ws = make_ws();
    g_ws->start();

    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(CONNECT_TIMEOUT_MS);
    while (std::chrono::steady_clock::now() < deadline) {
        ix::ReadyState st = g_ws->getReadyState();
        if (st == ix::ReadyState::Open) return true;
        if (st == ix::ReadyState::Closed) break; // hard failure, retry next call
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    printf("[WebSocket] Connect timeout after %d ms\n", CONNECT_TIMEOUT_MS);
    return false;
}

void ws_client_init(const std::string& server_url, const std::string& device_id) {
    ix::initNetSystem();
    g_server_url = server_url;
    g_device_id  = device_id;
    g_initialized = true;
    printf("[WebSocket] Init (url: %s, device: %s)\n",
           server_url.c_str(), device_id.c_str());
    ensure_connected();
}

void ws_client_cleanup() {
    if (g_ws) {
        g_ws->stop();
        g_ws.reset();
    }
    g_session_open.store(false);
    g_initialized = false;
    ix::uninitNetSystem();
    printf("[WebSocket] Cleaned up\n");
}

bool ws_client_is_connected() {
    return g_initialized && g_ws &&
           g_ws->getReadyState() == ix::ReadyState::Open;
}

bool ws_session_begin(float confidence, int total_samples) {
    if (!g_initialized) {
        printf("[WebSocket] ERROR: not initialized\n");
        return false;
    }
    if (g_session_open.load()) {
        printf("[WebSocket] ERROR: session already open\n");
        return false;
    }
    if (!ensure_connected()) {
        printf("[WebSocket] ERROR: not connected, cannot start session\n");
        return false;
    }

    char start_msg[512];
    snprintf(start_msg, sizeof(start_msg),
        "{\"type\":\"audio_start\",\"device_id\":\"%s\",\"timestamp\":%ld,"
        "\"payload\":{\"audio_format\":\"pcm_16k_16bit\",\"transfer_mode\":\"binary\","
        "\"total_samples\":%d,\"confidence\":%.2f}}",
        g_device_id.c_str(), (long)time(NULL) * 1000, total_samples, confidence);

    auto r = g_ws->sendUtf8Text(std::string(start_msg));
    if (!r.success) {
        printf("[WebSocket] ERROR: failed to send audio_start\n");
        return false;
    }
    g_session_open.store(true);
    printf("[WebSocket][%s] Sent audio_start (%d samples, conf %.2f)\n",
           time_str().c_str(), total_samples, confidence);
    return true;
}

bool ws_session_send_audio(const uint8_t* audio_data, size_t audio_size) {
    if (!g_session_open.load() || !g_ws || !audio_data || audio_size == 0) {
        return false;
    }
    auto r = g_ws->sendBinary(
        ix::IXWebSocketSendData((const char*)audio_data, audio_size));
    return r.success;
}

void ws_session_end(bool early_end) {
    if (!g_session_open.load()) return;
    g_session_open.store(false);

    if (early_end) {
        char end_msg[256];
        snprintf(end_msg, sizeof(end_msg),
            "{\"type\":\"audio_end\",\"device_id\":\"%s\",\"timestamp\":%ld}",
            g_device_id.c_str(), (long)time(NULL) * 1000);
        auto r = g_ws->sendUtf8Text(std::string(end_msg));
        if (!r.success) {
            printf("[WebSocket] ERROR: failed to send audio_end\n");
            return;
        }
        printf("[WebSocket][%s] Sent audio_end (early)\n", time_str().c_str());
    } else {
        printf("[WebSocket][%s] Session ended (max duration, no audio_end)\n",
               time_str().c_str());
    }
    // Fire-and-forget: the reply arrives on the I/O thread via on_server_message.
}

void ws_session_abort() {
    g_session_open.store(false);
    printf("[WebSocket] Session aborted\n");
}

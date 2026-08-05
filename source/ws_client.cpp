/**
 * WebSocket Client Module for ESP-MIAO Audio Transmission
 *
 * Uses IXWebSocket (C++ library) to stream PCM audio to the ESP-MIAO server.
 * Two API styles:
 *   - ws_send_audio(): one-shot batch (legacy callers)
 *   - ws_session_begin/send_audio/end: streaming with early audio_end
 *
 * Both styles are thread-safe by design: no shared mutable WebSocket state.
 * The session API assumes a single owner thread; do not call begin/send/end
 * from multiple threads concurrently.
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
#include <future>
#include <memory>
#include <string>
#include <thread>

static std::string g_server_url;
static bool g_initialized = false;

struct Session {
    std::unique_ptr<ix::WebSocket> ws;
    std::shared_ptr<std::promise<std::string>> response_promise;
    std::shared_future<std::string> response_future;
    std::atomic<bool> promise_fulfilled{false};
    std::string device_id;
};
static Session g_session;

static std::string time_str() {
    time_t now = time(NULL);
    struct tm* t = localtime(&now);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec);
    return std::string(buf);
}

static void session_reset() {
    if (g_session.ws) {
        g_session.ws->stop();
        g_session.ws.reset();
    }
    g_session.promise_fulfilled.store(false);
    g_session.response_promise.reset();
    g_session.response_future = std::shared_future<std::string>();
    g_session.device_id.clear();
}

void ws_client_init(const std::string& server_url) {
    ix::initNetSystem();
    g_server_url = server_url;
    g_initialized = true;
    printf("[WebSocket] Initialized (url: %s)\n", server_url.c_str());
}

void ws_client_cleanup() {
    session_reset();
    g_initialized = false;
    ix::uninitNetSystem();
    printf("[WebSocket] Cleaned up\n");
}

// ---------------------------------------------------------------------------
// One-shot batch send (legacy) — built on the streaming session
// ---------------------------------------------------------------------------
WsResult ws_send_audio(const uint8_t* audio_data, size_t audio_size,
                       float confidence, const std::string& device_id) {
    WsResult result = {false, ""};
    if (!g_initialized || !audio_data || audio_size == 0) {
        printf("[WebSocket] ERROR: not initialized or empty audio\n");
        return result;
    }
    if (!ws_session_begin(confidence, (int)(audio_size / 2), device_id)) {
        return result;
    }
    if (!ws_session_send_audio(audio_data, audio_size)) {
        ws_session_abort();
        return result;
    }
    return ws_session_end();
}

// ---------------------------------------------------------------------------
// Streaming session
// ---------------------------------------------------------------------------
bool ws_session_begin(float confidence, int total_samples,
                      const std::string& device_id) {
    if (!g_initialized) {
        printf("[WebSocket] ERROR: not initialized\n");
        return false;
    }
    if (g_session.ws) {
        printf("[WebSocket] ERROR: session already open\n");
        return false;
    }

    g_session.ws = std::make_unique<ix::WebSocket>();
    g_session.ws->setUrl(g_server_url);
    g_session.ws->disableAutomaticReconnection();
    g_session.ws->setPingInterval(0);
    g_session.ws->disablePerMessageDeflate();
    g_session.device_id = device_id;

    g_session.response_promise = std::make_shared<std::promise<std::string>>();
    g_session.response_future = g_session.response_promise->get_future().share();
    g_session.promise_fulfilled.store(false);

    char start_msg[512];
    snprintf(start_msg, sizeof(start_msg),
        "{\"type\":\"audio_start\",\"device_id\":\"%s\",\"timestamp\":%ld,"
        "\"payload\":{\"audio_format\":\"pcm_16k_16bit\",\"transfer_mode\":\"binary\","
        "\"total_samples\":%d,\"confidence\":%.2f}}",
        device_id.c_str(), (long)time(NULL) * 1000, total_samples, confidence);
    std::string start_json(start_msg);

    auto ws_ptr      = g_session.ws.get();
    auto promise_ptr = g_session.response_promise;
    auto flag_ptr    = &g_session.promise_fulfilled;

    g_session.ws->setOnMessageCallback(
        [ws_ptr, start_json, promise_ptr, flag_ptr](const ix::WebSocketMessagePtr& msg) {
            switch (msg->type) {
                case ix::WebSocketMessageType::Open:
                    printf("[WebSocket][%s] Connected to server\n", time_str().c_str());
                    {
                        auto r = ws_ptr->sendUtf8Text(start_json);
                        if (!r.success) {
                            printf("[WebSocket] ERROR: Failed to send audio_start\n");
                            if (!flag_ptr->exchange(true)) promise_ptr->set_value("");
                        } else {
                            printf("[WebSocket][%s] Sent audio_start\n", time_str().c_str());
                        }
                    }
                    break;
                case ix::WebSocketMessageType::Message:
                    printf("[WebSocket][%s] Received: %s\n",
                           time_str().c_str(), msg->str.c_str());
                    if (msg->str.find("\"type\":\"time_sync\"") != std::string::npos ||
                        msg->str.find("\"type\": \"time_sync\"") != std::string::npos) {
                        break;
                    }
                    if (!flag_ptr->exchange(true)) promise_ptr->set_value(msg->str);
                    break;
                case ix::WebSocketMessageType::Error:
                    printf("[WebSocket] ERROR: %s (retries: %d, HTTP: %d)\n",
                           msg->errorInfo.reason.c_str(),
                           (int)msg->errorInfo.retries,
                           msg->errorInfo.http_status);
                    if (!flag_ptr->exchange(true)) promise_ptr->set_value("");
                    break;
                case ix::WebSocketMessageType::Close:
                    printf("[WebSocket][%s] Connection closed (code: %d, reason: %s)\n",
                           time_str().c_str(),
                           msg->closeInfo.code,
                           msg->closeInfo.reason.c_str());
                    if (!flag_ptr->exchange(true)) promise_ptr->set_value("");
                    break;
                default:
                    break;
            }
        });

    g_session.ws->start();

    // Brief settle so Open fires before caller pumps audio. IXWebSocket's
    // I/O thread handles handshake; failures surface as binary send errors
    // or the Error/Close callbacks above.
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    return true;
}

bool ws_session_send_audio(const uint8_t* audio_data, size_t audio_size) {
    if (!g_session.ws || !audio_data || audio_size == 0) return false;
    auto r = g_session.ws->sendBinary(
        ix::IXWebSocketSendData((const char*)audio_data, audio_size),
        [](int current, int total) -> bool { return true; });
    if (!r.success) {
        printf("[WebSocket] ERROR: binary send failed (%zu bytes)\n", audio_size);
    }
    return r.success;
}

WsResult ws_session_end() {
    WsResult result = {false, ""};
    if (!g_session.ws) {
        printf("[WebSocket] ERROR: no active session\n");
        return result;
    }

    char end_msg[256];
    snprintf(end_msg, sizeof(end_msg),
        "{\"type\":\"audio_end\",\"device_id\":\"%s\",\"timestamp\":%ld}",
        g_session.device_id.c_str(), (long)time(NULL) * 1000);
    auto r = g_session.ws->sendUtf8Text(end_msg);
    if (!r.success) {
        printf("[WebSocket] ERROR: Failed to send audio_end\n");
    } else {
        printf("[WebSocket][%s] Sent audio_end\n", time_str().c_str());
    }

    auto status = g_session.response_future.wait_for(std::chrono::seconds(30));
    if (status == std::future_status::ready) {
        result.response = g_session.response_future.get();
        result.success = !result.response.empty();
    } else {
        printf("[WebSocket] Response timeout (30s)\n");
        result.success = false;
    }

    session_reset();
    printf("[WebSocket][%s] Session complete (success=%s)\n",
           time_str().c_str(), result.success ? "true" : "false");
    return result;
}

void ws_session_abort() {
    if (!g_session.ws) return;
    session_reset();
    printf("[WebSocket] Session aborted\n");
}

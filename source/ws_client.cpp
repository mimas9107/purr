/**
 * WebSocket Client Module for ESP-MIAO Audio Transmission
 *
 * Uses IXWebSocket (C++ library) to send PCM audio data to the
 * ESP-MIAO server. Replaces the previous libwebsockets (C) implementation.
 *
 * Key improvements over the old implementation:
 * - No busy-wait loops (uses std::promise/future)
 * - No global mutable state (each send creates a local WebSocket)
 * - No manual buffer management (IXWebSocket handles fragmentation)
 * - Thread-safe by design
 */

#include "ws_client.h"

#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXWebSocketSendData.h>
#include <ixwebsocket/IXNetSystem.h>

#include <cstdio>
#include <cstring>
#include <ctime>
#include <chrono>
#include <future>
#include <mutex>
#include <atomic>
#include <string>

// Module state
static std::string g_server_url;
static bool g_initialized = false;

// Helper: get current time string HH:MM:SS
static std::string time_str() {
    time_t now = time(NULL);
    struct tm* t = localtime(&now);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec);
    return std::string(buf);
}

void ws_client_init(const std::string& server_url) {
    ix::initNetSystem();
    g_server_url = server_url;
    g_initialized = true;
    printf("[WebSocket] Initialized (url: %s)\n", server_url.c_str());
}

void ws_client_cleanup() {
    g_initialized = false;
    ix::uninitNetSystem();
    printf("[WebSocket] Cleaned up\n");
}

WsResult ws_send_audio(const uint8_t* audio_data, size_t audio_size,
                       float confidence, const std::string& device_id) {
    WsResult result = {false, ""};

    if (!g_initialized) {
        printf("[WebSocket] ERROR: not initialized, call ws_client_init() first\n");
        return result;
    }

    if (!audio_data || audio_size == 0) {
        printf("[WebSocket] ERROR: audio_data is NULL or size is 0\n");
        return result;
    }

    int total_samples = audio_size / 2;  // 16-bit = 2 bytes per sample

    printf("[WebSocket][%s] Sending %zu bytes (%d samples, confidence=%.2f)...\n",
           time_str().c_str(), audio_size, total_samples, confidence);
    fflush(stdout);

    // Create a fresh WebSocket for this transaction
    ix::WebSocket ws;
    ws.setUrl(g_server_url);
    ws.disableAutomaticReconnection();  // Transaction mode: no auto-reconnect
    ws.setPingInterval(0);              // Short-lived: no heartbeat needed
    ws.disablePerMessageDeflate();      // PCM data doesn't compress well

    // Synchronization: promise/future to wait for server response
    std::promise<std::string> response_promise;
    auto response_future = response_promise.get_future();
    std::atomic<bool> promise_fulfilled{false};
    std::atomic<bool> audio_sent{false};

    // Build audio_start JSON message
    char start_msg[512];
    snprintf(start_msg, sizeof(start_msg),
        "{\"type\":\"audio_start\",\"device_id\":\"%s\",\"timestamp\":%ld,"
        "\"payload\":{\"audio_format\":\"pcm_16k_16bit\",\"transfer_mode\":\"binary\","
        "\"total_samples\":%d,\"confidence\":%.2f}}",
        device_id.c_str(), (long)time(NULL) * 1000, total_samples, confidence);

    std::string start_json(start_msg);

    // Capture audio data for the callback (data is valid for the lifetime of this function)
    const uint8_t* audio_ptr = audio_data;
    size_t audio_sz = audio_size;

    ws.setOnMessageCallback([&](const ix::WebSocketMessagePtr& msg) {
        switch (msg->type) {
            case ix::WebSocketMessageType::Open:
                printf("[WebSocket][%s] Connected to server\n", time_str().c_str());

                // Step 1: Send audio_start JSON
                {
                    auto send_result = ws.sendUtf8Text(start_json);
                    if (!send_result.success) {
                        printf("[WebSocket] ERROR: Failed to send audio_start\n");
                        if (!promise_fulfilled.exchange(true)) {
                            response_promise.set_value("");
                        }
                        return;
                    }
                    printf("[WebSocket][%s] Sent audio_start (%d samples)\n",
                           time_str().c_str(), total_samples);
                }

                // Step 2: Send binary audio data
                {
                    auto send_result = ws.sendBinary(
                        ix::IXWebSocketSendData((const char*)audio_ptr, audio_sz),
                        [&](int current, int total) -> bool {
                            printf("[WebSocket][%s] #%03d/%03d chunks\n",
                                   time_str().c_str(), current + 1, total);
                            return true;  // continue sending
                        }
                    );
                    if (send_result.success) {
                        printf("[WebSocket][%s] All audio sent! (%zu bytes)\n",
                               time_str().c_str(), audio_sz);
                        audio_sent.store(true);
                    } else {
                        printf("[WebSocket] ERROR: Failed to send audio data\n");
                        if (!promise_fulfilled.exchange(true)) {
                            response_promise.set_value("");
                        }
                    }
                }
                break;

            case ix::WebSocketMessageType::Message:
                printf("[WebSocket][%s] Received: %s\n",
                       time_str().c_str(), msg->str.c_str());

                // Skip time_sync messages, wait for action/play response
                if (msg->str.find("\"type\":\"time_sync\"") != std::string::npos ||
                    msg->str.find("\"type\": \"time_sync\"") != std::string::npos) {
                    printf("[WebSocket] TimeSync received, waiting for actual response...\n");
                    break;
                }

                // Got actual response
                if (!promise_fulfilled.exchange(true)) {
                    response_promise.set_value(msg->str);
                }
                break;

            case ix::WebSocketMessageType::Error:
                printf("[WebSocket] ERROR: %s (retries: %d, HTTP: %d)\n",
                       msg->errorInfo.reason.c_str(),
                       (int)msg->errorInfo.retries,
                       msg->errorInfo.http_status);
                if (!promise_fulfilled.exchange(true)) {
                    response_promise.set_value("");
                }
                break;

            case ix::WebSocketMessageType::Close:
                printf("[WebSocket][%s] Connection closed (code: %d, reason: %s)\n",
                       time_str().c_str(),
                       msg->closeInfo.code,
                       msg->closeInfo.reason.c_str());
                // If we haven't received a response yet, signal completion
                if (!promise_fulfilled.exchange(true)) {
                    response_promise.set_value("");
                }
                break;

            default:
                break;
        }
    });

    // Start connection (non-blocking: IXWebSocket manages its own I/O thread)
    ws.start();

    // Wait for server response (timeout: 30 seconds)
    auto status = response_future.wait_for(std::chrono::seconds(30));

    if (status == std::future_status::ready) {
        result.response = response_future.get();
        result.success = !result.response.empty();
    } else {
        printf("[WebSocket] Response timeout (30s)\n");
        result.success = false;
    }

    // Close connection
    ws.stop();

    printf("[WebSocket][%s] Transaction complete (success=%s)\n",
           time_str().c_str(), result.success ? "true" : "false");
    fflush(stdout);

    return result;
}

#ifndef WS_CLIENT_H
#define WS_CLIENT_H

/**
 * WebSocket Client Module for ESP-MIAO Audio Transmission
 *
 * Provides a clean C++ API for streaming PCM audio to the ESP-MIAO server
 * over WebSocket using IXWebSocket. Supports both:
 *   - One-shot batch send (legacy, simple)
 *   - Streaming send with early audio_end (matches esp-miao v0.9.0+)
 *
 * Usage (streaming):
 *   ws_client_init("ws://192.168.1.16:8000/ws/laptop_01");
 *   if (ws_session_begin(0.9f, 48000, "laptop_01")) {
 *       ws_session_send_audio(chunk, chunk_size);
 *       ws_session_send_audio(chunk, chunk_size);
 *       ws_session_end();
 *   }
 *   ws_client_cleanup();
 */

#include <string>
#include <cstdint>
#include <cstddef>

/**
 * Result of a WebSocket audio transmission
 */
struct WsResult {
    bool success;           // Whether the transmission completed successfully
    std::string response;   // Server response JSON string (empty on failure)
};

/**
 * Initialize the WebSocket client module.
 * Must be called once before any send calls.
 */
void ws_client_init(const std::string& server_url);

/**
 * Cleanup the WebSocket client module.
 */
void ws_client_cleanup();

/**
 * Send the full audio buffer in one shot (legacy/batch mode).
 * Creates a fresh WebSocket connection, sends audio_start + binary, waits
 * for response, closes. Blocks the caller.
 */
WsResult ws_send_audio(const uint8_t* audio_data, size_t audio_size,
                       float confidence, const std::string& device_id);

// --- Streaming session API (v1.4.0+) ---

/**
 * Open a streaming session: connect, send audio_start, ready for chunks.
 * Blocks until connection is established (or fails).
 *
 * @return true on success
 */
bool ws_session_begin(float confidence, int total_samples,
                      const std::string& device_id);

/**
 * Stream one audio chunk (binary frame). Must be called after
 * a successful ws_session_begin() and before ws_session_end().
 * Thread affinity: same thread as ws_session_begin().
 */
bool ws_session_send_audio(const uint8_t* audio_data, size_t audio_size);

/**
 * End the stream: send audio_end JSON, wait for server response, close.
 * Mirrors the batch-mode return value.
 */
WsResult ws_session_end();

/**
 * Abort the current stream without waiting for a response.
 * Safe to call from a signal handler; uses ws.stop().
 */
void ws_session_abort();

#endif // WS_CLIENT_H

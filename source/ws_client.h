#ifndef WS_CLIENT_H
#define WS_CLIENT_H

/**
 * WebSocket Client Module for ESP-MIAO Audio Transmission
 *
 * Provides a clean C++ API for sending audio data to the ESP-MIAO server
 * via WebSocket, using IXWebSocket library.
 *
 * Usage:
 *   ws_client_init("ws://192.168.1.16:8000/ws/laptop_01");
 *   WsResult result = ws_send_audio(data, size, 0.9f, "laptop_01");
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
 * Must be called once before any ws_send_audio() calls.
 *
 * @param server_url  Full WebSocket URL, e.g. "ws://192.168.1.16:8000/ws/laptop_01"
 */
void ws_client_init(const std::string& server_url);

/**
 * Cleanup the WebSocket client module.
 * Should be called once at program shutdown.
 */
void ws_client_cleanup();

/**
 * Send audio data to the ESP-MIAO server via WebSocket.
 *
 * This function is blocking: it creates a new WebSocket connection,
 * sends the audio data, waits for the server response, then closes
 * the connection (transaction mode).
 *
 * Thread-safe: each call creates its own WebSocket instance with no
 * shared mutable state.
 *
 * @param audio_data   Pointer to PCM 16kHz 16-bit mono audio data
 * @param audio_size   Size of audio data in bytes
 * @param confidence   Wake word detection confidence (0.0 - 1.0)
 * @param device_id    Device identifier string
 * @return WsResult    Success status and server response
 */
WsResult ws_send_audio(const uint8_t* audio_data, size_t audio_size,
                       float confidence, const std::string& device_id);

#endif // WS_CLIENT_H

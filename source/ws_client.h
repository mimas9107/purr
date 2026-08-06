#ifndef WS_CLIENT_H
#define WS_CLIENT_H

/**
 * WebSocket Client Module for ESP-MIAO Audio Transmission
 *
 * Wire behavior is aligned with the ESP32 firmware (esp-miao v0.9.0):
 *   - ONE persistent WebSocket connection, reused across wake sessions.
 *   - Per-wake session: audio_start (text) -> PCM binary frames -> audio_end.
 *   - audio_end is sent ONLY on early (VAD silence) stop; when the max
 *     duration is reached no marker is sent and the server finalizes the
 *     stream from audio_start's total_samples/expected_bytes.
 *   - Server replies are handled asynchronously (logged); the caller never
 *     blocks waiting for a response, so the capture loop never stalls.
 *
 * Usage:
 *   ws_client_init("ws://192.168.1.16:8000/ws/laptop_01", "laptop_01");
 *   if (ws_session_begin(0.9f, 48000)) {
 *       ws_session_send_audio(chunk, chunk_size);
 *       ws_session_send_audio(chunk, chunk_size);
 *       ws_session_end(false);          // max duration reached
 *   }
 *   ws_client_cleanup();
 */

#include <string>
#include <cstdint>
#include <cstddef>

/**
 * Initialize the module and open the persistent connection.
 * Bounded wait for the handshake; a failure here is non-fatal - the next
 * ws_session_begin() will retry the connection.
 */
void ws_client_init(const std::string& server_url, const std::string& device_id);

/** Cleanup: close the persistent connection and free resources. */
void ws_client_cleanup();

/** Whether the persistent connection is currently established. */
bool ws_client_is_connected();

/**
 * Open a streaming session: ensure the connection is up (reconnect if it
 * dropped) and send audio_start. Does not block for a server response.
 *
 * @return true when audio_start was accepted by the socket layer.
 */
bool ws_session_begin(float confidence, int total_samples);

/**
 * Stream one PCM chunk as a binary frame.
 * Must be called after a successful ws_session_begin() and before
 * ws_session_end()/ws_session_abort(). Same thread as ws_session_begin().
 */
bool ws_session_send_audio(const uint8_t* audio_data, size_t audio_size);

/**
 * Close the session.
 *
 * @param early_end true when the stream stopped early (VAD silence) -> an
 *        audio_end JSON marker is sent, mirroring the ESP32 firmware.
 *        false when the max duration was reached -> no marker is sent; the
 *        server finalizes from expected_bytes. Never blocks.
 */
void ws_session_end(bool early_end);

/** Abort the session without sending audio_end. Connection stays open. */
void ws_session_abort();

#endif // WS_CLIENT_H

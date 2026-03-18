# Changelog

All notable changes to this project will be documented in this file.

## [1.0.0] - 2026-03-18

### Added
- Wake word detection for "heymiaomiao" using Edge Impulse model
- SNR-based Voice Activity Detection (VAD) for robust audio capture at distance
- Audio gain control (default: 1.5x)
- WebSocket client using libwebsockets (C library) for sending audio to ESP-MIAO server
- Binary audio streaming (PCM 16kHz 16-bit mono) to server
- Support for recording 3 seconds of audio after wake word detection
- Server-side STT processing via Faster Whisper
- MQTT command dispatching based on ASR results

### Technical Details
- Audio device: plughw:1,7 (DMIC16kHz) - provides exact 16kHz sample rate
- WebSocket protocol: Binary transfer mode to ws://192.168.1.16:8000/ws/laptop_01
- Audio format: PCM 16-bit signed integer, 16kHz sample rate, mono
- Connection flow: 
  1. Client connects to WebSocket server
  2. Server sends time_sync message
  3. Client sends audio_start message with audio metadata
  4. Client streams binary audio data
  5. Server processes with Faster Whisper
  6. Server returns action response (relay_set, etc.)

### VAD Implementation History
- RMS-only: Basic threshold detection
- FFT-based: Failed due to robot noise in voice band (300-3400Hz)
- SNR-based: Best for distance - works reliably at 3m+

### Files
- `source/audio.cpp`: Main application with wake word, VAD, WebSocket client
- `config.json`: Server URL and device configuration
- `voice_client.py`: Python reference implementation
- `wakewords.sh`: Launch script
- `Makefile`: Build system with libwebsockets support

### Known Issues
- Previous binary transfer used incorrect WebSocket opcode (LWS_WRITE_TEXT instead of LWS_WRITE_BINARY)
- This caused "invalid opcode 11" errors from server
- Fixed by using LWS_WRITE_BINARY for audio data frames

### Dependencies
- libwebsockets-dev (C library, NOT libwebsocketpp)
- ALSA development libraries (libasound2-dev)
- Edge Impulse SDK (included as submodule)

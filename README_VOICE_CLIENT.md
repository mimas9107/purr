# ESP-MIAO Laptop Voice Client

A standalone wake word detection and voice command system for Linux that streams audio to an ESP-MIAO server for speech-to-text processing.

## Features

- **Wake Word Detection**: Detects "heymiaomiao" using Edge Impulse ML model
- **VAD (Voice Activity Detection)**: SNR-based detection works reliably at 3m+ distance
- **WebSocket Streaming**: Sends PCM audio to ESP-MIAO server via binary WebSocket
- **Command Execution**: Server processes speech and executes commands via MQTT

## Architecture

```
┌─────────────────┐    WebSocket     ┌─────────────────┐    MQTT     ┌─────────┐
│  Laptop Client  │ ──────────────>  │  ESP-MIAO RPi4 │ ──────────> │  Home   │
│  (this app)    │   binary audio   │   (Faster      │   commands  │  Auto   │
│                │ <──────────────  │    Whisper)    │             │         │
└─────────────────┘   JSON action   └─────────────────┘             └─────────┘
```

## Requirements

- Linux (tested on x86_64 Debian)
- ALSA development libraries: `sudo apt install libasound2-dev`
- libwebsockets (C library, NOT C++): `sudo apt install libwebsockets-dev`
- ESP-MIAO server running at `ws://192.168.1.16:8000/ws/laptop_01`

## Build

```bash
# Clean and build
make APP_AUDIO=1 clean
make APP_AUDIO=1 -j4

# Binary will be at: build/audio
```

## Usage

```bash
# Run with default settings
./build/audio plughw:1,7

# Run with voice client enabled
./build/audio plughw:1,7 --voice-client

# Options
# - plughw:1,7 = DMIC16kHz device (provides exact 16kHz sample rate)
# - --voice-client = enable WebSocket streaming to ESP-MIAO server
```

## Configuration

Edit `config.json` to configure:
- Server URL
- Device ID
- Recording duration
- Audio gain

## Audio Format

- Sample rate: 16kHz
- Bit depth: 16-bit signed integer (PCM)
- Channels: Mono
- Transfer mode: Binary WebSocket

## WebSocket Protocol

1. Client connects to `ws://192.168.1.16:8000/ws/laptop_01`
2. Server sends `time_sync` message
3. Client sends `audio_start` with metadata
4. Client streams binary PCM data
5. Server processes with Faster Whisper
6. Server returns `action` response

## VAD Implementation

Multiple VAD implementations were tested:
- **RMS-only**: Basic threshold detection
- **FFT-based**: Failed - robot noise in voice band
- **SNR-based** (current): Best for distance, works at 3m+

## Files

| File | Description |
|------|-------------|
| `source/audio.cpp` | Main application |
| `config.json` | Configuration |
| `voice_client.py` | Python reference |
| `wakewords.sh` | Launch script |
| `Makefile` | Build system |

## Troubleshooting

### "invalid opcode 11" error
- **Cause**: Using `LWS_WRITE_TEXT` instead of `LWS_WRITE_BINARY`
- **Fix**: Use `LWS_WRITE_BINARY` for audio data frames

### Server not receiving audio
- Check firewall: `sudo ufw allow 8000/tcp`
- Verify server is running: check RPi4 logs

### Poor VAD performance
- Adjust SNR threshold in source code
- Try different audio device

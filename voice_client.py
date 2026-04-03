#!/usr/bin/env python3
"""
Voice Client - WebSocket client for sending audio to ESP-MIAO server
Usage:
  cat audio.raw | ./voice_client.py
  or pipe directly from C++ program
"""

import asyncio
import json
import sys
import base64
import os
import time
import wave
from pathlib import Path
from websockets.asyncio.client import connect

# Load config
CONFIG_PATH = Path(__file__).parent / "config.json"
with open(CONFIG_PATH) as f:
    config = json.load(f)

SERVER_URL = config["server"]["url"]
DEVICE_ID = config["client"]["device_id"]
SAMPLE_RATE = config["audio"]["sample_rate"]
RECORD_DURATION = config["audio"]["record_duration_sec"]

# Audio directory for sounds
SOUND_DIR = Path(__file__).parent / ".." / "esp-miao" / "src" / "esp_miao" / "playsound"
if not SOUND_DIR.exists():
    SOUND_DIR = Path(__file__).parent / "playsound"


async def play_sound(filename: str):
    """Play a sound file using aplay."""
    sound_path = SOUND_DIR / filename
    if sound_path.exists():
        os.system(f"aplay -q {sound_path} 2>/dev/null &")
    else:
        print(f"[VoiceClient] Sound not found: {filename}")


async def send_audio_to_server(audio_data: bytes, confidence: float = 1.0):
    """Connect to WebSocket server and send audio in binary mode."""
    total_samples = len(audio_data) // 2  # 16-bit = 2 bytes per sample
    total_bytes = len(audio_data)

    print(
        f"[VoiceClient] Sending {total_bytes} bytes ({total_samples} samples), confidence={confidence}"
    )

    try:
        async with connect(SERVER_URL) as websocket:
            # Step 1: Send audio_start (JSON) to indicate binary transfer
            start_msg = {
                "type": "audio_start",
                "device_id": DEVICE_ID,
                "timestamp": int(time.time() * 1000),
                "payload": {
                    "audio_format": "pcm_16k_16bit",
                    "transfer_mode": "binary",
                    "total_samples": total_samples,
                    "confidence": confidence,
                },
            }
            await websocket.send(json.dumps(start_msg))
            print(
                f"[VoiceClient] Sent audio_start (binary mode, {total_samples} samples)"
            )

            # Step 2: Send raw binary audio
            await websocket.send(audio_data)
            print(f"[VoiceClient] Sent {total_bytes} bytes of binary audio")

            # Step 3: Wait for response (may receive time_sync first)
            response_data = None
            while True:
                try:
                    response = await asyncio.wait_for(websocket.recv(), timeout=30)
                    response_data = json.loads(response)
                    msg_type = response_data.get("type")

                    print(f"[VoiceClient] Received: {msg_type}")

                    # Skip time_sync, continue waiting for actual response
                    if msg_type == "time_sync":
                        print(
                            "[VoiceClient] Received TimeSync, waiting for actual response..."
                        )
                        continue

                    # Handle actual response (server already plays sound, so we just log it)
                    if msg_type == "play":
                        audio_file = response_data.get("payload", {}).get(
                            "audio", "completed.wav"
                        )
                        print(
                            f"[VoiceClient] Server played: {audio_file} (sound already played on server)"
                        )
                    elif msg_type == "action":
                        action = response_data.get("payload", {})
                        print(f"[VoiceClient] Action executed on server: {action}")
                        print(f"[VoiceClient] Sound already played on server)")
                    else:
                        print(f"[VoiceClient] Unknown response type: {msg_type}")

                    break  # Exit loop after receiving actual response

                except asyncio.TimeoutError:
                    print("[VoiceClient] Timeout waiting for server response")
                    break

            return response_data

    except asyncio.TimeoutError:
        print("[VoiceClient] Timeout waiting for server response")
        return None
    except Exception as e:
        print(f"[VoiceClient] Error: {e}")
        return None


async def main():
    """Main function - read audio from stdin and send to server."""
    print(f"[VoiceClient] Starting... (server: {SERVER_URL})")
    print(f"[VoiceClient] Waiting for audio data on stdin...")

    # Read audio data from stdin (PCM 16kHz 16-bit mono)
    audio_data = sys.stdin.buffer.read()

    if not audio_data:
        print("[VoiceClient] No audio data received")
        return

    print(f"[VoiceClient] Received {len(audio_data)} bytes of audio")

    # Send to server
    await send_audio_to_server(audio_data, confidence=0.9)


if __name__ == "__main__":
    asyncio.run(main())

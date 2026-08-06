#!/usr/bin/env bash
# Voice client mode - wake word + send audio to server via IXWebSocket
./build/audio plughw:1,0 --voice-client

# For debugging without voice client:
# ./build/audio plughw:1,7 --wake-label 'heymiaomiao' --wake-threshold 0.825 --snr-vad --gain 1.5

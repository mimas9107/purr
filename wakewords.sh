#!/usr/bin/env bash
# Voice client mode - wake word + send audio to server
#./build/audio plughw:1,7 --wake-label 'heymiaomiao' --wake-threshold 0.825 --snr-vad --gain 1.55 --voice-client --record-duration 3
#./build/audio plughw:1,7 --wake-label 'heymiaomiao' --wake-threshold 0.825 --snr-vad --gain 1.5 --record-duration 3


# For debugging without voice client:
# ./build/audio plughw:1,7 --wake-label 'heymiaomiao' --wake-threshold 0.825 --snr-vad --gain 1.5

#====
# 測試建議：
# 基準測試（現在的設定）[x]
#./build/audio plughw:1,7 --voice-client --chunk-size 8192 --ws-wait 20000
./build/audio plughw:1,7 --voice-client --chunk-size 4096 --ws-wait 5000

# 測試 16KB chunks [x] result: 曾發生核心傾印，也不穩定, 也是前3～4次成功傳送辨識, 後面4～6次會沒有辨識(沒有錄到？)
#./build/audio plughw:1,7 --voice-client --chunk-size 16384 --ws-wait 10000

# 測試 32KB chunks [x] result: ASR容易有雜訊, 反應速度有約略快一些, 就是容易辨識出奇怪的字.
#./build/audio plughw:1,7 --voice-client --chunk-size 32768 --ws-wait 5000

# 測試 64KB chunks [x] result: 不穩定, 也發生核心傾印, 看server與 執行檔 log容易停住, 有lws訊息會跳出來.
#./build/audio plughw:1,7 --voice-client --chunk-size 65536 --ws-wait 1000

# 極速測試（理論最快）[]
#./build/audio plughw:1,7 --voice-client --chunk-size 65536 --ws-wait 100

#觀察重點：
#- log 中 #000, #001... 的時間戳
#- 「All audio sent!」顯示的總時間
#- 傳送次數（12 → 6 → 3 → 2 chunks）
#- 是否有傳送失敗
#建議從大 chunk + 短等待開始測試，看伺服器能否跟上。

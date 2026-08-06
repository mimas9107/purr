---
name:          "README.md"
description:   "ESP-MIAO 筆電語音客戶端專案說明"
created_date:  "2026/03/18 12:00:00"
modified_date: "2026/08/06 13:45:00"
project_version: "1.5.1"
document_version: "1.0.2"
agent_sign: ['human/name', 'opencode/current_agent']
---
# ESP-MIAO 筆電語音客戶端: purr (取貓滿足的呼嚕叫聲)

一個獨立的喚醒詞偵測與語音指令系統，專為 Linux 設計，可將音訊傳送到 ESP-MIAO 伺服器進行語音轉文字處理。

## 功能特色

- **喚醒詞偵測**：使用 Edge Impulse 機器學習模型偵測「heymiaomiao」
- **語音活動偵測 (VAD)**：基於 SNR 的偵測方式，可在 3 公尺以上的距離可靠運作
- ** WebSocket 串流**：透過二進制 WebSocket 將 PCM 音訊傳送至 ESP-MIAO 伺服器
- **指令執行**：伺服器處理語音並透過 MQTT 執行指令

## 系統架構

```
┌─────────────────┐    WebSocket     ┌─────────────────┐    MQTT     ┌─────────┐
│  筆電客戶端     │ ──────────────>  │  ESP-MIAO RPi4 │ ──────────> │  智慧   │
│  (本程式)      │   二進制音訊     │   (Faster      │   指令     │  家庭   │
│                │ <──────────────  │    Whisper)    │            │  裝置   │
└─────────────────┘   JSON 動作回應  └─────────────────┘            └─────────┘
```

## 環境需求

- Linux（已於 x86_64 Debian 測試）
- ALSA 開發庫：`sudo apt install libasound2-dev`
- IXWebSocket 靜態庫 (包含 `-lz`, `-lpthread`)
- ESP-MIAO 伺服器需運行於 `ws://192.168.1.16:8000/ws/laptop_01`

## 編譯建置

```bash
# 清除並重新編譯
make APP_AUDIO=1 clean
make APP_AUDIO=1 -j4

# 執行檔位置：build/audio
```

## 使用方式

```bash
# 使用預設設定執行
./build/audio plughw:1,7

# 啟用語音客戶端功能
./build/audio plughw:1,7 --voice-client

# 參數說明
# - plughw:1,7 = DMIC16kHz 裝置（提供精確的 16kHz 取樣率）
# - --voice-client = 啟用 WebSocket 傳送到 ESP-MIAO 伺服器
```

### 命令列參數

```bash
./build/audio plughw:1,7 --voice-client [選項]

選項：
  --voice-client          啟用語音客戶端功能
  --record-duration <N>   喚醒後錄音時長 (秒)

Debug replay 選項（不需麥克風，<device> 參數會被忽略）：
  --debug-replay <wake.wav>  以已知答案 WAV 重放喚醒詞；隱含 --voice-client
  --debug-command <cmd.wav>  喚醒偵測後串流指令 WAV（16-bit PCM）
  --replay-selftest          驗證 WAV 載入/重採樣器後結束
```

### Debug replay 測試

不需麥克風即可對「VAD + classifier + 串流」全鏈路做已知答案驗證：

```bash
# 自檢：WAV 載入器（48kHz 立體正弦 → 16kHz 單聲道）
./build/audio dummy --replay-selftest

# 單次重放：喚醒詞 → 偵測 → 串流指令
./build/audio dummy --debug-replay audio_test/wake/correct/heymiaomiao.1.wav \
    --debug-command audio_test/cmd/correct/*.wav --wake-threshold 0.7
```

### 測試矩陣（run_replay_matrix.sh）

三條件 × 門檻 × 重複次的矩陣測試，輸出 `replay_test_logs/summary.csv`：

| 條件 | 喚醒 | 指令 | 預期 |
|------|------|------|------|
| 1 | 正確 | 正確指令 | 觸發 + 串流 |
| 2 | 正確 | 噪音 | 觸發 + 串流 |
| 3 | 錯誤 | 正確指令 | 不觸發 |

```bash
# 音檔放 audio_test/{wake/correct,wake/wrong,cmd/correct,cmd/noise}/*.wav
THRESHOLDS="0.5 0.6 0.7 0.8" REPEATS=3 SLEEP_BETWEEN=3 ./run_replay_matrix.sh
```

環境變數：`BIN`(預設 ./build/audio)、`DATA`(預設 audio_test)、`LOG`(預設 replay_test_logs)、`THRESHOLDS`、`REPEATS`、`SLEEP_BETWEEN`（節流，避免灌爆伺服器）。

## 設定檔

編輯 `config.json` 來設定：
- 伺服器網址
- 裝置 ID
- 錄音时长
- 音訊增益

## 音訊格式

- 取樣率：16kHz
- 位元深度：16 位元帶符號整數（PCM）
- 聲道：單聲道
- 傳輸模式：二進制 WebSocket

## WebSocket 通訊協定

### 連接模式：持久連線串流交易模式（Persistent Streaming Transaction Mode）

本客戶端與 ESP32 firmware 行為一致（esp-miao v0.9.0）：
- **單一持久 WebSocket 連線**，跨多個喚醒 session 重複使用；斷線時於下次 session 自動重連
- 喚醒後**邊錄邊送**：每個 slice 以 1000-sample binary frame 送出
- 偵測到尾部靜音（MAE+ZCR，≈192ms）即發送 `audio_end` 提前結束
- 若語音未完，仍受 `--record-duration` 上限保護（預設 3 秒）；達上限不送 `audio_end`，由伺服器依 `expected_bytes` 收尾
- 伺服器回應非同步處理，capture loop 永不阻塞

### 傳輸流程

1. **連線**：啟動時建立並維持 `ws://192.168.1.16:8000/ws/laptop_01`（5 秒 ping keep-alive）
2. **時間同步**：伺服器傳送 `time_sync` 訊息
3. **喚醒後傳送**：
   - 客戶端傳送 `audio_start` 包含元資料（信心度為實際偵測值）
   - 客戶端逐 frame 串流二進制 PCM 資料
   - 連續尾部靜音（MAE+ZCR）→ 客戶端發送 `audio_end`（或達到最大時長）
   - 伺服器使用 Faster Whisper 處理
   - 伺服器回傳 `action` 動作回應（非同步 log）
4. **結束**：session 關閉，連線保持以供下次喚醒

### 傳輸參數

| 參數 | 預設值 | 說明 |
|------|--------|------|
| 錄音時長上限 | 3 秒 | 可用 `--record-duration` 調整 |
| 切片大小 | `EI_CLASSIFIER_SLICE_SIZE` 樣本 | 由 Edge Impulse 模型決定 |
| 傳輸幀長 | 1000 samples (≈ 62.5ms) | `STREAM_CHUNK_SAMPLES` |
| MAE 靜音門檻 | 800 | int16 絕對平均 |
| ZCR 靜音門檻 | 0.10 | 過零率 |
| 早結束靜音幀數 | 3 frames (≈ 192ms) | 連續低於門檻 |
| 早結束最小保護 | 10 frames (≈ 640ms) | 避免喚醒詞尾音誤觸發 |
| 連線等待 | 3 秒 | 握手失敗非致命，下次 session 重試 |

> **註**：自 1.3.0 起採用 `IXWebSocket`，不再需要應用層設定分塊傳輸，故移除了 `--chunk-size` 和 `--ws-wait` 設定。
> **註**：自 1.4.0 起改為串流模式，並對齊 esp-miao v0.9.0 的 `audio_end` 早結束協議。
> **註**：自 1.5.0 起改為持久連線，串流 VAD 升級為 MAE+ZCR 並對齊 ESP32 幀粒度。
> **註**：自 1.5.1 起 `ensure_connected()` 不再因起始 `Closed` 即時中斷 poll，真正等待至 Open 或 3 秒 deadline，連線失敗率歸零（詳見 `docs/2026-08-06-ws-connect-fix-report.md`）。

## VAD 實作历程

- **RMS 僅用**：基本門檻偵測
- **FFT 基礎**：失敗 — 機器噪音位於語音頻段內
- **SNR 基礎**（目前使用）：最適合遠距離，在 3 公尺處可正常運作

## 檔案說明

| 檔案 | 說明 |
|------|------|
| `source/audio.cpp` | 主程式 |
| `source/ws_client.cpp` | WebSocket 客戶端實作 |
| `source/ws_client.h` | WebSocket 客戶端介面 |
| `config.json` | 設定檔 |
| `voice_client.py` | Python 參考實作 |
| `wakewords.sh` | 啟動腳本 |
| `run_replay_matrix.sh` | Debug replay 測試矩陣腳本 |
| `Makefile` | 編譯系統 |

## 疑難排解

### 出現「invalid opcode 11」錯誤
- **原因**：過去使用文字而非二進制方式傳送。
- **解決**：在 1.3.0 改用 `IXWebSocket` 後已改直接使用 `sendBinary`，避免此問題發生。

### 多次喚醒後伺服器回應為「silence/noise」
- **原因**：之前的 WebSocket 狀態不一致問題。
- **解決**：1.3.0 完全重寫底層，每次發送會創建獨立 WebSocket instance，不再有狀態污染影響。

### 喚醒偵測正常但串流連線失敗（`Failed reading HTTP status line` / connect timeout）
- **原因**：1.5.0 矩陣確認伺服器 async WS handler 同步呼叫 `ollama.generate`（esp-miao `intent.py:118`）阻塞事件迴圈；esp-miao **v0.10.0（commit `436d4ec`）已將 LLM 移入 executor 根治**。殘餘連線失敗為客戶端 `ensure_connected()` poll 讀到起始 `Closed` 即時中斷所致（1.5.1 修復）。
- **解決**：本客戶端 1.5.1 修正 poll 等待邏輯後，完整矩陣 660 trials 連線失敗率歸零（串流 100%）。

### 伺服器未收到完整音訊
- 檢查防火牆：`sudo ufw allow 8000/tcp`
- 確認網路穩定：檢查 RPi4 日誌中的「96000/96000 bytes」
- 確認客戶端顯示「All audio sent!」

### VAD 偵測效果不佳
- 調整原始碼中的 SNR 門檻值
- 嘗試其他音訊裝置

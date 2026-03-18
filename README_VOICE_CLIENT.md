# ESP-MIAO 筆電語音客戶端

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
- libwebsockets（C 語言庫，非 C++）：`sudo apt install libwebsockets-dev`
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

1. 客戶端連線至 `ws://192.168.1.16:8000/ws/laptop_01`
2. 伺服器傳送 `time_sync` 訊息
3. 客戶端傳送 `audio_start` 包含元資料
4. 客戶端串流二進制 PCM 資料
5. 伺服器使用 Faster Whisper 處理
6. 伺服器回傳 `action` 動作回應

## VAD 實作历程

- **RMS 僅用**：基本門檻偵測
- **FFT 基礎**：失敗 — 機器噪音位於語音頻段內
- **SNR 基礎**（目前使用）：最適合遠距離，在 3 公尺處可正常運作

## 檔案說明

| 檔案 | 說明 |
|------|------|
| `source/audio.cpp` | 主程式 |
| `config.json` | 設定檔 |
| `voice_client.py` | Python 參考實作 |
| `wakewords.sh` | 啟動腳本 |
| `Makefile` | 編譯系統 |

## 疑難排解

### 出現「invalid opcode 11」錯誤
- **原因**：使用 `LWS_WRITE_TEXT` 而非 `LWS_WRITE_BINARY`
- **解決**：音訊資料須使用 `LWS_WRITE_BINARY`

### 伺服器未收到音訊
- 檢查防火牆：`sudo ufw allow 8000/tcp`
- 確認伺服器正在執行：檢查 RPi4 日誌

### VAD 偵測效果不佳
- 調整原始碼中的 SNR 門檻值
- 嘗試其他音訊裝置

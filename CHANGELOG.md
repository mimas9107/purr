---
name:          "CHANGELOG.md"
description:   "專案變更日誌"
created_date:  "2026/03/18 12:00:00"
modified_date: "2026/08/05 10:00:00"
project_version: "1.4.0"
document_version: "1.0.0"
agent_sign: ['human/name', 'opencode/current_agent']
---
# 變更日誌

本專案的所有重要變更都會記錄在此文件中。

## [1.4.0] - 2026-08-05
### 傳輸架構變更
- **真實串流模式**：從「先累積 96KB 再一次性送出」改為「邊錄邊送」。每次喚醒後建立一條 WebSocket 連線，每個音訊 slice 立刻以 binary frame 送至伺服器。
- **對齊 esp-miao v0.9.0 `audio_end` 協議**：當偵測到連續尾部靜音（≥12 slices ≈ 300ms）時主動發送 `audio_end`，讓伺服器提前結束串流處理；最大時長仍為 `--record-duration` 設定（預設 3 秒）。
- **信心度修正**：喚醒詞信心度由寫死 `0.9` 改為實際偵測值（`result.classification[heymiaomiao].value`），透過 `audio_start.payload.confidence` 送出。

### 模組化
- **新增 `ws_session_*` API**：`ws_client.h` 增 `ws_session_begin / send_audio / end / abort`，分離「建立連線 / 串流 / 結束」三階段；`ws_send_audio` 仍保留為一次性 API，向下相容。
- **簡化傳輸執行緒模型**：移除 detached worker thread 與 96KB 緩衝區 malloc，改由主音訊迴圈直接驅動串流；結束時才在 detached thread 等待伺服器回應，避免 ASR+LLM 延遲卡住音訊擷取。

### 串流 VAD
- 在既有的 SNR/RMS VAD 基礎上加入尾部靜音計數器；前 6 slices 為最小保護（避免誤觸喚醒詞尾音），之後連續 12 slices 低於 `vad.rms_threshold` 即觸發早結束。
- 偵測器使用既有 `last_vad_rms`，不增加 FFT/ZCR 計算成本（ponytail：使用最便宜的已計算訊號；如需更精確再升級為 MAE+ZCR）。

### 技術變更
- `g_wake_confidence` 為新增 `std::atomic<float>`，在 `classify_current_buffer` 寫入，供 `ws_session_begin` 讀取。
- `STREAM_VAD_SILENCE_SLICES = 12`（≈ 300-400ms，依 `EI_CLASSIFIER_SLICE_SIZE`）、`STREAM_VAD_MIN_SLICES = 6` 為新增常數。
- 移除 `/tmp/voice_client_audio.raw` 暫存檔與相關 fopen 邏輯（不再需要本地緩衝）。

## [1.3.0] - 2026-04-09
### 架構變更
- **替換 WebSocket 函式庫**：將原本基於 C 語言的 `libwebsockets` 替換為更現代、執行緒安全的 C++ `IXWebSocket`，大幅減少了程式碼複雜度並提高穩定性。
- **WebSocket 模組化**：將 WebSocket 處理邏輯從 `audio.cpp` 抽離到獨立的 `source/ws_client.h` 和 `source/ws_client.cpp` 模組中。

### WebSocket 穩定性改進
- **解決 Data Races 問題**：不再依賴全域的 `mutex`、`atomic` 及 `g_ws_wsi` 處理連線狀態。每個 WebSocket 呼叫現在獨立運作，天然支持 thread-safe。
- **無忙碌等待**：移除舊有無效率的忙碌等待 (`service_ws` / `usleep`)，改以 C++ 的 `std::promise` 與 `std::future` 以阻擋方式乾淨等待非同步結果。
- **移除分塊限制**：IXWebSocket 內建完善的 Fragmentation 處理機制，不再需要應用層手動分塊傳輸，也因此移除了 `--chunk-size` 和 `--ws-wait` 參數。支援更大、更穩定的傳輸內容。

### 建置系統變更
- **依賴升級**：專案從依賴系統的 `libwebsockets` 改為靜態連結 `IXWebSocket` (包含 `-lixwebsocket`, `-lz`, `-lpthread`)。

## [1.2.0] - 2026-03-24
opencode -s ses_2e1d8f4adffeGdvKDd8jz7dhm1
### 架構變更
- **交易模式**：從持久連接改為每次喚醒後建立新連接、傳送後立即關閉
- **非同步傳輸**：WebSocket 傳輸在獨立執行緒中進行，不阻塞主執行緒
- **傳輸排程**：如果前一次傳輸仍在進行中，會跳過新的傳輸（避免並發衝突）

### WebSocket 穩定性改進
- **動態緩衝區**：根據 chunk_size 動態配置傳送緩衝區
- **每連線獨立計數器**：chunk_idx 改為結構成員，避免跨連線衝突
- **Chunk 大小邊界檢查**：加入 4096-65536 範圍限制
- **Mutex 保護**：所有 WebSocket 全域變數加入 mutex 保護
- **Keep-alive 設定**：加入 ka_time/ka_interval/ka_probes 參數

### 錯誤處理
- **ALSA Overflow 復原**：WebSocket 傳輸期間可能發生 EPIPE，加入自動復原機制
- **Silent Close**：移除多餘的連線關閉日誌，減少控制台輸出

### 技術變更
- 新增 `g_ws_thread_running` 原子變數追蹤傳輸狀態
- 新增 `close_ws_connection()` 優雅關閉函數
- 新增 `ensure_ws_buffer_size()` 動態緩衝區管理
- ws_callback_data 結構新增 chunk_idx 和 chunk_size 成員
- 使用 std::recursive_mutex 保護連線管理

### 傳輸參數變更
- 預設分塊大小：從 8192 改為 4096 bytes

## [1.1.0] - 2026-03-19

### 效能優化
- **持久 WebSocket 連接**：從每次傳送都創建/銷毀連接，改為保持單一持久連接
- **分塊大小增加**：從 4096 bytes/塊 增至 8192 bytes/塊，減少傳送次數（96000 bytes 需 12 次而非 24 次）
- **自動重連機制**：連接斷線時自動偵測並重新連接

### 穩定性改進
- 解決了多次喚醒後 WebSocket 傳送失敗的問題
- 接近 ESP32 的流暢體驗：即使網路延遲較高也能穩定傳送
- 完整傳送率從間歇性失敗提升至 100%

### 技術變更
- 新增全域變數：`g_ws_context`、`g_ws_wsi`、`g_ws_connected`
- 新增函數：`ensure_ws_connection()`、`service_ws()`、`cleanup_ws_connection()`
- `send_audio_to_server()` 改用持久連接模式
- 連接只在程式結束時銷毀，不再每次傳送後關閉

### 傳輸效能（96000 bytes 音訊）
- 分塊大小：8192 bytes
- 傳送次數：12 次
- 預估傳輸時間：6-9 秒（取決於網路延遲）

## [1.0.0] - 2026-03-18

### 新增功能
- 使用 Edge Impulse 模型進行「heymiaomiao」喚醒詞偵測
- 基於 SNR 的語音活動偵測 (VAD)，支援遠距離音訊擷取
- 音訊增益控制（預設：1.5 倍）
- 使用 libwebsockets（C 語言庫）作為 WebSocket 客戶端，將音訊傳送至 ESP-MIAO 伺服器
- 二進制音訊串流（PCM 16kHz 16 位元單聲道）傳送至伺服器
- 支援在喚醒詞偵測後錄製 3 秒音訊
- 伺服器端透過 Faster Whisper 進行語音轉文字處理
- 根據語音辨識結果透過 MQTT 發送指令

### 技術細節
- 音訊裝置：plughw:1,7 (DMIC16kHz) — 提供精確的 16kHz 取樣率
- WebSocket 通訊協定：二進制傳輸模式，目標為 ws://192.168.1.16:8000/ws/laptop_01
- 音訊格式：PCM 16 位元帶符號整數、16kHz 取樣率、單聲道
- 連線流程：
  1. 客戶端連線至 WebSocket 伺服器
  2. 伺服器傳送 time_sync 訊息
  3. 客戶端傳送 audio_start 訊息包含音訊元資料
  4. 客戶端串流二進制音訊資料
  5. 伺服器使用 Faster Whisper 處理
  6. 伺服器回傳動作回應（如 relay_set）

### VAD 實作演進
- RMS 僅用：基本門檻偵測
- FFT 基礎：失敗 — 機器噪音位於語音頻段 (300-3400Hz) 內
- SNR 基礎：最適合遠距離 — 在 3 公尺處可正常運作

### 相關檔案
- `source/audio.cpp`：主程式，包含喚醒詞偵測、VAD、WebSocket 客戶端
- `config.json`：伺服器網址與裝置設定
- `voice_client.py`：Python 參考實作
- `wakewords.sh`：啟動腳本
- `Makefile`：建置系統，已加入 libwebsockets 支援

### 已知問題
- 之前的二進制傳輸使用了錯誤的 WebSocket 操作碼（使用 LWS_WRITE_TEXT 而非 LWS_WRITE_BINARY）
- 這導致伺服器出現「invalid opcode 11」錯誤
- 已修復：音訊資料框架改用 LWS_WRITE_BINARY

### 開發依賴
- libwebsockets-dev（C 語言庫，非 libwebsocketpp）
- ALSA 開發庫（libasound2-dev）
- Edge Impulse SDK（以子模組方式包含）

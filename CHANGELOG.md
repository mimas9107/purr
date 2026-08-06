---
name:          "CHANGELOG.md"
description:   "專案變更日誌"
created_date:  "2026/03/18 12:00:00"
modified_date: "2026/08/06 13:45:00"
project_version: "1.5.1"
document_version: "1.0.2"
agent_sign: ['human/name', 'opencode/current_agent']
---
# 變更日誌

本專案的所有重要變更都會記錄在此文件中。

## [1.5.1] - 2026-08-06
### WebSocket 連線 poll 競態修復
- **根因**：`ensure_connected()`（`source/ws_client.cpp:88`）於 `start()` 後立即 poll `getReadyState()`，首次讀取可能為 IXWebSocket 的初始 `Closed`（I/O 執行緒尚未轉入 Connecting/Open）；原 `if (st == Closed) break` 讓 poll 立即跳出 → 誤印「Connect timeout after 3000 ms」（實際毫秒）並回傳失敗，但 socket 仍在背景連線。約 12% trial（78/660）的 session 連線因此被提早 abort，對應 server 端 78 個 `ConnectionClosedError`（accepted 但 TimeSync 送不出，後果非成因）。
- **修正**：刪除 poll 的 `Closed` 即時中斷，改為真正等待至 `Open` 或 3 秒 deadline。
- **驗證**（esp-miao v0.10.0, 本機, `SLEEP_BETWEEN=1` 高負載）：完整矩陣 660 trials 串流 **100%**（v1 43–69% → v2 84–87% → 1.5.1 100%）；0 session 失敗；server 0 例外；誤導 timeout log 全數消失；收尾 clean Close(1000)。喚醒偵測維持不變（cond3：27/9/0/0）。
- **附**：esp-miao 已於 v0.10.0（commit `436d4ec`）將 LLM 呼叫移出事件迴圈並加入 garbage filter。完整報告見 `docs/2026-08-06-ws-connect-fix-report.md`。

## [1.5.0] - 2026-08-06
### 串流 VAD 重寫（對齊 ESP32 firmware v0.9.0）
- **MAE+ZCR 靜音偵測**：捨棄既有 RMS 尾部靜音計數，改用 Mean Absolute Energy + Zero Crossing Rate，與 ESP32 `AudioStreamer::is_silence_` 同構（`is_stream_silence()`）。
- **幀長重構**：每個 slice（4000 samples）改以 `STREAM_CHUNK_SAMPLES=1000`（≈62.5ms）的 binary frame 送出，靜音判定粒度對齊 ESP32（1024 samples @ 64ms）。
- **參數**：`STREAM_VAD_MAE_THRESHOLD=800`（int16 絕對平均）、`STREAM_VAD_ZCR_THRESHOLD=0.10`、最小保護 `STREAM_VAD_MIN_FRAMES=10`（≈640ms，防喚醒詞尾音截斷）、早結束 `STREAM_VAD_SILENCE_FRAMES=3`（≈192ms）。

### WebSocket 客戶端重寫（長連線，對齊 ESP32）
- **單一持久連線**：從「每次喚醒新建/關閉連線」改為一條長連線跨多個喚醒 session 重複使用，與 ESP32 firmware 行為一致；斷線時於下次 `ws_session_begin()` 自動重連。
- **有界連線等待**：`CONNECT_TIMEOUT_MS=3000`，握手失敗為非致命，下次 session 重試。
- **keep-alive**：`setPingInterval(5)`（對齊 ESP32 `ping_interval_sec=5`）。
- **非同步回應**：伺服器回應在 I/O 執行緒消費並 log，capture loop 永不等待回應而阻塞（移除 `std::promise/future`）。
- **`audio_end` 語意明確化**：`ws_session_end(early_end)` — 僅 VAD 早結束時送 `audio_end`；達最大時長不送 marker，由伺服器依 `audio_start` 的 `expected_bytes` 收尾。
- **API 簡化**：移除 `WsResult` 與一次性 `ws_send_audio()`；`ws_session_begin` 改帶 `(confidence, total_samples)`（device_id 移入 `ws_client_init`），新增 `ws_client_is_connected()`。

### Debug replay 測試模式（不需麥克風）
- **`--debug-replay <wake.wav>`**：以已知答案 WAV 餵入 VAD+classifier+串流全鏈路（隱含 `--voice-client`）；跳過 ALSA 初始化、adaptive/SNR VAD 校準與 signal handler。
- **`--debug-command <cmd.wav>`**：喚醒偵測後串流指令檔（最後一 slice 補零）。
- **`--replay-selftest`**：`load_wav_pcm16()` 自我檢查（48kHz 立體正弦 → 16kHz 單聲道驗證）。
- **`load_wav_pcm16()`**：PCM16 WAV 讀取，任意取樣率線性重採樣至 16kHz、多聲道 downmix。
- **`run_replay_matrix.sh`**：3 條件（正確喚醒+正確指令 / 正確喚醒+噪音 / 錯誤喚醒+正確指令）× 門檻 × 重複次的矩陣測試；輸出 `replay_test_logs/summary.csv` + per-trial log。

### 實驗結果（2026-08-06，660 trials，本機 esp-miao server）
- **喚醒偵測**：正確喚醒於門檻 0.5–0.8 皆 100% TP（cond1 45/45、cond2 75/75）；錯誤喚醒 FP 隨門檻遞減：0.5→27/45、0.6→9/45、0.7 與 0.8→0/45。錯誤檔 `heymiaomiao.19`（score 0.58–0.67）與 `.31/.32`（≈0.53）為主要假喚醒來源，`.115/.116` 永不觸發。**建議操作點：0.7**（100% TP / 0 FP）。
- **傳輸鏈路**：session 一旦建立，314/314 binary stream 於伺服器端 byte 完整（與 `expected_bytes` 完全對齊）— 連線即 100% 可靠。
- **連線不穩根因**：連線失敗全部發生於 accept 之前（client 顯示 `Failed reading HTTP status line`），源自伺服器端 async handler 內**同步呼叫 `ollama.generate`** 阻塞 uvicorn 事件迴圈 2–8 秒（esp-miao `intent.py:118`），非本客戶端缺陷。
- **附帶發現**：喚醒詞尾音會混入串流污染 ASR（如「打開動」「好」等幻聽），Whisper base 對 TTS 亦易幻聽。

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

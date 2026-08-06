---
name:          "MEMOIR.md"
description:   "專案開發回憶錄與技術決策記錄"
created_date:  "2026/06/18 10:00:00"
modified_date: "2026/08/06 11:17:00"
project_version: "1.5.0"
document_version: "1.0.1"
agent_sign: ['human/name', 'opencode/current_agent']
---
# 專案回憶錄 (MEMOIR)

## 技術決策記錄

### 2026-08-06: Debug replay 矩陣實測 + 持久連線 + MAE+ZCR VAD
- **原因**：ESP32 端在 RPi4 上「連線不穩」的投訴無法在本機複現，需要一個不需要麥克風的已知答案重放管道，才能離線量化喚醒門檻與串流完整性。
- **做法**：實作 `--debug-replay/--debug-command/--replay-selftest`（WAV→16k mono 重採樣，餵入 VAD+classifier+串流全鏈路），再以 `run_replay_matrix.sh` 跑 660 trials（3 條件 × 4 門檻 × 重複）。
- **結論**：
  - 喚醒偵測：正確喚醒於 0.5–0.8 全 100% TP；錯誤喚醒 FP 0.5→27、0.6→9、0.7+→0。操作點定 **0.7**。
  - 鏈路：session 建立後 314/314 binary stream byte 完整 — 連線即 100%。
  - **連線不穩根因在伺服器不在客戶端**：esp-miao async handler 同步呼叫 `ollama.generate`（intent.py:118）阻塞 uvicorn 事件迴圈 2–8 秒，期間新連線無法 accept（`Failed reading HTTP status line`）。RPi4 CPU 慢使影響更明顯。
- **結果**：purr 端改為持久連線（5s ping、3s 有界等待、斷線自動重連）+ 串流 VAD 升級 MAE+ZCR 對齊 ESP32 幀粒度。伺服器端修復（LLM 丟 executor）需另開提案給 esp-miao 團隊。

### 2026-08-05: 串流模式 + 對齊 esp-miao v0.9.0 `audio_end`
- **原因**：esp-miao 從 v0.6.0 改為即時串流（避免 96KB buffer OOM），到 v0.9.0 加上 `audio_end` 提前結束機制；purr v1.3.0 仍維持「先累積 96KB 再送」的一次性模式，雖然功能正常，但吃不到早結束紅利、信心度也寫死。
- **結果**：改為主迴圈邊錄邊送 binary slice；尾部靜音 12 slices 自動發 `audio_end`；信心度由 Edge Impulse 實際輸出。同步省下 96KB malloc 與 `/tmp` 暫存。

### 2026-04-09: 遷移至 IXWebSocket
- **原因**：`libwebsockets` 在處理多執行緒與非同步回調時過於複雜，且容易發生 Data Race。
- **結果**：改用 `IXWebSocket` 後，程式碼更簡潔，穩定性顯著提升。

### 2026-03-24: 引入交易模式 (Transaction Mode)
- **原因**：持久連線在不穩定網路下容易斷線且重連機制複雜。
- **結果**：改為每次喚醒後建立短連線，簡化了連線管理。

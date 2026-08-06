---
name:          "MEMOIR.md"
description:   "專案開發回憶錄與技術決策記錄"
created_date:  "2026/06/18 10:00:00"
modified_date: "2026/08/06 13:45:00"
project_version: "1.5.1"
document_version: "1.0.2"
agent_sign: ['human/name', 'opencode/current_agent']
---
# 專案回憶錄 (MEMOIR)

## 技術決策記錄

### 2026-08-06（二）：殘餘連線失敗根因 = `ensure_connected` poll 競態
- **原因**：esp-miao v0.10.0（commit `436d4ec`，LLM 移入 executor）後重跑矩陣，連線成功率從 v1 的 43–69% 升到 84–87%，但仍有 78/660（12%）session 失敗。交叉比對 client/server 時間軸：失敗 trial 的連線在 server 端已達「Device connected」（accept 成功）卻無 TimeSync 送出。
- **做法**：比對失敗時刻的 server connect/disconnect 序列，確認 78 筆 server `ConnectionClosedError` 與 78 筆 client session 失敗數量完全吻合（後果非成因）；再檢視 `ensure_connected()` 發現 `start()` 後第一次 `getReadyState()` 可能仍是 IXWebSocket 初始 `Closed`，`if (st == Closed) break` 讓 poll 立即跳出 → 誤印「Connect timeout」→ `stop()` abort 半開握手。
- **結果**：刪除 poll 的 `Closed` 即時中斷（1 行）。完整矩陣 660 trials 串流 100%、0 失敗、server 0 例外、誤導 timeout log 全消失。**教訓：非同步庫的初始 ready state 不代表連線失敗，poll 必須等 callback 或 deadline。**
- 附：log 中 99% trial 的「Connect timeout after 3000 ms」是此競態的誤導訊息，實際毫秒內即中斷。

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

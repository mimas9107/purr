---
name:          "2026-08-06-ws-connect-fix-report.md"
description:   "2026-08-06 WebSocket 連線修復完整報告（v1.5.0 → v1.5.1）"
created_date:  "2026/08/06 13:45:00"
modified_date: "2026/08/06 13:45:00"
project_version: "1.5.1"
document_version: "1.0.0"
agent_sign: ['human/name', 'opencode/current_agent']
---
# WebSocket 連線修復完整報告（2026-08-06）

## 背景與目標

在 purr v1.5.0 的 660-trial 重放矩陣中，定位到「session 建立後串流 100% 完整，但連線失敗率居高不下」的根因：esp-miao 伺服器 async WS handler 內同步呼叫 `ollama.generate`（intent.py:118）阻塞 uvicorn 事件迴圈，期間無法 accept 新連線。本報告記錄 esp-miao 修正後（v0.10.0）重跑矩陣，並追查殘餘 ~12% 連線失敗的完整過程與結果。

## esp-miao 伺服器修正後狀態

- **版本**：v0.10.0
- **commit**：`436d4ec881fda46e731b5e65f0338cd23bfb8015`（縮寫 `436d4ec`）
- **commit 訊息**：`feat(server): release v0.10.0, resolve WebSocket handshake block and add garbage filter`
- **提交時間**：2026-08-06 13:22:07 +08:00
- **修正內容**：
  - `handle_fallback_request`（app.py:134）與 `process_complete_audio`（app.py:276）的 `parse_intent_with_llm` 改以 `loop.run_in_executor(inference_executor, ...)` 執行；`inference_executor = ThreadPoolExecutor(max_workers=1)`（config.py:11）。**LLM 不再阻塞事件迴圈**。
  - 前置 commit `ee5374b fix(intent): enrich LLM prompt with device capability table` 與 v0.10.0 另含 garbage filter（`Garbage rejection: ...` log）。

## 實驗設定

- purr：v1.5.1（本報告版本）、esp-miao：v0.10.0、本機 `ws://127.0.0.1:8000/ws/laptop_01`
- 矩陣：3 條件 × 4 門檻（0.5/0.6/0.7/0.8）× 3 重複 = 660 trials，`SLEEP_BETWEEN=1`（高負載，比 v1/v2 的驗證更苛刻）→ `replay_test_logs_v4/`
- 對照組：
  - v1（esp-miao 修正前、purr v1.5.0）→ `replay_test_logs/`
  - v2（esp-miao v0.10.0、舊 ws_client）→ `replay_test_logs_v2/`

## 結果對比（串流成功率 = 觸發者中完成串流之比）

| 條件 | v1（server 修正前） | v2（server 修正，舊 client） | **v4（本修正）** |
|------|---------------------|-------------------------------|------------------|
| cond1 正確喚醒+指令 | 77/180（43%） | 157/180（87%） | **180/180（100%）** |
| cond2 正確喚醒+噪音 | 207/300（69%） | 252/300（84%） | **300/300（100%）** |
| cond3 錯誤喚醒（誤觸發者） | 30/36（83%） | 29/36（81%） | **36/36（100%）** |
| session 連線失敗 | — | 78/660（12%） | **0/660** |
| server ASGI 例外 | — | 78 | **0** |
| 誤導「Connect timeout」log | — | 99% trial | **0** |

喚醒偵測維持不變（cond3 誤觸發 27/9/0/0 across 0.5/0.6/0.7/0.8），客戶端偵測演算法未動，純連線層修正。

server 端 v4：683 連線 / 683 TimeSync / 0 例外。

## 根因分析（v2 殘餘 12% 失敗）

esp-miao 修正後連線大幅改善（43–69% → 84–87%）但仍 ~12% 失敗。交叉比對 client/server 時間軸後確認：

1. `ensure_connected()`（`source/ws_client.cpp:88`）在 `make_ws()` + `start()` 後立即 poll `getReadyState()`；**首次讀取可能仍是 IXWebSocket 的初始 `Closed`**（I/O 執行緒尚未轉入 Connecting/Open）。原 `if (st == Closed) break` 讓 poll 立即跳出 → 誤印「Connect timeout after 3000 ms」（實際為毫秒）並回傳 false，但 socket 仍在背景連線。
2. 88% trial：init 的 ws#1 在 `ws_session_begin()` 前悄悄連上被重用 → 成功（「Connected」log 由此來）。
3. 12% trial（78/660，均勻散布於每分鐘 2–16 筆，排除 server 阻塞）：ws#1 未即時連上 → session 開新 socket，poll 再次即時 break → `stop()` abort 半開握手 → server 端出現「accepted 但 TimeSync 送不出」的 `ConnectionClosedError: no close frame received or sent`（數量與 78 完全吻合，**為後果非成因**）。

## 修正內容

- `source/ws_client.cpp` `ensure_connected()`：刪除 poll 迴圈的 `Closed` 即時中斷，改為真正等待至 `Open` 或 3 秒 deadline（`CONNECT_TIMEOUT_MS`）。
- `source/audio.cpp`：`ws_server_url` 還原為 `ws://192.168.1.16:8000/ws/laptop_01`。

## 驗證

- v3 子集（220 trials）：0 失敗、0 誤導 timeout、server 0 例外。
- **v4 完整矩陣（660 trials）**：串流 100%、0 session 失敗、server 0 例外、收尾為 clean Close(1000)。
- 附帶：失敗 trial 的錯誤 log（`Failed reading HTTP status line`）與誤導「Connect timeout」均消失；log 現為 `Init → Connected → Sent audio_start → Session ended → Closed (code 1000)`。

## 附註

- server 端 683 connected 對 179 disconnected（504 孤兒連線）：為矩陣每 trial 以獨立 process 執行、直接結束所致；實際裝置為單一常駐 process（持久連線），不受影響。
- 原始 esp-miao 修正提案（§8 LLM 呼叫減少）位於 `/home/mimas/project/esp-miao/develop_journal/2026-08-06/esp-miao-server-fix-proposal.md`。

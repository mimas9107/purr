---
name:          "MEMOIR.md"
description:   "專案開發回憶錄與技術決策記錄"
created_date:  "2026/06/18 10:00:00"
modified_date: "2026/08/05 10:00:00"
project_version: "1.4.0"
document_version: "1.0.0"
agent_sign: ['human/name', 'opencode/current_agent']
---
# 專案回憶錄 (MEMOIR)

## 技術決策記錄

### 2026-08-05: 串流模式 + 對齊 esp-miao v0.9.0 `audio_end`
- **原因**：esp-miao 從 v0.6.0 改為即時串流（避免 96KB buffer OOM），到 v0.9.0 加上 `audio_end` 提前結束機制；purr v1.3.0 仍維持「先累積 96KB 再送」的一次性模式，雖然功能正常，但吃不到早結束紅利、信心度也寫死。
- **結果**：改為主迴圈邊錄邊送 binary slice；尾部靜音 12 slices 自動發 `audio_end`；信心度由 Edge Impulse 實際輸出。同步省下 96KB malloc 與 `/tmp` 暫存。

### 2026-04-09: 遷移至 IXWebSocket
- **原因**：`libwebsockets` 在處理多執行緒與非同步回調時過於複雜，且容易發生 Data Race。
- **結果**：改用 `IXWebSocket` 後，程式碼更簡潔，穩定性顯著提升。

### 2026-03-24: 引入交易模式 (Transaction Mode)
- **原因**：持久連線在不穩定網路下容易斷線且重連機制複雜。
- **結果**：改為每次喚醒後建立短連線，簡化了連線管理。

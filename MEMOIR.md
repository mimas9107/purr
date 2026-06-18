---
name:          "MEMOIR.md"
description:   "專案開發回憶錄與技術決策記錄"
created_date:  "2026/06/18 10:00:00"
modified_date: "2026/06/18 10:00:00"
project_version: "1.3.0"
document_version: "1.0.0"
agent_sign: ['human/name', 'gemini cli/current_agent']
---
# 專案回憶錄 (MEMOIR)

## 技術決策記錄

### 2026-04-09: 遷移至 IXWebSocket
- **原因**：`libwebsockets` 在處理多執行緒與非同步回調時過於複雜，且容易發生 Data Race。
- **結果**：改用 `IXWebSocket` 後，程式碼更簡潔，穩定性顯著提升。

### 2026-03-24: 引入交易模式 (Transaction Mode)
- **原因**：持久連線在不穩定網路下容易斷線且重連機制複雜。
- **結果**：改為每次喚醒後建立短連線，簡化了連線管理。

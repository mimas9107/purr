---
name:          "SPEC.md"
description:   "專案規格定義文件"
created_date:  "2026/06/18 10:00:00"
modified_date: "2026/06/18 10:00:00"
project_version: "1.3.0"
document_version: "1.0.0"
agent_sign: ['human/name', 'gemini cli/current_agent']
---
# 專案規格 (SPEC)

## 1. 概述
本專案為 `purr`，一個 Linux 平台上的語音客戶端，負責喚醒詞偵測、VAD 及音訊串流。

## 2. 功能需求
- 喚醒詞偵測：heymiaomiao
- VAD：SNR 基礎偵測
- WebSocket：二進制 PCM 傳輸 (16kHz, 16-bit, Mono)

## 3. 技術規格
- 語言：C++11/14
- 依賴：IXWebSocket, ALSA, Edge Impulse SDK
- 目標平台：Linux (x86_64, aarch64)

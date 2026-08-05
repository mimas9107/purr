---
name:          "SPEC.md"
description:   "專案規格定義文件"
created_date:  "2026/06/18 10:00:00"
modified_date: "2026/08/05 10:00:00"
project_version: "1.4.0"
document_version: "1.0.0"
agent_sign: ['human/name', 'opencode/current_agent']
---
# 專案規格 (SPEC)

## 1. 概述
本專案為 `purr`，一個 Linux 平台上的語音客戶端，負責喚醒詞偵測、VAD 及音訊串流。

## 2. 功能需求
- 喚醒詞偵測：heymiaomiao
- VAD：SNR 基礎偵測（觸發錄音）+ RMS 尾部靜音偵測（觸發早結束）
- WebSocket：二進制 PCM 即時串流 (16kHz, 16-bit, Mono)，支援 `audio_end` 早結束協議

## 3. 技術規格
- 語言：C++17
- 依賴：IXWebSocket, ALSA, Edge Impulse SDK
- 目標平台：Linux (x86_64, aarch64)

## 4. 串流 VAD
- 觸發錄音：SNR/RMS 偵測到語音後開始串流
- 早結束：連續 12 個 slice（≈ 300ms）低於 `vad.rms_threshold` 自動發 `audio_end`
- 最小保護：前 6 個 slice 不判定靜音，避免喚醒詞尾音誤觸發早結束
- 上限：仍受 `--record-duration`（預設 3 秒）保護

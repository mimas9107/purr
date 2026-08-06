---
name:          "SPEC.md"
description:   "專案規格定義文件"
created_date:  "2026/06/18 10:00:00"
modified_date: "2026/08/06 13:45:00"
project_version: "1.5.1"
document_version: "1.0.2"
agent_sign: ['human/name', 'opencode/current_agent']
---
# 專案規格 (SPEC)

## 1. 概述
本專案為 `purr`，一個 Linux 平台上的語音客戶端，負責喚醒詞偵測、VAD 及音訊串流。

## 2. 功能需求
- 喚醒詞偵測：heymiaomiao
- VAD：SNR 基礎偵測（觸發錄音）+ MAE+ZCR 靜音偵測（觸發早結束）
- WebSocket：二進制 PCM 即時串流 (16kHz, 16-bit, Mono)，支援 `audio_end` 早結束協議；單一持久連線跨 session 重用
- Debug replay：以已知答案 WAV 重放全鏈路（VAD+classifier+串流），不需麥克風

## 3. 技術規格
- 語言：C++17
- 依賴：IXWebSocket, ALSA, Edge Impulse SDK
- 目標平台：Linux (x86_64, aarch64)

## 4. 串流 VAD
- 觸發錄音：SNR/RMS 偵測到語音後開始串流
- 靜音判定：MAE < 800 且 ZCR < 0.10（`is_stream_silence()`，對齊 ESP32 `is_silence_`）
- 幀長：1000 samples（≈ 62.5ms），每 slice 拆多個 frame 送出
- 早結束：連續 3 個 frame（≈ 192ms）靜音自動發 `audio_end`
- 最小保護：前 10 個 frame（≈ 640ms）不判定靜音，避免喚醒詞尾音誤觸發早結束
- 上限：仍受 `--record-duration`（預設 3 秒）保護；達上限不送 `audio_end`，伺服器依 `expected_bytes` 收尾

## 5. Debug replay
- `--debug-replay <wake.wav>` 隱含 `--voice-client`；跳過 ALSA 初始化與 VAD 校準
- WAV 規格：PCM16，任意取樣率線性重採樣至 16kHz，多聲道平均 downmix
- 喚醒偵測後串流 `--debug-command <cmd.wav>`（最後 slice 補零）
- `total_slices = 1 + ceil(cmd_samples / slice_size)`
- 測試矩陣：`run_replay_matrix.sh`（3 條件 × 門檻 × 重複次），輸出 `replay_test_logs/summary.csv`

## 6. WebSocket 客戶端
- 單一持久連線，5 秒 ping keep-alive；斷線於下次 session 自動重連（`ws_session_begin`）
- 連線等待有界：3 秒（`CONNECT_TIMEOUT_MS`），poll 真正等待至 `Open` 或 deadline，不因起始 `Closed` 即時中斷（1.5.1）
- 伺服器回應非同步消費（I/O 執行緒 log），capture loop 永不阻塞
- API：`ws_client_init(url, device_id)` / `ws_session_begin(confidence, total_samples)` / `ws_session_send_audio` / `ws_session_end(early_end)` / `ws_session_abort` / `ws_client_is_connected` / `ws_client_cleanup`

#!/usr/bin/env bash
# Debug replay test matrix: 3 conditions x thresholds x repeats.
# Prep audio under audio_test/:
#   audio_test/wake/correct/*.wav   correct "heymiaomiao" (use training WAVs)
#   audio_test/wake/wrong/*.wav     wrong wake words (other speech)
#   audio_test/cmd/correct/*.wav    known-good command phrases
#   audio_test/cmd/noise/*.wav      noise / non-command audio
# Conditions:
#   1 = correct wake + correct cmd  (expect: wake detected, streamed)
#   2 = correct wake + noise        (expect: wake detected, streamed)
#   3 = wrong wake   + correct cmd  (expect: no trigger, nothing streamed)
set -u

BIN="${BIN:-./build/audio}"
DATA="${DATA:-audio_test}"
LOG="${LOG:-replay_test_logs}"
if [ -n "${THRESHOLDS:-}" ]; then read -r -a THRESHOLDS <<< "$THRESHOLDS"; else THRESHOLDS=(0.5 0.6 0.7 0.8); fi
REPEATS="${REPEATS:-3}"
SLEEP_BETWEEN="${SLEEP_BETWEEN:-0}"
SUMMARY="$LOG/summary.csv"

shopt -s nullglob
wake_ok=( "$DATA"/wake/correct/*.wav )
wake_bad=( "$DATA"/wake/wrong/*.wav )
cmd_ok=( "$DATA"/cmd/correct/*.wav )
cmd_noise=( "$DATA"/cmd/noise/*.wav )

if [ ! -x "$BIN" ]; then echo "missing $BIN (build first)"; exit 1; fi
if [ ${#wake_ok[@]} -eq 0 ] || [ ${#cmd_ok[@]} -eq 0 ] || [ ${#wake_bad[@]} -eq 0 ] || [ ${#cmd_noise[@]} -eq 0 ]; then
    echo "Need audio in: $DATA/{wake/correct,wake/wrong,cmd/correct,cmd/noise}"
    exit 1
fi

mkdir -p "$LOG"
: > "$SUMMARY"
echo "cond,threshold,wake,cmd,run,wake_fired,streamed,no_trigger,slices" >> "$SUMMARY"

run_trial() {
    local cond=$1 wake=$2 cmd=$3 thr=$4 run=$5
    local tag=$(basename "$wake" .wav)__$(basename "$cmd" .wav)
    local out="$LOG/cond${cond}_thr${thr}_${tag}_r${run}.log"
    timeout 60 "$BIN" dummy --debug-replay "$wake" --debug-command "$cmd" \
        --wake-threshold "$thr" > "$out" 2>&1
    local wake_fired=0 streamed=0 no_trigger=0 slices=0
    grep -q "Wake word detected" "$out" && wake_fired=1
    grep -q "Streaming" "$out" && streamed=1
    grep -q "Wake file exhausted without wake detection" "$out" && no_trigger=1
    slices=$(sed -n 's/.*Streaming \([0-9][0-9]*\) slices.*/\1/p' "$out" | head -1)
    slices=${slices:-0}
    echo "$cond,$thr,$(basename "$wake"),$(basename "$cmd"),$run,$wake_fired,$streamed,$no_trigger,$slices" >> "$SUMMARY"
    sleep "$SLEEP_BETWEEN"
}

echo "Running matrix: ${#wake_ok[@]}x${#cmd_ok[@]}x${#THRESHOLDS[@]}x$REPEATS cond1, "
echo "                  ${#wake_ok[@]}x${#cmd_noise[@]}x${#THRESHOLDS[@]}x$REPEATS cond2, "
echo "                  ${#wake_bad[@]}x${#cmd_ok[@]}x${#THRESHOLDS[@]}x$REPEATS cond3"

for thr in "${THRESHOLDS[@]}"; do
    for wake in "${wake_ok[@]}"; do
        for cmd in "${cmd_ok[@]}"; do
            for ((r=1; r<=REPEATS; r++)); do run_trial 1 "$wake" "$cmd" "$thr" "$r"; done
        done
    done
done
for thr in "${THRESHOLDS[@]}"; do
    for wake in "${wake_ok[@]}"; do
        for cmd in "${cmd_noise[@]}"; do
            for ((r=1; r<=REPEATS; r++)); do run_trial 2 "$wake" "$cmd" "$thr" "$r"; done
        done
    done
done
for thr in "${THRESHOLDS[@]}"; do
    for wake in "${wake_bad[@]}"; do
        for cmd in "${cmd_ok[@]}"; do
            for ((r=1; r<=REPEATS; r++)); do run_trial 3 "$wake" "$cmd" "$thr" "$r"; done
        done
    done
done

echo "cond,threshold,total,ok,wake_fired,streamed,no_trigger"
for cond in 1 2 3; do
    exp_fired=1; [ "$cond" = 3 ] && exp_fired=0
    for thr in "${THRESHOLDS[@]}"; do
        rows=$(grep "^$cond,$thr," "$SUMMARY")
        total=$(echo "$rows" | wc -l)
        ok=$(echo "$rows" | awk -F, -v e="$exp_fired" '$6==e' | wc -l)
        wake_fired=$(echo "$rows" | awk -F, '$6==1' | wc -l)
        streamed=$(echo "$rows" | awk -F, '$7==1' | wc -l)
        no_trigger=$(echo "$rows" | awk -F, '$8==1' | wc -l)
        echo "$cond,$thr,$total,$ok,$wake_fired,$streamed,$no_trigger"
    done
done
echo "Detailed results: $SUMMARY"

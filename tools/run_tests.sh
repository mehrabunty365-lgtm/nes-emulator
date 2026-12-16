#!/usr/bin/env bash
# run_tests.sh — run the self-testing ROM suite and report PASS/FAIL.
# Each ROM writes markers into RAM: $02FF=0x99 (reached the end) and
# $0300=error code (0 = all checks passed).
set -u
cd "$(dirname "$0")/.."

EMU=${EMU:-./nes-headless}
FRAMES=${FRAMES:-30}
fail=0
pass=0

printf "%-22s %s\n" "TEST" "RESULT"
printf "%-22s %s\n" "----" "------"
for rom in tests/roms/*.nes; do
    name=$(basename "$rom" .nes)
    "$EMU" "$rom" --frames "$FRAMES" --dump-ram /tmp/ram_test.bin > /dev/null 2>&1
    result=$(python3 - <<PYEOF
d = open('/tmp/ram_test.bin','rb').read()
if d[0x2FF] == 0x99 and d[0x300] == 0:
    print('PASS')
elif d[0x300]:
    print('FAIL (error code 0x%02X)' % d[0x300])
else:
    print('HANG')
PYEOF
)
    printf "%-22s %s\n" "$name" "$result"
    case "$result" in
        PASS) pass=$((pass+1));;
        *)    fail=$((fail+1));;
    esac
done

# determinism check: save state, advance, reload, re-run — hashes must match
result=$("$EMU" tests/roms/ppu_bg.nes --frames 20 --state-test 2>/dev/null | head -1)
printf "%-22s %s\n" "savestate-determinism" "${result#state-test: }"
case "$result" in *PASS*) pass=$((pass+1));; *) fail=$((fail+1));; esac

# audio: 2 s of a 440 Hz pulse + triangle must be clearly non-silent
"$EMU" tests/roms/audio_tone.nes --frames 120 --wav /tmp/nes_audio_test.wav > /dev/null 2>&1
result=$(python3 - <<PYEOF
import struct
d = open('/tmp/nes_audio_test.wav','rb').read()
n = (len(d) - 44) // 2
s = struct.unpack('<%dh' % n, d[44:44 + n*2])
peak = max(abs(x) for x in s)
loud = sum(1 for x in s if abs(x) > 300)
print('PASS (peak %d, %.0f%% loud)' % (peak, 100.0 * loud / n) if peak > 2000 and loud > n // 4 else 'FAIL (peak %d)' % peak)
PYEOF
)
printf "%-22s %s\n" "audio-output" "$result"
case "$result" in PASS*) pass=$((pass+1));; *) fail=$((fail+1));; esac

echo
echo "$pass passed, $fail failed"
exit $([ "$fail" -eq 0 ] && echo 0 || echo 1)

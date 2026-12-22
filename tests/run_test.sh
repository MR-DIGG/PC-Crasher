#!/bin/sh
# Runs the real program, then fakes a power cut and checks that it is noticed.
# RUN can be set to "wine" when testing on Linux.
set -e
cd "$(dirname "$0")/../dist"
rm -rf results
J=results/journal.txt
fail() { echo "FAIL: $1"; cat $J; exit 1; }

$RUN ./PCCrasher.exe --no-wait --any-time
grep -q "END.*survived" $J || fail "full imitation did not finish"
grep -q "this program stopped\|stuck for" $J && fail "a part broke the program"
for p in processes cpu disk network devices gpu_enum d3d11 d3d12 directml shaders window render video overlay; do
  grep -q "	$p	done" $J || fail "$p did not finish"
done

$RUN ./PCCrasher.exe --no-wait | grep -q "already ran" || fail "ran twice in one session"

# A test that started and never ended, with an uptime higher than now's.
printf 'START\t1\tmimic:%s\t1\t99999999999999\t5\r\nSTEP\t1\t1\td3d11\topening Direct3D 11\r\nSTEP\t1\t1\td3' \
  processes,cpu,disk,network,devices,gpu_enum,d3d11,d3d12,directml,shaders,window,render,video,overlay >> $J
$RUN ./PCCrasher.exe --no-wait > out.txt; cat out.txt
grep -q "last step: d3d11: opening Direct3D 11" out.txt || fail "power cut not noticed"
grep -q "Testing: mimic:processes,cpu,disk,network,devices,gpu_enum,d3d11" out.txt || fail "did not move on to the first half"
rm out.txt
grep -q "crashed 1, survived 1" results/report.txt || fail "report is wrong"
if [ -n "$CHROME" ]; then
  $RUN ./PCCrasher.exe --no-wait --any-time --test chrome:clean:nogpu
  tail -2 $J | grep -q survived || fail "Chrome test did not finish"
fi
echo "run ok"

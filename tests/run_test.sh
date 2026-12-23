#!/bin/sh
# Drives the real program through its menu, then fakes a power cut.
set -e
cd "$(dirname "$0")/../dist"
rm -rf results
J=results/journal.txt
say() { printf '%b' "$1" | ./PCCrasher.exe $2 | tee out.txt; }
fail() { echo "FAIL: $1"; cat $J; exit 1; }
seen() { grep -q "$1" out.txt || fail "$2"; }

say 'all\n\n7 12\n\n99\nc\n3\ne\n\ns\n\nr\nq\n' > /dev/null
grep -q START $J && fail "looking around the menu started a test"
seen "Open Direct3D 11" "menu missing"
seen "use-angle=warp" "Chrome command not shown"
seen "Nothing picked" "bad number accepted"

say 'all\nsave\nq\n' > /dev/null
grep -q START $J && fail "saving started a test"
say '\nq\n' > /dev/null
grep -q START $J && fail "opening with a saved test started it"
say 'go\n\n' --any-time
seen "You saved this test" "saved test not offered"
[ -e results/next.txt ] && fail "saved test would repeat"
grep -q "END.*survived" $J || fail "full imitation did not finish"
grep -q "this program stopped\|stuck for" $J && fail "a part broke the program"
for p in processes cpu disk network devices gpu_enum d3d11 d3d12 directml shaders window render video overlay; do
  grep -q "	$p	done" $J || fail "$p did not finish"
done

say '6 5\ngo\n\n'
tail -1 $J | grep -q late || fail "second test in one session was counted"
[ "$(grep -c '	begin' $J)" = 16 ] || fail "ran parts that were not picked"

# A test that started and never ended, with an uptime higher than now's.
printf 'START\t1\tmimic:%s\t1\t99999999999999\t5\r\nSTEP\t1\t1\td3d11\topening Direct3D 11\r\nSTEP\t1\t1\td3' \
  processes,cpu,disk,network,devices,gpu_enum,d3d11,d3d12,directml,shaders,window,render,video,overlay >> $J
say 'r\ns\n\nq\n'
seen "last step: d3d11: opening Direct3D 11" "power cut not noticed"
seen "crashed 1, survived 1   All 14 parts" "results are wrong"

say 'c\n2\ne\ngo\n\n' --any-time
tail -1 $J | grep -q survived || fail "Chrome test did not finish"
rm out.txt
echo "run ok"

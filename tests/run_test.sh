#!/bin/sh
# Runs the real program, then fakes power cuts and lucky passes in its log.
set -e
cd "$(dirname "$0")/../dist"
rm -rf results
J=results/journal.txt
FULL=gpu_enum,d3d11,d3d12,directml,shaders,window,render,video,overlay
open() { echo | ./PCCrasher.exe $1 | tee out.txt; }
fail() { echo "FAIL: $1"; cat $J; exit 1; }
seen() { grep -q "$1" out.txt || fail "$2"; }

open --any-time
seen "Trying to crash the PC with: All graphics parts together" "did not start by itself"
seen "Cool, it didn't crash" "no message after surviving"
seen "suspect .*11%.*Opening Direct3D 11" "one pass changed the suspects"
seen "Next test: All graphics parts together" "one pass was trusted"
grep -q "this program stopped\|stuck for" $J && fail "a part broke the program"
for p in $(echo $FULL | tr , ' '); do grep -q "	$p	done" $J || fail "$p did not finish"; done

open
seen "doesn't count" "second pass in one session was counted"

# A test that started and never ended, with an uptime higher than now's.
printf 'START\t1\tmimic:%s\t1\t99999999999999\t5\r\nSTEP\t1\t1\tgpu_enum\tbegin\r\nSTEP\t1\t1\td3d11\tbegin\r\nSTEP\t1\t1\td3d11\topening Direct3D 11\r\nSTEP\t1\t1\td3' $FULL >> $J
open --any-time
seen "GOT IT" "power cut not noticed"
seen "last step: d3d11: opening Direct3D 11" "wrong last step"
seen "RULED OUT .*overlays\|unlikely .*overlays" "a part that never began is still suspected"

# Two lucky full passes on a clean log move on to real Chrome.
rm -rf results; mkdir results
for i in 1 2; do
  printf 'START\t%s\tmimic:%s\t1\t1\t5\r\n' $i $FULL
  for p in $(echo $FULL | tr , ' '); do printf 'STEP\t%s\t1\t%s\tbegin\r\n' $i $p; done
  printf 'END\t%s\tsurvived\r\n' $i
done > $J
open --any-time
seen "Trying to crash the PC with: Real Chrome, empty profile, nothing taken away" "did not move on to Chrome"
seen "15 s and still up" "Chrome test did not finish"
rm out.txt
echo "run ok"

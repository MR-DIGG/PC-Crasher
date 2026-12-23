# PC Crasher

Finds out which piece of Google Chrome's graphics startup crashes a PC. Opening it tries to crash the PC. If the PC survives, it shows which pieces are still suspects.

**Opening this program starts a crash test straight away. Save and close your work first.**

## How to use it

1. Put `dist/PCCrasher.exe` in its own folder, such as `Documents\PCCrasher`.
2. Shut the PC down, then start it the way you normally do when it crashes.
3. Open `PCCrasher.exe` before anything else, within 2 minutes of signing in.
4. If the PC crashes, start it and open the program again. It records the crash and starts the next test.
5. If it doesn't crash, read where things stand, then shut down and repeat.

It stops when it is at least 95% sure. A copy of the latest standing is in `results\report.txt`. To start over, delete the `results` folder.

A crash always counts. A pass only counts if it was the first test since signing in and began within 2 minutes, because the crash only happens right after start-up.

Windows may warn that the program is unrecognized, because it isn't signed.

## What it tests

| Part | What it does |
| --- | --- |
| `gpu_enum` | Lists graphics cards, drivers and screens |
| `d3d11` | Opens Direct3D 11 on each graphics card |
| `d3d12` | Opens Direct3D 12 on each graphics card |
| `directml` | Opens DirectML, the machine-learning layer |
| `shaders` | Compiles small graphics programs |
| `window` | Shows a window through DirectComposition |
| `render` | Jumps the graphics card from idle to four rising loads |
| `video` | Opens the video decoders and scales video frames |
| `overlay` | Asks each screen about hardware overlays and HDR |

Some parts need others. Showing a window needs Direct3D 11, for example, so those always run together and the tests are chosen to tell them apart.

## How it narrows things down

Chrome starts fine about 1 time in 10 on this PC, so a single pass proves little. The program keeps a probability for every part, for every pair of parts, and for "the imitation misses it". Each result shifts those by how likely it was, assuming the real trigger crashes the PC 9 times in 10. The next test is the one expected to teach the most.

A part is shown as ruled out below 1%. That can still change if later results disagree.

After a crash, only parts that had already begun are suspects, because every step is forced onto the drive before the next one starts.

In simulated PCs with one guilty part, it named the right one 98% of the time and took 6 to 7 start-ups on average. Bad luck can take it to about 20.

If all parts together keep surviving, the imitation is missing something. The program then opens real Chrome with an empty profile. If that never crashes, it uses your own profile. It takes away one graphics feature at a time with Chrome's own launch switches, and no Chrome file is changed. That route takes about 10 start-ups.

## Good to know

- It names the action that triggers the crash. It does not prove which piece of hardware is faulty.
- The imitation is not Chrome's own code. It opens video decoders but does not decode a real video.
- It needs no administrator rights, installs nothing, and does not start with Windows. To remove it, delete its folder.
- Results are never uploaded. `results` is ignored by Git because it describes your hardware.
- On every change, GitHub rebuilds the program from `src` and checks that it is identical to `dist/PCCrasher.exe`. See the `same-as-source` job under Actions.

## Building

`sh build.sh` with MinGW-w64. `tests/planner_test.cpp` checks the narrowing on simulated PCs, and `tests/run_test.sh` runs the program and fakes a power cut.

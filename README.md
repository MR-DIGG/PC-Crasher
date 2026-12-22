# PC Crasher

Finds out which piece of Google Chrome's startup takes a PC down. It imitates that startup, then takes pieces away one start-up at a time until only the cause is left.

## How to use it

1. Put `dist/PCCrasher.exe` in its own folder, such as `Documents\PCCrasher`.
2. Save your work and shut the PC down.
3. Start the PC the way you normally do when it crashes. Open `PCCrasher.exe` first, before anything else.
4. If the PC crashes, start it and open the program again. If it survives, shut down, start the PC, and open it again.
5. Keep going until it prints an answer. A copy is saved in `results\report.txt`.

Each opening runs one test. Open it within 2 minutes of signing in, because the crash only happens right after start-up and a later pass would prove nothing.

If one part is to blame, the imitation takes at most 9 start-ups. If the imitation never crashes the PC, it goes on to real Chrome, which takes up to 13 in total.

Windows may warn that the program is unrecognized, because it isn't signed. The full source is in `src`.

## What it tests

| Part | What Chrome does that it imitates |
| --- | --- |
| `processes` | Starts a dozen processes at once |
| `cpu` | Jumps every processor thread from idle to full load |
| `disk` | Reads Chrome's large files from the drive |
| `network` | Opens a secure connection to Google's connectivity check |
| `devices` | Lists audio devices, monitors and connected hardware |
| `gpu_enum` | Lists graphics cards, drivers and screens |
| `d3d11` | Opens Direct3D 11 on each graphics card |
| `d3d12` | Opens Direct3D 12 on each graphics card |
| `directml` | Opens DirectML, the machine-learning layer |
| `shaders` | Compiles small graphics programs |
| `window` | Shows a window through DirectComposition |
| `render` | Jumps the graphics card from idle to four rising loads |
| `video` | Opens the video decoders and scales video frames |
| `overlay` | Asks each screen about hardware overlays and HDR |

First it runs all of them. If that crashes the PC, it halves the list until removing any one remaining part stops the crash, then repeats that last test to confirm it.

If all of them survive twice, it opens real Chrome with an empty profile, then with your own. Once one of those crashes, it switches off one Chrome feature at a time, such as the graphics card or the video decoder, and reports which ones stopped the crash.

## Good to know

- Every step is forced onto the drive before the next one starts, so the last line survives a sudden power-off.
- A sudden crash can damage files that are open at the time. Close everything else first.
- The imitation is not Chrome's own code. It opens video decoders but does not decode a real video.
- Nothing is uploaded. `results` is ignored by Git because it describes your hardware.

## Building

`sh build.sh` with MinGW-w64. `tests/planner_test.cpp` checks the narrowing logic, and `tests/run_test.sh` runs the program and fakes a power cut.

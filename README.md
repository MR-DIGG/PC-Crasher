# PC Crasher

Finds out which piece of Google Chrome's startup takes a PC down. It imitates that startup, then takes pieces away one start-up at a time until only the cause is left.

## How to use it

Nothing runs until you pick a test, read what it will do, and type `GO`.

1. Put `dist/PCCrasher.exe` in its own folder, such as `Documents\PCCrasher`, and open it.
2. Type the numbers of the parts you want, such as `7 12`. It explains each one in plain words.
3. Type `SAVE` to keep that choice ready.
4. Save your work, shut the PC down, and start it the way you normally do when it crashes.
5. Open the program first and type `GO`.
6. Open it again afterwards to see the result. If the PC crashed, it shows the last step it reached.

The crash only happens right after start-up. A pass only counts if it was the first test and began within 2 minutes of signing in. A crash always counts.

Windows may warn that the program is unrecognized, because it isn't signed.

The other choices in the menu:

- `ALL` runs every part together.
- `C` opens the real Chrome with one thing taken away, using Chrome's own launch switches. It shows the exact command first, so you can run it yourself instead.
- `S` suggests the next test from your results. You still have to type `GO`.
- `R` shows the results so far.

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

If you follow the suggestions, it starts with all of them. If that crashes the PC, it halves the list until removing any one remaining part stops the crash, then repeats that last test to confirm it. One guilty part usually takes about 9 start-ups.

If all of them survive twice, it suggests real Chrome with an empty profile, then with your own. Once one of those crashes, it suggests switching off one Chrome feature at a time. That route takes up to 13 start-ups in total.

## Checking it yourself

- The source is in `src`: `main.cpp` is the menu and log, `parts.cpp` is what each part does, and `planner.h` is the suggestions.
- On every change, GitHub rebuilds the program from that source and checks that the result is identical to `dist/PCCrasher.exe`. See the `same-as-source` job under Actions.
- It needs no administrator rights, installs nothing, and does not start with Windows. To remove it, delete its folder.

## Good to know

- Every step is forced onto the drive before the next one starts, so the last line survives a sudden power-off.
- A sudden crash can damage files that are open at the time. Close everything else first.
- The imitation is not Chrome's own code. It opens video decoders but does not decode a real video.
- Results are never uploaded. `results` is ignored by Git because it describes your hardware.

## Building

`sh build.sh` with MinGW-w64. `tests/planner_test.cpp` checks the narrowing logic, and `tests/run_test.sh` drives the menu and fakes a power cut.

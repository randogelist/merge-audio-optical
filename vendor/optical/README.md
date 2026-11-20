# QFT512 CCD6 SixViews

A Windows x64 renderer for studying six observations of a state evolving around a complex-time loop. Six CPU workers update the field. Direct3D 12 presents the selected view in a window at a fixed 1080 × 1080 state resolution. The publication target is 400 FPS.

## Run on Windows

From any directory, paste this line into **Command Prompt**. It opens the QFT view and writes the timing CSV to your user profile.

```cmd
curl.exe -fL --create-dirs "https://raw.githubusercontent.com/randogelist/CCD-CACHE-RAM-PCIE-GPU/main/dist/QFT512_CCD6_SixViews_Windows_x64.zip" -o "%TEMP%\QFT512_CCD6\runner.zip" && tar.exe -xf "%TEMP%\QFT512_CCD6\runner.zip" -C "%TEMP%\QFT512_CCD6" QFT512_CCD6_SixViews.exe run.cmd && "%TEMP%\QFT512_CCD6\run.cmd"
```

You can also [download the Windows x64 ZIP](https://raw.githubusercontent.com/randogelist/CCD-CACHE-RAM-PCIE-GPU/main/dist/QFT512_CCD6_SixViews_Windows_x64.zip), extract it into a folder and open `run.cmd`. The package includes the executable, source, tests and reduced formulas.

This build targets a dual-CCD CPU layout with eight SMT core pairs on the 32 MiB L3 CCD at logical processors 16–31, process affinity `FFFF0000`, and a hardware Direct3D 12 adapter. The runner checks placement on startup.

## Explore the six views

Choose QFT holonomy, MF08 Newton, GR cubic escape, PH07 interference, MF08 Halley or signed Berry curvature in the **View** row. Pause to compare the same state, then use **Step** to advance the loop. Close the window to print average FPS, worst frame time, missed slots and GPU presentation totals. Timing rows are appended to `%USERPROFILE%\QFT512_CCD6_SixViews_Timings.csv`.

![All six observations at the same checkpoint](Six_views.png)

See the [reduced algebra](REDUCED_ALGEBRA.txt) for the six readouts and the [runner notes](README.txt) for controls and timing details.

## Build from source

From the repository root or the extracted ZIP, using Zig 0.14.1, run

```cmd
zig cc -target x86_64-windows-gnu -std=c11 -O3 -ffp-contract=off -Wall -Wextra -Werror -municode -s src/main.c src/window.c src/fader.c src/engine.c src/qft.c src/mf08.c src/extra_views.c src/loop.c src/presenter.c src/placement.c src/adaptive.c src/telemetry.c src/scout.c src/probe.c src/paths.c src/close_stats.c -ld3d12 -ldxgi -ld3dcompiler_47 -ldxguid -lgdi32 -luser32 -o QFT512_CCD6_SixViews.exe
```

The SHA-256 of **QFT512_CCD6_SixViews_Windows_x64.zip** is `956744d6c72474dcec0f0c85899ef0fb1cb26321ac5b8c508df18c0f48ba7a5b`.

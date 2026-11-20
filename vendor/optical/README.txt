QFT512 six-view renderer for Windows x64

Extract the ZIP and double-click run.cmd, or paste the following single
line into Windows Command Prompt from any directory. It downloads the
package, starts the QFT view, and records timings in your user profile.

curl.exe -fL --create-dirs "https://raw.githubusercontent.com/randogelist/CCD-CACHE-RAM-PCIE-GPU/main/dist/QFT512_CCD6_SixViews_Windows_x64.zip" -o "%TEMP%\QFT512_CCD6\runner.zip" && tar.exe -xf "%TEMP%\QFT512_CCD6\runner.zip" -C "%TEMP%\QFT512_CCD6" QFT512_CCD6_SixViews.exe run.cmd && "%TEMP%\QFT512_CCD6\run.cmd"

Choose a button in the View row. Pause to read the same checkpoint through
several views, then press Step to advance the QFT orbit once. The Reduced
algebra panel follows the selection. The image in Six_views.png shows all
six at the same checkpoint in the Original palette.

  QFT        Holonomy-weighted commutator phase and magnitude.
  MF08       Newton basins of the normalization cubic.
  GR cubic   White escaped radius 22; black survived 64 inner steps.
  PH07       Three-wave intensity under helical paraxial displacement.
  Halley     The MF08 cubic with Halley's root iteration. Gold = real,
             cyan = upper complex root, violet = lower complex root.
             Brightness records the number of updates, as it does for Newton.
  Berry      Signed four-corner plaquette phase per seed area. Amber = positive,
             cyan = negative, slate = zero. Preset A begins at zero; taking
             one step develops a spatial field. Dark navy marks a rejected cell.

The browser-independent Windows program uses the 32 MiB CCD placement from
the four-view runner. Its six CPU workers use logical processors 16,18,20,
22,24,26. LP28 publishes the raster and LP30 verifies and presents GPU
uploads. The launch specifies a windowed 1080 x 1080 CPU state with 1:1
state-to-canvas pixels and center cropping where needed. All six palette
choices and the spectrum, loop and speed controls remain available.

Close the window for AVG_FPS, worst frame time, missed slots and GPU
presentation totals. The CSV view tags are qft, mf08, gr, ph07, halley,
berry. Held-view redraws are counted separately from orbit advancement.
400 FPS is the publication target. Target-machine performance, monitor
scanout and hardware-cache residency depend on the actual run; the app
reports CPU and GPU timing, without hardware cache/scanout counters.

The included REDUCED_ALGEBRA.txt gives each finite readout and its source.
The compiled x64 executable was validated structurally. CPU readouts were
tested with the actual six workers using host adapters for Windows events and
thread placement. Probe and scout use the QFT baseline. The launcher
opens QFT; launching without --view retains the MF08 interactive default.

Build with Zig 0.14.1 from the extracted folder

zig cc -target x86_64-windows-gnu -std=c11 -O3 -ffp-contract=off -Wall -Wextra -Werror -municode -s src/main.c src/window.c src/fader.c src/engine.c src/qft.c src/mf08.c src/extra_views.c src/loop.c src/presenter.c src/placement.c src/adaptive.c src/telemetry.c src/scout.c src/probe.c src/paths.c src/close_stats.c -ld3d12 -ldxgi -ld3dcompiler_47 -ldxguid -lgdi32 -luser32 -o QFT512_CCD6_SixViews.exe

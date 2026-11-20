# Optical Audio — unified interface

The six-view optical runner and Audio-Anchor in one Windows application, with one canvas and one control panel. The selected optical raster drives the existing audio synthesizer. Both engines are included at fixed revisions; their source files are unchanged.

## One window, three control pages

The optical canvas stays visible when changing pages:

| Page | Controls |
| --- | --- |
| **Optical** | Original six views, loop presets, position, color mapping, speed, Pause, Step, Restart and performance readouts |
| **Operators** | Three lanes with three slots each, ten original operators, bypass, execution order, X/Y shifts and gain; each operator retains its saved preset |
| **Sound** | All 33 original sound controls, grouped as Output, Input, Dynamics, Spatial, Local, Detail, Effects and Cuts, plus master volume, mute and reset |

Audio changes are applied at audio-block boundaries. Muting silences the output while preserving the running synthesis history. Resetting sound restores the original sound defaults and preserves the optical state and operator routes. Live audio status and queue counters belong to this optical feed.

## Run

The v0.2.1 launcher correction is prepared for external Windows verification.
It gives each default run a separate timing file and preserves an explicit
`--csv` choice. The older bundle below uses a fixed timing filename; if that
file is locked or unwritable, choose a fresh file with `--csv` until the
updated bundle is published.

Download **[OpticalAudio_Unified_UI_Windows_x64.zip](dist/OpticalAudio_Unified_UI_Windows_x64.zip)**, extract it, then open **`run.cmd`**. The package contains `OpticalAudio.exe`, the complete pinned source, actual Windows UI screenshots and a generated build record. No compiler or separate audio DLL is needed to run it. [SHA-256](dist/OpticalAudio_Unified_UI_SHA256.txt) · [Verification record](docs/CI_VERIFICATION.txt)

After saving the ZIP in Downloads, this one command extracts and starts it from Windows Command Prompt:

```cmd
mkdir "%TEMP%\OpticalAudioUnifiedUI" 2>nul & tar.exe -xf "%USERPROFILE%\Downloads\OpticalAudio_Unified_UI_Windows_x64.zip" -C "%TEMP%\OpticalAudioUnifiedUI" && call "%TEMP%\OpticalAudioUnifiedUI\run.cmd"
```

The published ZIP is the unchanged artifact from [successful external CI run 44662060524](https://github.com/randogelist/merge-audio-optical/actions/runs/44662060524), built from commit `c3b11f59ad2ae562ba06590587bdcaecfd6984b3`. All eight tests passed on Linux and Windows. The actual Windows UI check exercised 33 sound settings, nine operator slots, mute, keyboard navigation and original optical buttons, then captured all three pages. These captures were visually reviewed for layout.

The ZIP's `docs/BUILD_EVIDENCE.txt` records its completed Windows verification. Its source-state documents describe the candidate at the moment CI began; the generated build record supplies the subsequent results. The published executable and source are the exact CI outputs.

### Interface preview

Actual Windows capture of the Sound page. The diagnostic canvas is explicitly labeled; engines and playback devices are idle for this layout check. [Optical page](docs/ui-preview/optical.png) · [Operators page](docs/ui-preview/operators.png)

![Merged Sound controls and persistent optical canvas](docs/ui-preview/sound.png)

The existing six views, loop controls, Pause, Step, restart, GPU verification and timing output remain available. The default is the original MF08 view at 1080 × 1080. The corrected launcher writes timing rows to a newly reserved directory under `%LOCALAPPDATA%\OpticalAudio\Timings`, falling back to `%TEMP%\OpticalAudio\Timings` if needed. It prints the chosen `TIMING_CSV` path and preserves an explicit `--csv` argument. Closing the application prints the original performance summary and additional audio counters.

### Timing-file startup failure

If startup reports `Cannot open or lock timing CSV` and `FAILED=timing log initialization`, the original writer could not open its requested file. A sharing lock, read-only file or insufficient access can cause this message. Startup closes the window before starting render/GPU workers. The corrected launcher reserves a new writable file for every default run, leaving existing logs intact. An explicit `--csv` remains your exact choice and is not silently redirected.

```cmd
run.cmd --view qft
run.cmd --view ph07 --side 1080 --frames 1600
run.cmd --audio-off
```

`--audio-off` runs the original optical path with audio publication disabled. Direct invocation is also available: `OpticalAudio.exe --help`.

### Hardware

This package retains the optical engine's existing Windows x64 hardware requirements: its expected eight SMT pairs on the 32 MiB L3 CCD at logical processors 16–31, process affinity `FFFF0000`, and a discrete Direct3D 12 adapter. Audible output also requires a working default Windows stereo output device. There is no relaxed-placement fallback. The audio worker uses the existing process affinity mask and does not repin any optical thread.

## Connection between the engines

1. The original optical engine evolves its state and generates the selected observer raster.
2. The original presenter uploads and byte-verifies that raster on the GPU.
3. The adapter maps its native BGRA bytes to an owned 8 × 8 grayscale plane. The conversion is exactly the same as giving Audio-Anchor the full-size grayscale plane and allowing its existing area reducer to reduce it.
4. Only the first accepted presentation of that uploaded raster publishes the grayscale plane to audio. Failed uploads, presentation retries and palette-only redraws do not publish extra frames.
5. A separate worker applies the selected audio controls through the original synthesis code and sends its PCM to Windows WinMM. Default routes call the unchanged native renderer directly.

The audio profile produces **120 stereo PCM16 frames per call at 48 kHz**: 400 image slots per audio second. The device clock drives playback. If an image is held or new images arrive more slowly, the last grayscale plane is reused and the existing sound naturally decays. The default routes and sound settings reproduce the earlier native Audio-Anchor output exactly; the merged interface exposes the original settings and operator choices.

For nondefault routes, the grayscale adapter applies the original binary operator chains separately to each of the eight image bitplanes, combines them with 64-bit arithmetic, and uses the original monitor normalization before synthesis. This retains the original integer Haar/5/3 behavior instead of assuming those operators are linear on arbitrary grayscale values.

Audio represents the **selected observer raster before the GPU color palette**. The six view selectors affect its input. Hue, saturation, exposure, contrast and palette-only edits do not. This integration uses Audio-Anchor's current stateful sonification profile; the original reversible binary-image benchmark is separately retained under `vendor/audio/src`.

### Timing and counters

The adapter owns a bounded queue of 16 small images. A full queue drops a new audio input and increments `DROPPED_INPUTS`; it never waits for audio-device progress on an optical thread. Four audio buffers hold 20 ms of PCM. Queueing and the Windows device add latency, so accepted GPU presentation and speaker output are not claimed to be simultaneous.

The exit summary reports presented snapshots, fresh and held audio blocks, dropped inputs, inputs left at close, PCM seconds queued, maximum input age and all-buffers-returned events. Held blocks are expected while paused; they are not automatically playback errors. PCM queued is not a measurement of sound reaching a speaker.

The optical publication target remains 400 FPS. Integration adds conversion and audio work, so achieved FPS and adaptive-quality choices must be measured on the target machine.

## Source preservation

| Engine | Pinned commit | Location |
| --- | --- | --- |
| [Audio_Engine](https://github.com/randogelist/Audio_Engine) | `cfefe233bc41c207857f121ff17e72239c54434d` | `vendor/audio` |
| [CCD-CACHE-RAM-PCIE-GPU](https://github.com/randogelist/CCD-CACHE-RAM-PCIE-GPU) | `59edfd424297730f912c64d6e4f8a63e40c9b35f` | `vendor/optical` |

`upstream-lock.json` records the original Git blob hash of each vendored file. `scripts/verify_upstream.py` rejects missing, modified or unlisted files. Distribution archives, wheels and binary artwork are excluded. The integration adds files under `src/`; it does not patch either engine or write to either upstream repository.

`src/optical_host.c` includes the original optical `main.c` with scoped redirects for the presenter boundary, window wrapper and entrypoint. The added window wrapper supplies the audio pages and forwards optical interactions to their original handlers. All numerical kernels, worker placement, adaptive rules, vendored UI code, GPU presenter code and Audio-Anchor synthesis sources remain original.

## Build and validation

For a native Windows source build, put **Zig 0.14.1, CMake, Ninja and Python 3** on PATH, then run `build.cmd`. The audio library is statically linked; no separate audio DLL is required.

External CI builds the full Windows executable and runs device-independent tests on Linux and Windows:

- Full-resolution grayscale versus adapter-reduced input: exact PCM and history comparison through the unchanged audio library.
- Default merged-renderer PCM/history versus the original native API; live settings, mute continuity, remembered layer presets and custom operator routes.
- Presentation gating, retries, replacement, ownership, resets and pass-through behavior using a mock presenter.
- The upstream audio differential reference and optical Berry, Halley and observer oracles.
- Every vendored file checked against its pinned original hash.
- The actual Windows executable launched with `--audio-off --help`, without opening hardware.
- Every pinned original checked again inside the final downloadable ZIP.
- Actual merged Windows controls exercised without engine devices; all three pages captured for layout review.
- The actual CMD launcher exercised against the unchanged native Windows CSV-opening helper, including a locked legacy file, unique run paths, explicit overrides, fallback and exit-code preservation.

Full optical startup, audible playback, combined FPS and physical audio/video latency require a native Windows run on the specified hardware. Hosted CI does not provide that hardware validation. See [the integration contract](docs/INTEGRATION.txt) and [project state](GPT.txt).

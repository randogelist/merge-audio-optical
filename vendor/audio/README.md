# Audio-Anchor

Audio-Anchor is a C11 library that renders successive square grayscale images into audio. Include `<audio_anchor.h>`, create one renderer per stream and pass it an `L × L` pixel plane. Each successful call fills one block of interleaved signed 16-bit PCM in a buffer you own.

The versioned contract is the [VXY1 visual input format](protocol/VXY1.md). It defines pixel order, intensity and packet framing. The renderer selects the audio profile. An application can feed the same input to a different synthesis implementation.

## Get the C package

| Package | Contents |
| --- | --- |
| [Windows x64 SDK](dist/AudioAnchor_C_SDK_0.1.0_Windows_x64.zip) | Public header, prebuilt DLL, import libraries, CMake package and a compiled WAV example |
| [Portable C source](dist/AudioAnchor_C_0.1.0_Source.zip) | C11 renderer, DSP sources, CMake project, input specification and standalone C example |

On Windows x64, download the SDK ZIP to Downloads using GitHub’s **Download raw file** button. Paste this line into Command Prompt from any directory to render a WAV from a changing grayscale image.

```cmd
mkdir "%TEMP%\AudioAnchorC010" 2>nul & tar.exe -xf "%USERPROFILE%\Downloads\AudioAnchor_C_SDK_0.1.0_Windows_x64.zip" -C "%TEMP%\AudioAnchorC010" && "%TEMP%\AudioAnchorC010\bin\audio_anchor_demo.exe" "%TEMP%\AudioAnchorC010\visual.wav"
```

## Link from a C application

Point `CMAKE_PREFIX_PATH` at the extracted SDK or an installed source build. Add these lines to your project's CMakeLists.txt after defining your executable.

```cmake
find_package(AudioAnchor 0.1 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE AudioAnchor::audio_anchor)
```

On Windows, place `bin/audio_anchor.dll` beside the resulting executable or add the SDK's `bin` directory to the process's `PATH`. For a source build, extract the portable archive and run these commands from the directory containing its top-level CMakeLists.txt. CMake 3.16 or later and a C11 compiler are required for this build.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --install build --config Release --prefix "/absolute/path/to/audio-anchor"
```

The source build creates a static library by default. Pass `-DBUILD_SHARED_LIBS=ON` at configure time for a shared build. Projects embedding the source with `add_subdirectory` can link the same target.

## Render one image

```c
#include <audio_anchor.h>

/* The caller creates one renderer for the stream and supplies the PCM buffer. */
int render_example(aa_renderer *stream, int16_t *pcm, size_t capacity)
{
    const uint8_t pixels[] = {0, 64, 128, 255};
    return aa_renderer_render_gray8(stream, 2, pixels,
                                    sizeof pixels, pcm, capacity);
}
```

Create the stream with `aa_renderer_create()` and check for a null return. Allocate at least `(size_t)aa_channels() * aa_frames_per_block()` individual `int16_t` samples per output block. On `AA_OK`, send the block to your sink at `aa_sample_rate()`. Reuse the renderer across images, call `aa_renderer_reset()` to return to a black reference, and call `aa_renderer_destroy()` when finished. The [complete WAV example](examples/c/main.c) handles the full lifecycle.

For an image already in C memory, the direct call borrows exactly `L * L` contiguous gray8 bytes in top-to-bottom, left-to-right order. For files or messages, `aa_renderer_render()` accepts a complete VXY1 packet containing the same pixels. Both entry points share one renderer and produce the same audio from the same starting state. [Public header](native/audio_anchor.h)

### Default rendering profile

Version 0.1.0 area-averages the image onto an 8×8 grid and applies the vertical, horizontal and 2D Walsh transforms before synthesis. It emits 120 stereo frames per update at 48 kHz, or 400 visual updates per second of audio. Motion triggers sound and a held image lets the sound decay. Different inputs can yield the same audio. The standalone [Windows GUI v6](dist/XY400_SoundGUI_v6_Windows_x64.zip) exposes nine layer slots and sound controls. The C package uses the default profile. [GUI source](gui/v6/src)

## Optional Python binding

The Python binding exposes `visual_to_audio`, `Renderer` and `pack_frame` for the same visual packet and synthesis profile. Install it with `python -m pip install .` from this repository or use the [Windows x64 wheel](dist/audio_anchor-0.1.0-py3-none-win_amd64.whl).

## Original reversible benchmark

Audio-Anchor encodes an 8×8 binary image as a mono PCM waveform and decodes the image from its samples. The native C11 benchmark runs a generator, encoder and decoder on three physical cores sharing one L3 cache.

The initial Windows x64 benchmark measured **2,488,067.3 frame pairs/s** in four uncapped bursts. Each pair exercised both round-trip orders. All 8,388,608 uncapped round trips were exact, and all 12,800 paced round trips met their 2.5 ms deadline. The 44.1 kHz audio format stayed fixed throughout the CPU test.

[Initial benchmark anchor, seeds and timing](benchmarks/xy400-trio-ratesigma-v1.md) · [Windows x64 runner](dist/XY400_Trio_RateSigma_v1_Windows_x64.zip) · [Build instructions](benchmarks/runner-guide.txt) · [Source](src)

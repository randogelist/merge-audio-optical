# Initial benchmark anchor · XY400 Trio RateSigma v1

On 18 November 2026, a native Windows x64 run measured **2,488,067.3 frame pairs/s** across four uncapped bursts on three physical cores sharing one 96 MiB L3 cache. Each pair comprised one image → PCM → image round trip and one canonical PCM → image → PCM round trip. All **8,388,608 uncapped round trips** returned their original values.

| Measurement | Observed result |
|---|---:|
| Uncapped frame pairs | 4,194,304 |
| Combined measured burst duration | 1.685768 s |
| Total round trips per second, both orders combined | 4,976,134.6 |
| Uncapped pair rate divided by the 400/s pacing target | 6,220.17× |
| Paced round trips completed within the 2.5 ms deadline | 12,800 / 12,800 |
| Forward PCM samples compared between modes | 705,600 |
| Changed samples in that comparison | 0 |

The ratio uses the intentionally imposed 400/s schedule as its denominator. The audio representation was an 8×8 binary image, with 44,100 Hz mono PCM16 and a 400 image/s timebase throughout. Each run processed data in memory. The measurement covers four bursts of about 0.42 s each. USB transfer, headset playback and long-duration throughput were outside the experiment.

## Configuration and method

Windows reported two unified L3 cache records in processor group 0. The three workers used L3 record 0 (mask `0x000000000000ffff`, 64-byte cache lines). Core records 0, 1 and 2 ran the generator, encoder and decoder on logical CPUs 0, 2 and 4 respectively. The topology did not supply a unique common processor-die record. A four-slot ring linked the workers, and Windows QPC ran at 10,000,000 ticks/s.

Four OS-generated seeds each drove one 1,600-pair paced run and one 1,048,576-pair uncapped run. Their execution order alternated by seed. For each direction the runner compared every returned image pixel or valid PCM sample with its source. The reverse-order source was a canonical waveform produced by the codec's column alphabet.

## Replay inputs and measured results

| Seed | First run | Uncapped pairs/s | Matched PCM amplitude σ, both modes (PCM16 counts) |
|---|---|---:|---:|
| `0xec3173d815895a49` | Paced | 2,457,389.0 | 159.671466 |
| `0x289cd2c46d393dd2` | Uncapped | 2,448,105.0 | 159.454643 |
| `0x5661629f44d7a387` | Paced | 2,529,490.5 | 159.458784 |
| `0xa26338766bc2598b` | Uncapped | 2,519,387.8 | 159.540547 |

The source fingerprints are FNV-1a64 over the eight column bytes of each generated mask, in frame order. The reverse-source hash covers the mask used to assemble its canonical PCM input. Independent regeneration reproduced all 16 reported hashes and the four printed waveform standard deviations. Timing comes from the native Windows console output.

| Seed (suffix) | First 1,600 forward | First 1,600 reverse | Full uncapped forward | Full uncapped reverse |
|---|---|---|---|---|
| `5a49` | `7041f3ca489902f8` | `916c2117535358e9` | `06b413b882443f26` | `3339bb53f2b631cb` |
| `3dd2` | `294ca266bf30367e` | `91778673b448cdb8` | `6f60553e550853b3` | `7fc075a123742d8d` |
| `a387` | `1b0a3b12c8d46631` | `d6f370ed86246f1a` | `6e4b406eda2f8ec6` | `f0d0b101d41868c5` |
| `598b` | `8513d18d5d778cfc` | `9d2b77384cb875c1` | `4d5fb55f405be4b1` | `fa1fd505e82cd4d0` |

## Timing spread

| Population σ on matched inputs | Paced (µs) | Uncapped (µs) | Δ (µs) |
|---|---:|---:|---:|
| Image round-trip latency | 0.391 | 0.933 | +0.542 |
| Canonical PCM round-trip latency | 0.561 | 0.930 | +0.369 |
| Time between successive image completions | 3.893 | 0.906 | −2.987 |
| Time between successive canonical PCM completions | 3.938 | 0.906 | −3.032 |

Latency starts at the producer's actual offer, includes waiting for a slot, and ends after verification. The gap is the elapsed time between consecutive completions in the same direction. Each timing comparison pooled the first 1,600 pairs of each seed, covering 6,400 latencies and 6,396 within-run gaps per direction and mode. The uncapped prefix covered a much shorter wall-clock interval than the paced prefix. Latency σ rose on all four seeds. Absolute gap σ fell on three. Across the full uncapped runs, p99 was 2.6 µs for the image round trip and 2.8 µs for the canonical PCM round trip.

## Run on Windows

Save the [Windows x64 ZIP](../dist/XY400_Trio_RateSigma_v1_Windows_x64.zip) in Downloads. From any directory in Command Prompt, this line repeats the experiment with four fresh seeds.

```cmd
mkdir "%TEMP%\XY400RateSigmaV1" 2>nul & tar.exe -xf "%USERPROFILE%\Downloads\XY400_Trio_RateSigma_v1_Windows_x64.zip" -C "%TEMP%\XY400RateSigmaV1" && "%TEMP%\XY400RateSigmaV1\run.cmd" --trials 4 --seconds 4 --frames 1048576
```

After extraction, this command regenerates the first measured seed's inputs. To replay any other row, substitute its full seed. A single-seed invocation starts with the paced run. Timing varies with the execution environment.

```cmd
"%TEMP%\XY400RateSigmaV1\run.cmd" --seed 0xec3173d815895a49 --seconds 4 --frames 1048576
```

**Package SHA-256** `2493439aa6cd0094ff42f6c175e5bdb03270ed133bf847020dc2fde3b4a67d09`

[Runner guide and build commands](runner-guide.txt) · [C11 source](../src)

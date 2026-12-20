# Listen audio processor

ListenAudio is a standalone Windows 11 x64 audio processor using FxSound DSP. It captures Spotify's process tree, applies a ten-band equalizer and the DJgpt preset, and restores Spotify's previous audio routes on exit. It runs from a terminal without the Listen desktop application.

The processor is licensed under AGPL-3.0-or-later. The complete DSP and support-library source required to build it is included in `external/fxsound`. Original copyright and license notices are retained. The separate FxSound driver has notices in `tracker/licenses/fxsound-driver` and corresponding source in `tracker/licenses/FxSound-driver-source.zip`.

## Build

Install Visual Studio 2022 C++ Build Tools with the Windows SDK, then run PowerShell from this directory.

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tracker/native/build.ps1
```

The build writes `tracker/native/ListenAudio.exe`. This is the processor source shipped with Listen 1.5.3. The visual analyzer reads the stereo PCM sent to the output. Audio processing, the DJgpt preset and buffering are unchanged. The prebuilt executable's SHA-256 is recorded in the release notes.

FxSound DSP is based on upstream commit `4383180e02ff435d191f71220e8da41f9fa06951`. Local changes initialize the preset-list pointer and replace release-build error dialogs with logging. The Windows bridge supplies process capture, buffering, route restoration and the commands below.

## Run independently

Use `--inspect` to list output device IDs. Select a physical output, then pass its ID and a writable route-journal path to `--run`.

```powershell
.\tracker\native\ListenAudio.exe --inspect
.\tracker\native\ListenAudio.exe --run .\tracker\native\testdata\DJgpt.fac "OUTPUT_DEVICE_ID" .\routes.txt
```

The FxSound virtual audio driver must be available. The processor supports `--setup-driver` when the signed driver files are placed in an adjacent `driver` directory. Windows requests administrator approval for driver installation. `--routes` reads Spotify's audio routes. `--recover PRESET OUTPUT_DEVICE_ID JOURNAL` restores a saved route journal.

While running, type one command per line on standard input.

| Command | Behavior |
| --- | --- |
| `power 0` / `power 1` | Bypass or enable processing |
| `gain INDEX DB` | Set a band, indexed 0–9, between −12 and +12 dB |
| `effect INDEX VALUE` | Set an effect, indexed 0–4, between 0 and 10 |
| `reset` | Reload the DJgpt preset |
| `quit` | Stop and restore previous Spotify routes |

Standard output contains one JSON object per line. `devices` messages describe output endpoints. `preset` messages describe frequency, gain and effect values. `audio` messages contain activity, sample rate, ten coarse spectrum magnitudes and buffering telemetry. Their `visualizer` object adds 64 logarithmic frequency bands, 128 pairs of waveform minima and maxima, RMS, peak amplitude and the age of the last analyzed buffer. The analyzer uses a 2,048-sample Hann window on each channel, preserving out-of-phase stereo energy. Analysis and roughly 60 reports per second run separately from audio rendering and routing checks. `error` messages contain a readable failure. Spectrum values describe the signal and carry no application code or listening history.

Any client can send these commands and read the JSON output. The processor has no dependency on the Listen dashboard, database or updater. The included `tracker/native/check.py` is a separate command-line client that checks preset values, bypass, reset, buffering and route restoration. It briefly changes Spotify's audio route and restores it after the check.

## Licensing boundary

This repository contains the processor, its required build source, its preset, its test client and its notices. The Listen desktop client is developed separately. AGPL rights to this processor and earlier AGPL releases continue to apply. A separate process boundary alone does not determine whether a particular integration is an independent work under copyright law.

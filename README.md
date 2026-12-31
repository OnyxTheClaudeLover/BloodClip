# BloodClip

Instant replay for Windows games. BloodClip keeps the last 15 seconds to 10 minutes of play ready. Press **F8** and that stretch is saved as an MP4 while recording carries on.

![BloodClip home screen while recording](docs/home.png)

## Why I made it

I wanted a lighter Medal: a clipping app that saves the last moments of a game and otherwise stays out of the way. BloodClip needs no account, runs without an internet connection and keeps every clip on your own PC.

## What it does

- Records a display, a game or any window, up to 4K and 120 FPS if your graphics card can keep up
- Uses the graphics card's own encoder (H.264, HEVC or AV1), or the CPU if there is none
- Mixes game audio and microphone, or records only the game's sound
- Saves with a hotkey, the tray menu, a button, or by saying "clip that". Speech is recognized offline and is off until you turn it on
- Stays small: 10 to 16 MB in Task Manager while recording 1080p60 with an AMD graphics card, measured with replays of 15 seconds and 2 minutes
- Confirms with a small overlay that never takes focus, lets clicks through and is left out of your clips
- Plays, searches, renames, favorites and deletes clips in the app
- Has nine themes, full keyboard control, larger text and reduced motion

It never injects anything into games.

## Install

You need Windows 11, or Windows 10 version 2004 or later, 64-bit, with a graphics card that supports DirectX 12.

1. Download **[BloodClip-Setup.exe](https://github.com/OnyxTheClaudeLover/BloodClip/raw/main/download/BloodClip-Setup.exe)**.
2. Run it. It installs for your account only and needs no administrator rights.
3. Windows SmartScreen may warn you, because the app is not signed. Choose **More info**, then **Run anyway**. [SHA-256 checksums](download/SHA256SUMS.txt) are there if you want to check the file first.

No installer? Unzip **[BloodClip-portable.zip](https://github.com/OnyxTheClaudeLover/BloodClip/raw/main/download/BloodClip-portable.zip)** anywhere and run `BloodClip.exe`. Create a folder called `data` beside it to keep settings, logs and thumbnails there instead of in `%LOCALAPPDATA%\BloodClip`.

To remove it, use **Settings > Apps** in Windows. Your clips stay.

## Use it

1. On first start, pick what to record and press **Start recording**. Nothing is recorded before that.
2. Play, then press **F8** to save. Change the key, clip length, resolution, frame rate and quality in the app.
3. Clips land in `Videos\BloodClip`. Open **Clips** to watch and manage them.

Closing the window keeps BloodClip in the tray. Exit from the tray menu.

Upgrading: run the new Setup. It closes the running copy and keeps your settings and clips.

Medal and some other recorders also use F8. If the Hotkeys page says a key is taken, pick another one there.

| Recording | Themes |
|---|---|
| ![Recording settings](docs/recording.png) | ![Theme picker](docs/themes.png) |

## Settings worth knowing

- **Overlay & sounds:** how long the card stays, its size, opacity and display, five sounds with their own switches, volume, and your own WAV or MP3 files.
- **Appearance:** nine themes, including Match Windows and High contrast, plus any accent color.
- **Accessibility:** text size, interface scale, high contrast, reduced motion and transparency. The app works from the keyboard with Tab, Shift+Tab, arrow keys, Enter and Escape.

## How it works

| Part | Language | What it does |
|---|---|---|
| `app/` | Blood | UI, state, settings, themes, library, hotkey rules, bitrate and size estimates, quota cleanup |
| `engine/` | C++ | `bloodcap.dll`: Windows Graphics Capture, D3D11 scaling, Media Foundation encoding, WASAPI, replay ring, MP4 writer, tray, hotkeys, overlay, sounds, Windows speech |
| `vendor/` | Blood, C | Official `ui` packages from Blood v0.0.28 with the small changes listed in `vendor/README.md` |

Blood calls the engine through eight C functions declared in `app/engine.blood`. The engine exists because Blood has no bindings for these Windows media interfaces. It links only system DLLs; H.264, HEVC, AV1 and AAC encoders come from Windows and the graphics driver (NVENC, AMF, Quick Sync), so FFmpeg is not needed.

## Build

Pinned toolchain: Blood 0.0.28.

**Windows:** install Blood, LLVM 16+, Visual Studio Build Tools with a Windows SDK, and MinGW-w64 GCC 13+ (for the engine). Then, in an x64 Native Tools prompt:

    powershell -File build.ps1          # engine, app, tests
    powershell -File build.ps1 -Package # also the portable zip and installer
    powershell -File build.ps1 -PackageOnly # portable zip from an existing dist folder
    powershell -File test.ps1           # logic tests, then on-screen integration tests

To skip the engine, put `bloodcap.dll` from the portable zip in `dist\BloodClip\` and run `build.ps1 -SkipEngine`. The import library is in `app/native/`, so that needs no MinGW.

**Linux cross-build:** `./build.sh`. This is how the release files were made; the script documents the sysroot it expects.

## Tested

Tested on Windows 11 with an AMD Radeon graphics card. NVIDIA and Intel encoders, Windows 10, sleep and resume, and a real microphone have not been tried on real hardware yet. The installer was only tested under Wine. If something breaks, please open an issue.

## Limits

- Windows shows a yellow border around captured windows on Windows 10. Windows 11 lets BloodClip turn it off.
- Protected video (streaming apps) records black, by design of Windows. BloodClip never injects into games.
- The replay is kept in a temporary file, not in BloodClip's own memory. Only BloodClip can open it, and Windows erases it when BloodClip quits, even after a crash. Windows normally holds such a file in spare RAM and writes it to the drive only when that RAM is needed, so some footage can reach the drive before you save. Ten minutes at 4K Ultra needs several gigabytes; the Recording page warns first. With less than 2 GB to spare on the drive, the replay stays in memory instead.
- The graphics driver reserves more than Task Manager's Memory column shows: about 240 MB while recording on the test PC. Without a hardware encoder, BloodClip itself measured 26 MB.
- Changing frame rate, resolution, codec, quality or source restarts the buffer.
- Voice clipping needs an English Windows speech recognizer, which most PCs already have.
- Exclusive full screen games can cover the overlay. The sound still plays.
- Sliders reach screen readers as buttons with their value as help text, because Blood's toolkit has no slider role yet. The number box beside a slider is a normal text field.
- The app is unsigned, so SmartScreen may ask once.

## License

[MIT](LICENSE). Bundled parts have their own terms, listed in [LICENSES.txt](LICENSES.txt).

BloodClip is not affiliated with Medal or the Blood project.

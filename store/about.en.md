# LevelUP Cloud Gaming

**Big cloud games, fitted to your handheld.**

LevelUP is a cloud gaming client tuned specifically for the R36S (RK3326, 640×480) running Gizlet OS. Connect to Wi-Fi, pick a game from the cloud library and start streaming with the handheld's own controls. The game runs in the cloud, so the R36S only decodes and displays the picture—no local installs and no waiting for handheld-class graphics.

## Features

- **Cloud game library** — sign in to load games, categories and cover art, with search, recent games and favourites.
- **One-tap streaming** — select a game to request a cloud instance and start streaming; the instance is released when you leave.
- **Handheld controls** — use the D-pad and ABXY in the lobby and in game, with button mapping, stick dead-zone and rumble settings. Gamepad packets use the official controller-count/vpadId layout, so cloud games with pre-assigned controller IDs also recognise the pad.
- **Stream settings** — choose streaming resolution (automatic by device / 720p / 1080p), bitrate and input options. 720p is recommended on the R36S.
- **R36S-specific work** — fixes Gizlet library search, resource paths, single-PCM software mixing and H.264 hardware decoding. The R36S's stateless V4L2 decoder is used through GStreamer `v4l2slh264dec`, with automatic FFmpeg software fallback.
- **Lower latency and power** — syncs the upstream v0.4.25 frame-scheduling optimizations (low-latency frame queue, keyframe recovery, frame buffer reuse) and power savings (lobby idle frame limiting and background suspend).
- **Built-in help** — the quick menu includes a FAQ for common connection errors, and the failure dialog shows likely causes and fixes inline.
- **In-app updates** — checks GitHub acceleration mirrors first, downloads and verifies the new `.gzl`, then hands it to Gizlet's Store for the on-screen install confirmation.

## Getting started

1. Connect the handheld to **Wi-Fi** (5 GHz is recommended).
2. Launch **LevelUP** from the Gizlet app shelf.
3. On first use press **X** to sign in: scan the QR code on screen with your phone. The session is remembered.
4. Use the **D-pad** to choose a game and press **A** for details; start it from there. Press **Y** to search, **L / R** to switch category.
5. While streaming, the handheld buttons go to the cloud game. Open the in-app menu to pause, change volume/resolution or exit. Returning to the lobby releases the cloud instance.
6. When finished, press **B** to go back or quit to the launcher from the quick menu.

## Controls

- **D-pad** — move focus
- **A** — open game details / start
- **B** — back / close dialog
- **X** — sign in / account
- **Y** — search games
- **L / R** — previous / next category
- **Start** — quick menu / settings
- **Select** — refresh list / clear search

In stream the buttons belong to the game; remap them in LevelUP's input settings.

## Tips

- The first launch of a game can take a few seconds while the cloud starts an instance and establishes the WebRTC connection. Later launches are faster.
- If playback stutters, check Wi-Fi signal or lower the bitrate in settings. The R36S screen is 640×480, so 720p is already sharp enough.
- The in-game pause menu shows the active decoder: `V4L2SL(Gst)` means R36S hardware decoding; `SW` is the software fallback.
- A valid LevelUP cloud-gaming account is required. The game list and playable titles come from the cloud service.
- Installed from the Gizlet Store, the Store checks for updates in the background. The in-app “Check for updates” action also checks the GitHub acceleration mirrors and downloads the new package there.
- Cartridge icons and cover/screenshot art are for presentation; game names and images remain the property of their respective owners.

## Troubleshooting

- **No game audio** — check system volume. This version mixes game audio and UI sounds into one SDL playback device, so the R36S's single hardware PCM is no longer occupied twice.
- **Missing text** — this version resolves fonts, language packs and icons relative to the app itself rather than the build machine's `/usr/local/share`.
- **Won't start** — make sure the R36S `aarch64-unknown-linux-gnu` + `lite` package is installed. The app log is `levelup.log` in the app's save folder.
- **Update check failed** — a GitHub mirror may be temporarily unavailable; the app tries several in order. Try again later.

## Privacy

LevelUP handles only the account, device, network and controller input information needed to run cloud gaming. It includes no advertising or third-party behavioural analytics SDKs. See the full [Privacy Policy](https://github.com/John-L-CN/levelup-desktop/blob/main/PrivacyPolicy.md).

## Credits and licence

LevelUP builds on the Borealis client architecture from [Moonlight-Switch](https://github.com/XITRIX/Moonlight-Switch) and uses SDL2, FFmpeg, Opus, libdatachannel, mbedTLS, cURL and nlohmann/json. UI and cloud-gaming protocol work is maintained by the LevelUP project.

Released under **GPL-3.0-or-later**; the full licence text is in the project repository.

<h1 align="center">
  <img src=".github/assets/christmas.svg" alt="Reolink Native Linux Client" width="100%">
</h1>

<p align="center">
  A native Linux desktop client for Reolink cameras and NVRs.<br>
  Live view, synced playback, PTZ, events and device settings. C++ and Qt 6: no Wine, no Electron.
</p>

<p align="center">
  <a href="https://github.com/TodesengelX/reolink-native-linux/actions/workflows/ci.yml"><img src="https://github.com/TodesengelX/reolink-native-linux/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://github.com/TodesengelX/reolink-native-linux/releases/latest"><img src="https://img.shields.io/github/v/release/TodesengelX/reolink-native-linux" alt="Latest release"></a>
  <a href="https://github.com/TodesengelX/reolink-native-linux/releases"><img src="https://img.shields.io/github/downloads/TodesengelX/reolink-native-linux/total" alt="Downloads"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-blue.svg" alt="License: MIT"></a>
</p>

<h3 align="center">🎄 Merry Christmas! Version 0.4.0 is our present to you 🎁</h3>

<p align="center">
  It's the biggest release yet: two-way talk, both lenses of dual-lens cameras, a new Events page,<br>
  and hundreds of camera, NVR and Home Hub settings. <a href="CHANGELOG.md">Unwrap the full list</a>.<br>
  Thank you to everyone who reported a bug, sent a fix or tested on their own cameras.<br>
  May your holidays be cozy and the only thing on your cameras tonight be a sleigh. 🦌
</p>

<p align="center">
  <a href="https://www.paypal.com/donate/?hosted_button_id=WZ7JHY7H2JRAW"><img src="https://img.shields.io/badge/%F0%9F%A5%9B_Buy_me_an_eggnog-PayPal-B3121D?style=for-the-badge&logo=paypal&logoColor=white&labelColor=14592E" alt="Buy me an eggnog: donate with PayPal"></a>
</p>

<p align="center">
  <b>Help keep Claude on the team 🤖</b><br>
  <sub>This app is free, has no ads, and is built with Claude Code, a subscription I pay for out of my own pocket.</sub><br>
  <sub>If the app earned a spot on your nice list, the price of an eggnog helps cover the next month of fixes and features.</sub><br>
  <sub>Every cup goes toward the Claude subscription first, then camera hardware for testing. Thank you, and happy holidays!</sub>
</p>

<p align="center">
  <a href=".github/assets/live.jpg"><img src=".github/assets/live.jpg" alt="Live view: a dual-lens camera and two others from an RLN8-410 NVR" width="100%"></a>
</p>

A fully **native Linux desktop client** for Reolink cameras and NVRs — with everything in one window: the 1/2/4/6/8/9/12/16 live grid, synced multi-camera playback on one timeline, double-click maximize, fullscreen, PTZ, and a full device-settings surface.

**No Wine, no Electron, no web wrappers, no bundled third-party NVR software.** Compiled C++/Qt6 talking directly to the devices over their own protocols — including the native **Baichuan** protocol (TCP 9000), which is why live HD, recorded playback, and settings work reliably where third-party RTSP/HTTP tools struggle.

> **Status: alpha.** Actively developed against a real RLN8-410 NVR with PTZ, Duo 3 and dual-lens (OMVI X16) cameras, with community-confirmed setups on an RLN16-410 NVR, an RLC-823S1 standalone camera, a Home Hub Pro and Baichuan-only cameras. Live view with audio, playback, events, notifications, PTZ and device settings all work; two-way talk is new and hasn't been tried through a real camera yet; remote/P2P access doesn't work yet. Settings for hardware we don't own (Home Hub, battery cameras, doorbells, chimes, IoT lights) are untested: [reports](../../issues) are welcome. Battery cameras (Argus series) work only through a Reolink Home Hub or NVR for now; on their own they speak a UDP protocol the app doesn't support yet.

Grab the [latest release](../../releases/latest), and see the [changelog](CHANGELOG.md) for what's new. Found a bug? [Issues](../../issues).

## Screenshots

<table>
  <tr>
    <td width="50%"><a href=".github/assets/ptz.jpg"><img src=".github/assets/ptz.jpg" alt="PTZ panel with tracking on a dual-lens camera"></a></td>
    <td width="50%"><a href=".github/assets/playback.jpg"><img src=".github/assets/playback.jpg" alt="HD playback of both lenses of a dual-lens camera"></a></td>
  </tr>
  <tr>
    <td align="center"><b>PTZ</b>: 3D positioning, pad or joystick, zoom and focus, presets, tracking</td>
    <td align="center"><b>Playback</b>: both lenses side by side, with detection markers on the timeline</td>
  </tr>
  <tr>
    <td width="50%"><a href=".github/assets/playback-sync.jpg"><img src=".github/assets/playback-sync.jpg" alt="Synced playback of four cameras on one timeline"></a></td>
    <td width="50%"><a href=".github/assets/events.jpg"><img src=".github/assets/events.jpg" alt="Events page with filters and a built-in player"></a></td>
  </tr>
  <tr>
    <td align="center"><b>Synced playback</b>: four cameras on one timeline, a lane each</td>
    <td align="center"><b>Events</b>: detections with snapshots, filters and one-click playback</td>
  </tr>
</table>

## Install

### AppImage — download and run (no dependencies)

Grab the latest `.AppImage` from the [**Releases**](../../releases) page, then:

```sh
chmod +x reolink-native-linux-x86_64.AppImage
./reolink-native-linux-x86_64.AppImage
```

The AppImage needs a 2024-or-newer distribution (glibc 2.38 or later): Ubuntu 24.04, Linux Mint 22, Debian 13, Fedora 39 or newer. On older ones, such as Ubuntu 22.04, Mint 21 or Debian 12, it stops with `GLIBC_2.38 not found`; use the Flatpak instead.

### Flatpak

Download the `.flatpak` bundle from [Releases](../../releases) and:

```sh
flatpak install --user ./reolink-native-linux.flatpak
flatpak run io.github.todesengelx.ReolinkLinux
```

In 0.4.2 and older, video stays black in the Flatpak when KDE is set to draw apps without the graphics card ([#70](../../issues/70)). Newer versions show it, but the processor does the work. To check the setting:

```sh
kreadconfig6 --file kdeglobals --group QtQuickRendererSettings --key SceneGraphBackend
```

If it prints `software`, this puts it back to automatic for all KDE apps:

```sh
kwriteconfig6 --file kdeglobals --group QtQuickRendererSettings --key SceneGraphBackend --delete
```

*(A Flathub listing — `flatpak install flathub io.github.todesengelx.ReolinkLinux` — is planned.)*

### Arch Linux

Not on the AUR yet — build from the repo's PKGBUILD:

```sh
git clone https://github.com/TodesengelX/reolink-native-linux.git
cd reolink-native-linux/packaging/aur && makepkg -si
```

### Build from source

```sh
cmake -S . -B build -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/reolink-client
```

Requires Qt 6.8+ (base / declarative / multimedia / shadertools / tools), FFmpeg dev headers, libcurl, libsecret, sqlite and lz4. Optional: webrtc-audio-processing (1.x or 2.x) for echo cancelling in two-way talk, and qrencode for the QR code on the UID page. Run the tests with `ctest --test-dir build`.

## Features

- **Live view** — 1/2/4/6/8/9/12/16 grid that picks its shape from the window, in HD with one or two cameras; **dual-lens cameras** as picture in picture, side by side or two panes; **two-way talk** with echo cancelling and, on doorbells, fun voices; drag cameras in from the sidebar or between cells to arrange them (the layout persists); hardware-accelerated H.264/H.265 decode (VAAPI/NVDEC) with software fallback, or software only if your graphics card is busy (a switch in Settings → This computer); double-click a camera (or single-click it in the sidebar) to maximize; hide the device list with Ctrl+B, and press F1 for every shortcut; F11 fullscreen, with an on-screen exit for touchscreens; per-pane floating toolbar (SD/HD remembered per camera, **audio** (the camera you listen to is remembered), snapshot, record, digital zoom (scroll to zoom at the mouse pointer, drag to pan), PTZ, talk, siren, **spotlight/floodlight**, pop-out); **battery cameras sleep until you click them**, so an open grid doesn't drain them; the arrangement and the camera you're listening to survive restarts, and in single view the sound follows the camera on screen; switching to Events or Settings and back is instant (streams stay connected in the background), and coming back from Playback shows each camera's last picture while it reconnects; auto-reconnect, and a camera that can't play says why; a camera in **Privacy Mode** says so, with a button to turn it off; streaming pauses while the window is hidden in the tray. Light controls distinguish Spotlight from Floodlight using device capabilities and expose brightness in Settings when the camera reports it. Maximized/pop-out HD streams use Baichuan, which avoids the corruption some Reolink NVRs emit on their RTSP main stream.
- **PTZ** — a side panel on PTZ cameras: an eight-way pad or a joystick (push further to move faster), **3D positioning** (click to centre, drag a box to zoom into it, double-click to zoom in, scroll to zoom), zoom and focus sliders with the lens's real position and an **Auto focus** button, presets as picture cards, patrol routes with a schedule, home position with return-when-idle, AI auto-tracking settings, tap to focus, calibration and privacy masks. On a dual-lens camera, click the wide picture to aim the PTZ lens. Arrow keys, `+`/`−` and `[`/`]` drive it from the keyboard. Works through an NVR: where the NVR ignores or refuses the HTTP command, the app uses the native Baichuan request instead.
- **Playback** — month calendar, a timeline with **detection markers read from the device's own event index** (person, vehicle, animal and motion in their own colours, each switchable, with the day's count), recording search, in-place seek and a live playhead, pan/zoom the timeline (clicks snap to nearby recordings), **playback speed** from 0.25× to 16×, **thumbnails** along the timeline and a list of recordings with covers, previous / next event and 5-second skips, an event type filter, both lenses of a dual-lens camera, encrypted recordings, HD playback over Baichuan, recorded audio. **Clip export** over Baichuan: presets from 15 seconds to 10 minutes, or drag across the timeline to pick any range up to a day, in HD or SD, to a folder you choose; a progress window offers Open file / Open folder when it's done, and clips keep the camera's orientation. **Synced multi-camera playback**: a 4-pane grid driven by one timeline showing every camera's coverage as per-camera lanes, with one playhead driving all panes to the same moment — drag cameras in, swap panes without interrupting their streams, double-click to maximize with an SD/HD toggle, digital zoom in every pane.
- **Honest failure handling** — unreachable devices show why and retry themselves with backoff; sign-in failures surface the device's attempts-left lockout warning and are never auto-retried; right-click a device to Reconnect or fix its credentials in place; adding a device validates it first, so a typo'd address or wrong password is an inline message instead of a stuck row. Per-camera **Rotate view** override for devices whose firmware misreports orientation, applied to recordings and exports too. If the system keyring can't store passwords, the app says so instead of silently forgetting them.
- **Events** — the NVR's or Home Hub's **own event log**, so nothing is missed while the app is closed, with thumbnails, type and camera filters, a clip player beside the list on wide windows, and new detections showing up within seconds. Smart Security Summary and Weekly Insights on devices that make them. Devices without a log get the app's own detections: repeated events merge, plain motion can be hidden, and events older than 7 days are deleted. Opening one jumps to playback zoomed in on the event (or shows its snapshot when nothing was recorded).
- **Background monitoring** — lives in the system tray with the window closed, so alerts keep arriving; optional start-on-login. Desktop notifications fire for detections (set per device, camera, detection type and schedule under Settings → Notifications → Event Notifications, and can be turned off) and for cameras or the NVR going offline; clicking one opens the app and plays that event back.
- **Devices** — NVR shown as an expandable parent with its cameras nested, each with its IP address; right-click for Properties / Settings / Reboot / Remove. Adding scans the network and can add every device it finds with one set of credentials. Cameras that only speak Baichuan (no HTTP or RTSP) are supported, and so are NVRs with their web ports turned off (newer RLN8-410 firmware ships that way): their cameras are listed over Baichuan, and the app explains how to turn HTTPS and RTSP on for PTZ and audio.
- **Settings** — split by what a change affects, so it's always clear whether you're changing one camera, the whole NVR or just this computer, and only what your device has is listed. **Camera**: picture, day and night, on-screen text, privacy masks (with free shapes and one set per lens where the camera has them), streams, recording schedules, detection (sensitivity, zones and object size per type and lens, line crossing and other Smart AI rules, sounds, tamper), PTZ (auto tracking, patrol and focus), light, siren, sounds and quick replies, battery and PIR, Wi-Fi, time lapse, scenes. **NVR / Home Hub**: adding and removing cameras on recorders that can manage them, email, FTP, buzzer, webhooks, network and ports (even with its web ports turned off), certificate, users, storage and USB export, date and time, firmware upgrade, auto reboot, diagnostics. **This computer**: language, hardware video decoding, HD in small grids, notifications, start at login. Camera settings run over the native Baichuan protocol, on one shared login per device, so they don't hit the NVR web server's under-load 502s.
- **Extras** — battery/solar status, doorbell answer surface, multi-monitor pop-out, fisheye dewarp shader, manual MP4 recording (stream-copy, kept upright), a built-in update checker with one-click self-update for the AppImage, German, Spanish and Russian translations (they follow the system language unless another is picked in Settings → This computer → General; the playback calendar's first day of the week always follows the system), and a log window there for bug reports, with passwords removed.

## How it talks to your devices

| Transport | Used for |
|---|---|
| **Baichuan** (TCP 9000) | The native app protocol: HD live + recorded playback, recording and event search, thumbnails, device settings, PTZ, two-way talk and detection alerts. The only transport for Baichuan-only cameras. Reliable under NVR load. |
| RTSP / HTTP-FLV | Live sub-stream grid and light playback scrubbing. |
| HTTP-CGI JSON API (:443) | Device discovery and validation, and the fallback for PTZ, detection and settings a device doesn't take over Baichuan. |

## Documentation

- **[CHANGELOG.md](CHANGELOG.md)** — what changed in each release.

## Licensing

MIT — see [LICENSE](LICENSE). Toolbar icons are Google's Material Symbols (Apache 2.0, see [src/ui/icons](src/ui/icons/README.md)); the fallback symbols are cut from Google's Noto fonts (OFL 1.1, see [src/ui/fonts](src/ui/fonts/README.md)). Camera messages are read with an altered version of [TinyXML](https://sourceforge.net/projects/tinyxml/) by Lee Thomason (zlib license, notice in [src/protocol/TinyXml.h](src/protocol/TinyXml.h)). Parts of the panorama code follow [OpenCV](https://opencv.org) (Apache 2.0, see [LICENSES/Apache-2.0.txt](LICENSES/Apache-2.0.txt)). All runtime dependencies are LGPL/MIT/Apache and dynamically linked; the Flatpak bundles its own LGPL build of FFmpeg. Parts of the protocol layer are based on the MIT-licensed `reolink_aio` project and Reolink's published HTTP API. No AGPL-licensed code is used.

## Disclaimer

Independent, unofficial project — not affiliated with, endorsed by, or supported by Reolink. "Reolink" is a trademark of its respective owner. Use with your own devices at your own risk.

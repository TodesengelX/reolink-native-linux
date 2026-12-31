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

| Area | What you get |
|---|---|
| **Live view** | Grids from 1 to 16 cameras, HD, hardware decoding, dual-lens layouts, two-way talk |
| **Saved layouts** | Named groups of cameras, full screen or in a window, on the display you choose |
| **PTZ** | Pad or joystick, 3D positioning, presets, patrols, auto-tracking |
| **Playback** | Synced multi-camera timeline, detection markers, 0.25× to 16× speed, clip export |
| **Events** | The device's own event log, with thumbnails, filters and a built-in player |
| **Notifications** | Desktop alerts for detections and offline devices, also with the window closed |
| **Devices** | NVRs, Home Hubs and standalone cameras, found by a network scan |
| **Settings** | Camera, NVR and Home Hub settings, showing only what your device has |
| **Reliability** | Automatic reconnect, clear error messages, protection against login lockouts |
| **Desktop** | Self-updating AppImage, Flatpak, system tray, multi-monitor, four languages |

Select a section for the details.

<details>
<summary><b>Live view</b></summary>

**Layout**
- Grids of 1, 2, 4, 6, 8, 9, 12 or 16 cameras that adapt to the shape of the window
- Drag cameras in from the sidebar or between cells; the arrangement survives restarts
- Double-click a camera to maximize it, press F11 for fullscreen, or pop it out to another monitor
- Dual-lens cameras as picture in picture, side by side or in two panes
- Fisheye dewarping

**Video**
- HD with one or two cameras in the grid, maximized or popped out; SD or HD is remembered per camera
- H.264 and H.265 decoding on the graphics card (VAAPI, NVDEC), with software decoding as fallback or by choice
- HD streams use Baichuan, which avoids the corruption some NVRs emit on their RTSP main stream
- Digital zoom at the mouse pointer, and drag to pan
- Switching to Events or Settings and back is instant, as streams stay connected; they pause while the window is hidden in the tray
- Coming back from Playback shows each camera's last picture while it reconnects

**Controls on each camera**
- Audio, snapshot, recording, PTZ, siren, and spotlight or floodlight, with a brightness setting where the camera has one
- Two-way talk with echo cancelling, and fun voices on doorbells
- The camera you listen to is remembered, and in single view the sound follows the camera on screen
- Manual recording to MP4 without re-encoding, kept upright

**Camera states**
- Battery cameras sleep until you click them, so an open grid doesn't drain them
- Cameras in Privacy Mode say so and have a button to turn it off
- Lost connections come back by themselves, and a camera that can't play says why
- Battery and solar status, and a screen for answering the doorbell

</details>

<details>
<summary><b>Saved layouts</b></summary>

- Save what Live View shows under a name, or put a layout together on the Saved layouts page
- Open it full screen or in a window, on the display you choose or the one the app is on, and at start if you like
- Several can be open at once; a layout waits for a display that isn't connected
- A camera plays in one place at a time, as NVRs serve only a few streams; you can raise that limit in the settings
- Duplicate a layout to make a variation of it
- The displays stay on while a layout is showing, unless you turn that off

</details>

<details>
<summary><b>PTZ</b></summary>

- Eight-way pad, or a joystick that moves the camera faster the further you push it
- 3D positioning: click to centre, drag a box to zoom into it, double-click or scroll to zoom
- Zoom and focus sliders that show the lens's real position, auto focus and tap to focus
- Presets as picture cards, and patrol routes with a schedule
- Home position with return when idle
- AI auto-tracking settings, calibration and privacy masks
- Dual-lens cameras: choose which lens to move, or click the wide picture to aim the PTZ lens
- Keyboard control with the arrow keys, `+` / `−` and `[` / `]`
- Works through an NVR, also where the NVR ignores or refuses the HTTP command

</details>

<details>
<summary><b>Playback and export</b></summary>

**Finding a recording**
- Month calendar, and a timeline with thumbnails that you can pan and zoom; clicks snap to nearby recordings
- Detection markers from the device's own index: person, vehicle, animal and motion, each in its own colour with the day's count, and each can be hidden
- List of recordings with covers, and an event type filter

**Watching**
- HD playback with recorded audio, at 0.25× to 16× speed
- Previous and next event, and 5-second skips
- Up to four cameras in sync on one timeline, with a lane showing each camera's coverage
- Drag cameras in, swap panes without interrupting them, or double-click one to maximize it in SD or HD
- Both lenses of dual-lens cameras, encrypted recordings, and digital zoom in every pane

**Exporting**
- Presets from 15 seconds to 10 minutes, or drag across the timeline for any range up to a day
- HD or SD, to a folder you choose, with a progress window
- Clips keep the camera's orientation

</details>

<details>
<summary><b>Events and notifications</b></summary>

**Events**
- Read from the NVR's or Home Hub's own event log, so nothing is missed while the app is closed
- Thumbnails, filters by type and camera, and a clip player beside the list on wide windows
- Opening an event jumps to its recording, zoomed in on the timeline, or shows its snapshot when nothing was recorded
- Smart Security Summary and Weekly Insights on devices that make them
- Devices without a log get the app's own detections: repeated events are merged, plain motion can be hidden, and events are kept for 7 days

**Notifications**
- Desktop alerts for detections, and for cameras or NVRs that go offline
- Set per device, camera, detection type and schedule, or turned off
- Clicking an alert opens the app and plays the event
- Runs in the system tray with the window closed, and can start at login

</details>

<details>
<summary><b>Devices and reliability</b></summary>

**Devices**
- The network scan can add every device it finds with one set of credentials, and can look on other networks too
- NVRs show their cameras nested below them, each with its IP address; right-click for properties, settings, reboot, reconnect or remove
- Cameras that only speak Baichuan (no HTTP or RTSP) are supported
- So are NVRs with their web ports turned off, as newer RLN8-410 firmware ships them; the app explains how to turn on HTTPS and RTSP for PTZ and audio

**Reliability**
- Devices that can't be reached say why, and reconnect by themselves
- A refused login shows how many attempts are left and is never repeated automatically, so the device doesn't lock you out
- Address and password are checked before a device is added, and can be corrected in place later
- A Rotate view setting for cameras that report the wrong orientation, also used for recordings and exports
- Passwords are kept in the system keyring, and the app says so if that fails

</details>

<details>
<summary><b>Settings</b></summary>

Settings are split by what they affect. Camera settings use the Baichuan protocol over one shared login per device, which avoids the errors an NVR's web server gives under load.

| Applies to | What you can set |
|---|---|
| **Camera** | Picture, day and night, on-screen text, privacy masks (free shapes and one set per lens where the camera has them), streams, recording schedules, light, siren, sounds and quick replies, battery and PIR, Wi-Fi, time lapse, scenes |
| **Camera detection** | Sensitivity, zones and object size per type and lens, line crossing and other Smart AI rules, sounds, tamper alerts |
| **Camera PTZ** | Auto-tracking, patrols, focus |
| **NVR and Home Hub** | Adding and removing cameras, email, FTP, buzzer, webhooks, network and ports (also with its web ports turned off), certificate, users, storage and USB export, date and time, firmware upgrade, automatic reboot, diagnostics |
| **This computer** | Language, hardware video decoding, HD in small grids, streams per camera, notifications, start at login |

</details>

<details>
<summary><b>Desktop integration</b></summary>

- Update check at startup, with one-click updates for the AppImage
- English, German, Spanish and Russian, following the system language or your own choice
- Keyboard shortcuts throughout: press F1 for the list, or Ctrl+B to hide the device list
- On-screen button to leave fullscreen on touchscreens
- Log window for bug reports, with passwords removed

</details>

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

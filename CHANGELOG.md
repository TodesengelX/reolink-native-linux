# Changelog

All notable changes to this project are documented here.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and
versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html).
While the project is pre-1.0, minor versions may still change behaviour.

## [0.4.5] — 2027-01-01

### Added

- **Saved layouts**: name a group of cameras and show it full screen or in a
  window, on the display you choose, also when the app starts. The editor shows
  a small live picture of each camera. By default a camera plays in one place at
  a time, so Live View pauses it while a layout shows it (Settings → General →
  "Streams per camera" changes that), and the displays stay on while a layout is
  showing. Choosing a display hasn't been tested on KDE yet. Thanks to @vrtlvoid
  (#103, #106).
- The Add device window asks for other networks to scan when a scan finds
  nothing, so a separate camera network no longer has to be entered in the
  settings first. Thanks to @vrtlvoid (#98).
- The device scan also asks for devices by ONVIF and looks at the addresses this
  computer talked to lately, so it finds devices outside the usual address
  range, and finds others sooner. Thanks to @mwdiers (#105).

### Fixed

- SD streams of cameras behind an NVR kept reconnecting when the NVR has RTSP
  turned off, so the grid of four or more cameras showed no video. They now play
  over the native connection, as HD does ([#101], [#104]).
- Playback of a Home Hub used over port 9000 failed with "status 400" when the
  hub didn't send its camera list after the login ([#108]).
- A camera added by stream URL stayed blank when shown on its own, and a camera
  that reconnected opened its HD stream for a moment. Thanks to @vrtlvoid (#106).
- Adding a camera with "Use HTTPS" off failed with "HTTP 302" when the camera
  itself had HTTPS on. The app now switches to HTTPS and saves that ([#93]).
- In German, the Alerts card under Detection had the same name as the
  Notifications page it points to ([#93]).
- When the keyring is unlocked but holds no password for a device, the app says
  so at once instead of "waiting for the keyring…" for two minutes, and no
  longer tries the device with an empty password on its own.

[#93]: https://github.com/TodesengelX/reolink-native-linux/issues/93
[#101]: https://github.com/TodesengelX/reolink-native-linux/issues/101
[#104]: https://github.com/TodesengelX/reolink-native-linux/issues/104
[#108]: https://github.com/TodesengelX/reolink-native-linux/issues/108

## [0.4.3] — 2026-12-30

### Added

- The log names the graphics driver that draws the window, to help with
  reports of a black picture ([#70]).
- **Find cameras on other networks**: Settings → General → "Other networks to
  scan" takes the subnets the device scan should look at besides this
  computer's own, for example a separate camera network. On the command line,
  `--discover 192.168.20` scans one once. Thanks to @vrtlvoid (#98).

### Fixed

- Video stayed black when the app had to draw without the graphics card, for
  example in the Flatpak with KDE set to software drawing. The processor now
  draws it in that case; the fisheye views show the plain picture. With a
  graphics card nothing changes ([#70]).
- Ctrl+W now closes the open dialog too: event playback, the Smart Security
  Summary, the settings dialogs and the others. It does nothing while a
  dialog is busy, for example with a firmware upgrade ([#74]).
- A dual-lens camera added without HTTPS (on port 9000), such as a TrackMix,
  now shows its second lens too ([#93]).
- The email and FTP switches under Detection say where the account and the
  server are set up ([#93]).
- The sound button in Playback was blank on systems with a newer emoji font,
  such as Fedora, and so could be the event icons and padlocks. The app now
  notices and draws its own symbols there ([#100]).
- A device added on port 9000 that stopped answering for a while, for example
  while restarting, could stay offline until the app was restarted, or keep
  showing as online. It is now marked offline and comes back by itself
  ([#99]).
- Quitting during a device scan could crash the app. Thanks to @vrtlvoid
  (#98).

[#70]: https://github.com/TodesengelX/reolink-native-linux/issues/70
[#74]: https://github.com/TodesengelX/reolink-native-linux/issues/74
[#93]: https://github.com/TodesengelX/reolink-native-linux/issues/93
[#99]: https://github.com/TodesengelX/reolink-native-linux/issues/99
[#100]: https://github.com/TodesengelX/reolink-native-linux/issues/100

## [0.4.2] — 2026-12-27

### Added

- **Both lenses of a TrackMix added on its own**, without an NVR or Home Hub:
  Live View shows them picture in picture, side by side or in separate panes,
  and Playback plays, searches and exports both. Tried on a TrackMix P760;
  others may differ. Thanks to @jr01 (#95, #96).

### Changed

- PTZ on a dual-lens camera makes clear that each lens has its own controls:
  a switch at the top of the PTZ panel picks the lens, and with the pictures
  side by side the one being moved is marked.

### Fixed

- With HD on in the 1- and 2-camera layouts, a camera could stay black after
  the app started, until you went to another page and back. Thanks to @jr01
  (#94).
- Stream settings: the resolution, frame rate and bitrate lists were empty on
  some NVRs, and a resolution that was saved was reported as failed. Changing
  it now always asks first, as the camera restarts. Thanks to @mwdiers (#97).
- Ctrl+W closes the log and PTZ windows, and Ctrl+W and Esc close a pop-out
  camera window, also with several open (#74).
- Playback: options such as deleting a recording could be missing when the page
  opened before the camera had connected.
- Deleting a dual-lens camera's recording says that both lenses' recordings
  are deleted.

## [0.4.1] — 2026-12-26

### Changed

- Digital zoom works around the mouse pointer: scroll and the spot under it
  stays put. Pinch on a touchpad zooms too, and smooth-scrolling mice no
  longer jump several steps at once. In Live View, pop-out windows and
  Playback. Thanks to @jr01 (#92).
- With a dual-lens camera's pictures side by side, each one zooms on its own
  and no longer covers the other.

### Fixed

- HD live view of the camera you're listening to broke up and kept
  reconnecting on some recorders. Its sound now comes with the clean HD
  stream, so turning sound on no longer switches to the damaged one.
- Events and playback from the last hour: some recorders hold back the
  newest SD recording, so a fresh event said "The recording didn't load".
  It plays in HD now, and its thumbnail shows.

## [0.4.0] — 2026-12-24

The biggest release so far. Settings, playback, PTZ and the Events page now
cover nearly everything a camera, NVR or Home Hub can do, over the device's
own protocol. What you see depends on your device: a
setting it doesn't have isn't listed.

**Please report what doesn't work.** Most of this is tested on an RLN8-410
NVR with Duo 3, PTZ and dual-lens cameras. We don't own the rest, so these
are **not yet tested on real devices**:

- Home Hub, battery cameras, chimes, IoT lights and expansion kits
- doorbells, including the voice changer for two-way talk
- the fisheye views
- scene schedules and AI Summary

Two-way talk is new and hasn't been tried through a real camera in this
version either.

If you can use any of these, please try it and tell us how it went.

### Added

**Live view**

- **Two-way talk**, with fun voices on doorbells, a microphone mute and echo
  cancelling, so you don't hear yourself back.
- **Dual-lens cameras** show both lenses: picture in picture, side by side
  or in separate panes. Click the wide picture to aim the PTZ lens there.
- An **8-camera layout**, and a grid that picks its shape from the window's
  size. With one or two cameras on screen the picture is HD; a switch in
  Settings turns that off.
- A camera that can't play says why in its pane, with a Retry button.
- **Privacy Mode**: a camera in it says so in its pane, with a button to
  turn it off. The siren button now works on cameras without an HTTP API.
- **Hide the device list** with a button at the left of the top bar or
  Ctrl+B; the choice is remembered ([#73]). Drag its edge to resize it.

**Playback**

- Search, calendar and playback run over the native protocol, so they work
  with the device's web ports off.
- **Both lenses** of a dual-lens camera play side by side, and an export
  can save both.
- **Thumbnails** along the timeline, and a list view with a cover for every
  recording.
- A timeline that goes on past midnight into other days.
- Previous / next event and 5-second skip buttons, speeds from 0.25x, and
  an Event Type filter with every type the device knows, plus Remove All.
- Encrypted recordings (you enter the key), fisheye display modes, motion
  tracks, Auto Framing, the camera's own SD card behind a Home Hub, and
  deleting a recording.

**PTZ**

- On cameras without an HTTP API, presets can now be saved, renamed and
  deleted, and patrols run and edited, with their schedule ([#65]).
- Tap to focus, zoom multiples, a focus area per preset, tracking range,
  privacy masks that follow the camera, calibration, and panorama stitching
  on cameras that have it.
- The panel can be dragged anywhere in the pane or popped out.

**Events**

- Events come from the **NVR's own log**, so you also see what happened
  while the app was closed. The page opens at once and new detections show
  up in it within seconds. A plain list of the app's own detections is
  still used for devices without a log.
- On a wide window the list and the clip player sit side by side.
- Detections are pushed by the device instead of asked for every few
  seconds, so notifications arrive sooner.
- **Smart Security Summary** and **Weekly Insights** on devices that make
  them.

**Settings, per camera**

- Detection: zones and object size per lens, alarm delay, **Smart AI rules**
  (line crossing, zone intrusion, loitering, forgotten and removed objects),
  sound and crying detection, YOLO-World, Tamper Alert, person blur, Sports
  Mode, customer flow analysis, PIR and AI tracking.
- Picture and video: day and night, exposure and the rest of the picture
  page, on-screen text, privacy masks (with free shapes and one set per lens
  where the camera has them), streams, lens settings.
- Recording: schedules per type, pre-record, extended recording, photo
  record, Smart Battery Mode.
- **PTZ page**: Auto Tracking or SyncTrack on and off, what to follow, its
  range, schedule and stop times, patrol and focus settings.
- Light, siren, doorbell sounds, quick replies, your own alarm sounds, and
  chimes.
- Battery page with working modes, a 30-day chart and PIR; Timed Sleep;
  Scene Mode; Surveillance Rules; camera Wi-Fi and Wi-Fi repeater; Reolink
  IoT lights and Smart Linking.
- Time Lapse: create, watch and export.

**Settings, NVR and Home Hub**

- Email, FTP, buzzer, webhooks, IO alarms and SNMP.
- Network, DDNS, ports, HTTPS certificate, Wi-Fi access point.
- Users, storage, USB export, file encryption, date and time.
- Firmware upgrade, auto reboot, restore, device information, diagnostics,
  camera passwords, data migration and Alert Training.
- **Cameras** on recorders that can manage them: see every channel's state,
  add and remove cameras, and turn Auto Add on or off.

**The app itself**

- **Keyboard**: Ctrl+W closes the window it's pressed in, Ctrl+Q quits
  ([#74]), Ctrl+1 to Ctrl+4 switch pages, and F1 lists every shortcut.
- The window's size is remembered, Settings uses up to three columns on a
  wide screen, and a switch in Settings starts the app at login.
- German, Spanish and Russian cover all of it. The new texts were
  translated by machine: corrections are welcome.

### Changed

- **One login per device.** Settings, searches, thumbnails and one-off
  actions share a connection instead of logging in each time, so pages open
  faster and the NVR has less to do.
- A refused password is never tried again by itself, so a wrong one can't
  lock you out of the device.
- Much less work for the graphics card and processor: the timeline is drawn
  in one piece, and video isn't drawn while the window is hidden.
- The AppImage comes with Qt 6.11, like the Flatpak.
- Symbols such as the fullscreen button no longer show as empty boxes on
  systems with few fonts.
- Building from source now needs **Qt 6.8** and **lz4**. webrtc-audio-processing (echo
  cancelling) and qrencode (the UID page's QR code) are optional.

### Fixed

- Playback: picking another day in the calendar while a recording plays
  now plays the same time on the new day, instead of leaving the Pause
  button up over no video. The 4-camera grid does the same ([#68]).
- Live View: a camera zoomed and panned while shown alone no longer
  comes back black in the grid ([#69]).
- Detection: motion sensitivity ran the wrong way round: a higher value in
  the app made the camera less sensitive. Check yours if you changed it
  with an earlier version ([#67]).
- Detection zones are read and saved with the camera's own grid size, so
  they should sit where you drew them and stay saved. Not yet
  confirmed on the RLC-81PA it was reported on ([#71]).
- Playback: at 2x and faster the first picture could take over 15 seconds,
  so picking another day looked like nothing played. It now takes 1 to 3.
- Playback: at 2x and faster the second lens of a dual-lens camera stood
  still.
- Playback: "Open in playback" on an event whose type was unticked in the
  Event Type filter opened on a black picture.
- With KWallet or GNOME Keyring still locked at login, the app waits for it
  instead of logging in with no password.
- Playback: a dual-lens camera on an NVR could show no recordings, or only part
  of the day's events, because the searches for its two lenses ran at the same
  time.
- On computers without graphics acceleration, part of the timeline could be
  drawn over the top of the window.
- Updating from inside the app could close the old version without the new
  one opening. The new version now waits for the old one to finish.
- Opening a page right after the start no longer logs in before the saved
  password is read. The device counted each of those as a wrong password.
- Settings that can't be read say so and offer Retry, instead of missing
  without a word.

### Known limits

- A dual-lens camera added on its own, not through an NVR or Home Hub, is
  listed as two cameras in playback, and its second lens's recordings on
  the SD card can't be played.
- At 2x and faster, HD from a high-resolution camera shows about one picture
  a second, because that is what the device sends.
- At 8x and 16x the second lens of a dual-lens camera runs a little behind
  the first.
- Battery cameras work only through a Home Hub or NVR.

[#65]: https://github.com/TodesengelX/reolink-native-linux/issues/65
[#67]: https://github.com/TodesengelX/reolink-native-linux/issues/67
[#68]: https://github.com/TodesengelX/reolink-native-linux/issues/68
[#69]: https://github.com/TodesengelX/reolink-native-linux/issues/69
[#71]: https://github.com/TodesengelX/reolink-native-linux/issues/71
[#73]: https://github.com/TodesengelX/reolink-native-linux/issues/73
[#74]: https://github.com/TodesengelX/reolink-native-linux/issues/74

## [0.3.6] — 2026-12-05

### Added

- **PTZ over the native protocol.** Pan, tilt, zoom, focus, presets and
  the home position now go over the device's native protocol (port 9000)
  first, and over its HTTP or HTTPS API only when that fails. Cameras
  added without an HTTP API, such as the E1, now show the PTZ panel and
  can be moved. On those cameras, presets can be used but not saved or
  deleted, and patrols aren't available ([#65]). This is new and not yet
  tested on every model: please report a camera that doesn't move.

### Fixed

- The log names native streams by address and channel, instead of `""`.
- A hardware decoder type that fails to start is logged once and not
  tried again for the rest of the run, instead of two warnings per stream.
- FFmpeg messages while a stream is being stopped are debug lines now,
  not warnings.

[#65]: https://github.com/TodesengelX/reolink-native-linux/issues/65

## [0.3.5] — 2026-12-03

### Added

- **"Keep running when closed" is now in Settings → This computer →
  General** as well as the tray menu. The first time the window closes to
  the tray, a notification says the app is still running and how to quit
  it. On desktops where the tray is easy to miss, such as GNOME, a closed
  window that keeps running looked like an app that wouldn't exit ([#59]).

### Fixed

- **Closing the window still didn't quit** with "Keep running when
  closed" off, while another window was open, such as the log window or a
  popped-out camera. Closing the main window now quits ([#62]).
- **Hardware decoding on NVIDIA fell back to software** without saying
  so: with many CPU threads, NVDEC refused to set up. The hardware decoder
  now runs with one thread, and a stream it still refuses says so in the
  log ([#62]).
- On Qt 6.7, the log showed "A QmlLoggingCatgory was provided without a
  valid name" warnings, and some detailed-logging lines were lost.

[#59]: https://github.com/TodesengelX/reolink-native-linux/issues/59
[#62]: https://github.com/TodesengelX/reolink-native-linux/issues/62

## [0.3.4] — 2026-12-02

### Added

- **Settings → This PC → General** ([#63]): choose the interface language
  (System default, English, Deutsch, Español, Русский) with a
  "Restart now" button; hardware video decoding moves here from its own
  tab, and offers the same restart. A **Troubleshooting** card opens the
  log in its own window (copy, save, clear) and the folder with the log
  files: this run's and the previous one's, kept in
  `~/.local/state/reolink-client/`. Passwords and tokens are removed from
  every line, so the log is safe to attach to a bug report.
- **Detailed logging** switch for bug reports: device commands, streams,
  and what you clicked. Off by default.
- The log now records device state changes, failures the app shows,
  detections, notifications and FFmpeg's own messages.
- **Spanish translation**, and the German and Russian translations are
  complete again.

### Fixed

- **A TrackFlex camera on port 9000 stayed offline** as "NVR reports no
  connected cameras": a camera with two lenses was taken for an NVR.
  It's added as a camera again, as in 0.2.1 ([#64]).
- **Live view tiles could stay black for minutes** with hardware
  decoding off, when their stream started while another page was open.
  They now show a picture straight away.
- **Closing the window left the app running in the tray** when "Keep
  running when closed" was off ([#62]).

[#62]: https://github.com/TodesengelX/reolink-native-linux/issues/62
[#63]: https://github.com/TodesengelX/reolink-native-linux/issues/63
[#64]: https://github.com/TodesengelX/reolink-native-linux/issues/64

## [0.3.3] — 2026-12-02

### Fixed

- **Settings switches didn't move when clicked** (Smart detection over
  HTTPS, on-screen text, NTP). The change reached the camera, but the
  switch only caught up after leaving the page, so the next click did
  nothing. Switches now show what the camera kept ([#58]).
- **The Playback calendar kept the previous month's recording dots** after
  ‹ or ›, until a day was clicked. Changing month now loads that month's
  days, and the selected day is highlighted only in its own month ([#60]).
- **The app could stay running after its window closed** on a desktop
  without a system tray. Quitting now always exits within a few seconds
  ([#59]).
- Editing the time server turned NTP back on when it was off.
- **Russian translation updated**. By ddprog ([#61]).

[#58]: https://github.com/TodesengelX/reolink-native-linux/issues/58
[#59]: https://github.com/TodesengelX/reolink-native-linux/issues/59
[#60]: https://github.com/TodesengelX/reolink-native-linux/issues/60
[#61]: https://github.com/TodesengelX/reolink-native-linux/pull/61

## [0.3.2] — 2026-11-29

### Added

- **A 2-camera layout** in Live View: two cameras side by side ([#51]).
- **Change resolution, frame rate and bit rate** in Settings → Video &
  audio, from the choices the camera offers. Picking a resolution moves
  frame rate and bit rate to its defaults ([#55]).
- **Russian translation updated** for the new screens. By ddprog ([#53]).

### Fixed

- **A Duo 3 added on its own showed HD sideways and was named by its IP**
  when reached only over the native port ([#57]).
- **"Add all" failed with "not reachable"** on cameras that only answer the
  native port, while adding them one by one worked ([#56]).
- **Smart detection switches failed** on a device reached only over the
  native port. They are hidden there now, with how to get them back
  ([#58]).
- **The floodlight still failed with "param error"** on a Solar Floodlight
  Cam behind an NVR: the native fallback now also covers the light's state
  read ([#39]).
- **Settings could stay on "Loading…"** when opened from the tab bar
  after a fresh start; Live View had **two fullscreen buttons** ([#54]).
- **Exporting a range that began where nothing was recorded** saved the
  next recording under the requested time, and a gap inside the range
  could run a clip past its end. Exports now cover only what was recorded.
- The playback speed menu matches the rest of the app.

[#39]: https://github.com/TodesengelX/reolink-native-linux/issues/39
[#51]: https://github.com/TodesengelX/reolink-native-linux/issues/51
[#53]: https://github.com/TodesengelX/reolink-native-linux/pull/53
[#54]: https://github.com/TodesengelX/reolink-native-linux/issues/54
[#55]: https://github.com/TodesengelX/reolink-native-linux/issues/55
[#56]: https://github.com/TodesengelX/reolink-native-linux/issues/56
[#57]: https://github.com/TodesengelX/reolink-native-linux/issues/57
[#58]: https://github.com/TodesengelX/reolink-native-linux/issues/58

## [0.3.1] — 2026-11-28

### Changed

- **Settings, rebuilt.** The page is split by what a change affects:
  **Camera** (with a camera picker), **NVR** and **This computer**, each
  with its own colour, and every section says whether it changes one
  camera, the NVR and all its cameras, or only Reolink Client. Settings
  are grouped into cards with plain-language hints, saving shows
  Saving…/Saved or the reason it failed, and formatting a drive or
  restarting the NVR asks first. The tab is now called Settings.
- **The Devices sidebar** has the same look: the NVR as a card, cameras as
  rows with Material icons, and a wider column so names fit.
- **Going to Events or Settings and back is instant.** Live View stays
  connected behind those tabs, muted and decoding only keyframes. Coming
  back from Playback, which still needs the NVR's connections, shows each
  camera's last picture while it reconnects.

### Added

- **Switch the NVR's services on and off** (Settings → NVR → Network):
  HTTPS, RTSP, HTTP, ONVIF and RTMP, over the native connection, so it also
  works on an NVR whose web ports are turned off. The service Reolink
  Client connects through can't be switched off by accident.
- **Rotation in Settings → Picture → Orientation** (Reolink Client's own,
  also on the sidebar's right-click menu), and **corridor mode** for
  cameras that can turn their own picture.

### Fixed

- **The Live View arrangement is remembered again.** Every start saved the
  grid while the NVR's camera list was still loading, wiping the layout.
- **In single view, the sound follows the camera on screen.** Switching
  camera left the sound on the previous one, which was no longer shown.

## [0.3.0] — 2026-11-28

Clip export rebuilt, playback speed, Russian, and support for NVRs with their
web ports turned off. Thanks to wswes1972, greenfanDev and ddprog for their
pull requests, and to everyone who reported issues.

### Added

- **Clip export, rebuilt.** Exports now come over the native Baichuan
  connection, the same path HD playback uses, and are stream-copied into an
  MP4 without re-encoding, at about 30–45× real time. One clip can cross
  recording files and cover any range up to a day. New 5 and 10 minute
  presets, and **Select range…**: drag across the timeline to mark the clip,
  adjust either edge, choose HD or SD, and pick the folder it saves to. A
  progress window shows how far it has got; close it and the export carries
  on, or wait for Open file / Open folder. Cancelling keeps what was saved.
  Exports keep the camera's orientation. By wswes1972 ([#43]).
- **Playback speed**: 1×, 2×, 4×, 8×, 10× or 16×, next to the Sound button.
  By wswes1972 ([#42]).
- **Russian translation.** By ddprog ([#47]).
- **Hardware video decoding switch** in Device Settings → System, for when
  the graphics card is busy with games or other apps ([#44]).
- **The camera you were listening to is remembered** and its sound comes back
  on at the next start ([#45]).
- A one-time notice when an NVR is reached with HTTPS or RTSP turned off: PTZ
  controls and audio won't work, with short steps to turn the ports on and
  re-add the NVR.

### Changed

- **New toolbar icons.** The live-view toolbar used emoji and text symbols
  whose size and color depended on the system's fonts; it now uses Material
  Symbols, tinted to match the theme.
- **Battery cameras sleep until you click them.** A battery doorbell bridged
  by an NVR drained in about two hours while its grid tile streamed. A battery
  camera's pane now shows a Click to view button, streams for three minutes,
  then sleeps again ([#39]).
- The playback calendar's weekday letters and first day of the week follow
  the system language ([#46]).

### Fixed

- **NVRs with their web ports turned off now show their cameras.** Newer NVR
  firmware (an RLN8-410 on v3.6.5, for example) ships with HTTP, HTTPS and
  RTSP turned off, leaving only the native port 9000. Such an NVR was added as
  a single camera with nothing under it. The app now reads the NVR's camera
  list, names and model over the native connection.
- **Passwords that couldn't be saved are no longer forgotten silently.** When
  the system keyring refuses a password, the app says so and how to fix it;
  when it can't read one at start-up, it no longer tries to sign in with an
  empty password. A device whose password was rejected is no longer retried
  by live view and polling, which used to count toward the lockout ([#49]).
- **Recordings and exports were saved sideways** for cameras that send their
  HD stream turned (the Duo 3), and ignored the per-camera Rotate view
  setting. They now play the way the camera is shown.
- **HD recordings played back several times too fast**: the native stream
  carries no timing, and the file got placeholder timestamps. Frames are now
  stamped with their real arrival time.
- **Floodlight cameras that refuse the light switch** ("param error", seen on
  a Solar Floodlight Cam behind an NVR) are switched over Baichuan instead
  ([#39]).
- **Older cameras that only speak BCEncrypt** (an RLC-410S) refused every
  Baichuan stream request, because the app always encrypted with AES. It now
  uses the cipher the device chooses. By greenfanDev ([#40]).
- **SD playback on NVRs whose web stream drops** (an RLN16-410) now falls back
  to Baichuan in single-camera view. By wswes1972 ([#41]).

[#39]: https://github.com/TodesengelX/reolink-native-linux/issues/39
[#40]: https://github.com/TodesengelX/reolink-native-linux/pull/40
[#41]: https://github.com/TodesengelX/reolink-native-linux/pull/41
[#42]: https://github.com/TodesengelX/reolink-native-linux/pull/42
[#43]: https://github.com/TodesengelX/reolink-native-linux/pull/43
[#44]: https://github.com/TodesengelX/reolink-native-linux/issues/44
[#45]: https://github.com/TodesengelX/reolink-native-linux/issues/45
[#46]: https://github.com/TodesengelX/reolink-native-linux/issues/46
[#47]: https://github.com/TodesengelX/reolink-native-linux/pull/47
[#49]: https://github.com/TodesengelX/reolink-native-linux/issues/49

## [0.2.1] — 2026-11-19

### Fixed

- **Jumping around in HD playback is near-instant.** Clicking elsewhere on the
  timeline kept playing the old spot for several seconds while the red bar
  ran on ahead, because video the NVR had already sent was played out first.
  The new spot now starts in about a third of a second, and the red bar waits
  for it. After a jump, HD playback also no longer freezes and reconnects when
  the NVR moves on to its next recording file.
- **The network scan takes a couple of seconds again** instead of about 40.
  Since 0.2.0 it sent a slow HTTPS probe to every address on the subnet
  rather than first checking for the port every Reolink device listens on,
  and it also scanned container and VM networks such as Docker's.
- Playback no longer draws "Click a recording on the timeline to play" over a
  paused or stopped picture, and switching camera or day no longer leaves the
  previous picture on screen. The 4-camera panes show their picture from the
  first frame instead of after a few seconds of black.
- The time readout on the playback timeline no longer covers the detection
  markers you're pointing at: it now sits in the hour-label row under the
  recordings. While you drag the playhead it follows along and shows where
  you are, instead of staying where the drag started.
  ([#38])

[#38]: https://github.com/TodesengelX/reolink-native-linux/issues/38

## [0.2.0] — 2026-11-18

A large release: twenty-four community pull requests, a full PTZ panel, and
audio. Thanks to everyone who sent code: gsoros, thelabcorner, iibaranov-IG,
atripathy86, aalap, greenfanDev, MathiasDeWeerdt and 815rx1.

### Added

- **PTZ panel.** Open it from a PTZ camera's toolbar (⇅). Everything in it is
  read back from the camera and shown only when the camera supports it.
  - **Pad or joystick.** A round eight-way pad (hold to move) or a joystick
    where a small push moves slowly and a full push moves at the chosen
    maximum. Switch between them in the pad's corner; the choice and the
    speed are remembered.
  - **3D positioning**: click the video to centre that
    spot, drag a box to zoom into it, double-click to zoom in, scroll to zoom.
    Works through an NVR.
  - **Zoom and focus** sliders with the lens's real position, hold-to-move
    buttons, and an **Auto focus** button.
  - **Presets** as picture cards: save the current view with a snapshot, go
    to one, delete one.
  - **Patrol** start/stop; **Home position**: return to it, set it to the
    current view, and choose whether (and after how long) the camera returns
    there when idle; **AI auto-tracking**: on/off, which targets to follow,
    and how soon to return home once the target stops.
  - Keyboard on a maximized PTZ camera: arrows pan and tilt, `+`/`−` zoom,
    `[`/`]` focus, `Esc` leaves 3D mode.
- **Audio.** Live audio with a speaker toggle on each pane ([#20]), and
  recorded audio in playback, over Baichuan too ([#24]). By greenfanDev.
- **Baichuan-only cameras** (no HTTP or RTSP, such as some Lumus and E1
  models) can be discovered, added and watched live over TCP 9000 ([#6]).
  By gsoros, who also made recorded playback on such firmware work.
- **Spotlight and floodlight control**, shown only on cameras that really have
  a light, with brightness in Device Settings → Light ([#10]). By thelabcorner.
- **12-pane live layout** ([#13]), and the chosen layout is remembered
  ([#12]). By atripathy86.
- **Event inbox tidying**: repeated events from one camera merge into one,
  plain motion events can be hidden, and events older than 7 days are
  deleted ([#26]). A setting turns off event pop-ups ([#21]). Events show
  their real time instead of "just now" ([#29]), and opening one plays it in
  your chosen quality or shows its snapshot when nothing was recorded ([#28]).
  By greenfanDev.
- Opening an event zooms the playback timeline to a 5-minute window with the
  event's marker centred; the time ticks follow the zoom level.
- Timeline clicks snap to a nearby recording instead of landing in a gap
  ([#25]). By greenfanDev.
- The sidebar shows each device's IP address ([#19]). By greenfanDev.
- **Add all discovered devices** at once with one set of credentials ([#36]).
  By 815rx1.
- SD/HD is remembered per camera ([#35]). By 815rx1.
- **German translation**; the app follows the system language ([#34]).
  By 815rx1.

### Changed

- **Full screen can be left without a keyboard** ([#37]): touching the screen or
  moving the pointer shows an **Exit full screen** button in the corner for a
  few seconds. Made for wall-mounted touchscreens, where Esc and F11 don't exist.
- The Add Device scan now says when no device answered, and explains that
  battery cameras (the Argus series) can't be added on their own yet; paired
  with a Reolink Home Hub, they can be added through the hub ([#9]).
- **Flatpak: streams decode on every system.** It now bundles its own LGPL
  FFmpeg 7.1.5 (with VA-API) on the KDE 6.11 runtime instead of relying on
  Cisco's separately downloaded openh264, whose absence left every stream
  blank ([#5]). The error now names the decoder that failed (from [#32], by
  815rx1).
- Video stops streaming while the window is hidden in the tray, and resumes
  when it's shown ([#23]). By greenfanDev.
- A live pane's SD stream switches to Baichuan only when the camera's RTSP is
  actually turned off ([#35]), not after any temporary RTSP error.

### Fixed

- **Detection markers were missing from the playback timeline** on most days
  ([#31]). They only came from the app's own inbox, which keeps the last 100
  events and only sees what happens while the app runs. The timeline now reads
  each day's detections from the device itself and
  shows each one as a coloured bar for its length: person, vehicle, animal or
  motion (and other types when there are any). Chips under the timeline show
  the day's count of each kind and switch it on or off; the choice is
  remembered.
- In the 4-camera playback view, the per-camera lanes under the timeline were
  cut off. They show again, each with its own camera's detection markers.
- A standalone camera listed above an NVR could have the NVR's header drawn
  over its row ([#7], fixed by [#16] from greenfanDev), and a standalone
  camera could stay classified as an NVR ([#8], by iibaranov-IG).
- Live streams stayed stopped after a reconnect, and a stalled decoder wasn't
  recovered ([#14]). By atripathy86 and aalap.
- The Baichuan connection spun at 100% CPU after a device dropped off
  ([#15]). By greenfanDev.
- Older firmware with 1024-bit TLS keys couldn't be added ([#17]). By
  greenfanDev.
- The Add Device scan list left out some discovered devices ([#18]).
  By greenfanDev.
- Streams now send RTSP TEARDOWN when they stop, and the app quits cleanly
  ([#22]). By greenfanDev.
- The sidebar keeps its intended width when the window is maximized or the
  layout is tight. Camera rows now grow with the system font instead of
  overlapping ([#30], by MathiasDeWeerdt).
- Playback on a standalone camera falls back to the native Baichuan sub
  stream when the camera's HTTPS `/flv` endpoint is unavailable, instead of
  retrying FLV forever on "Connecting…" ([#30], by MathiasDeWeerdt).
- A device that refuses a Baichuan stream request no longer leaves the player
  on "Connecting" forever; the player reports the error and falls back.
- Event cleanup only ever deletes thumbnails inside the app's own thumbnails
  folder, even when the database came from another install.

[#5]: https://github.com/TodesengelX/reolink-native-linux/issues/5
[#6]: https://github.com/TodesengelX/reolink-native-linux/pull/6
[#7]: https://github.com/TodesengelX/reolink-native-linux/issues/7
[#8]: https://github.com/TodesengelX/reolink-native-linux/pull/8
[#9]: https://github.com/TodesengelX/reolink-native-linux/issues/9
[#10]: https://github.com/TodesengelX/reolink-native-linux/pull/10
[#12]: https://github.com/TodesengelX/reolink-native-linux/pull/12
[#13]: https://github.com/TodesengelX/reolink-native-linux/pull/13
[#14]: https://github.com/TodesengelX/reolink-native-linux/pull/14
[#15]: https://github.com/TodesengelX/reolink-native-linux/pull/15
[#16]: https://github.com/TodesengelX/reolink-native-linux/pull/16
[#17]: https://github.com/TodesengelX/reolink-native-linux/pull/17
[#18]: https://github.com/TodesengelX/reolink-native-linux/pull/18
[#19]: https://github.com/TodesengelX/reolink-native-linux/pull/19
[#20]: https://github.com/TodesengelX/reolink-native-linux/pull/20
[#21]: https://github.com/TodesengelX/reolink-native-linux/pull/21
[#22]: https://github.com/TodesengelX/reolink-native-linux/pull/22
[#23]: https://github.com/TodesengelX/reolink-native-linux/pull/23
[#24]: https://github.com/TodesengelX/reolink-native-linux/pull/24
[#25]: https://github.com/TodesengelX/reolink-native-linux/pull/25
[#26]: https://github.com/TodesengelX/reolink-native-linux/pull/26
[#28]: https://github.com/TodesengelX/reolink-native-linux/pull/28
[#29]: https://github.com/TodesengelX/reolink-native-linux/pull/29
[#30]: https://github.com/TodesengelX/reolink-native-linux/pull/30
[#31]: https://github.com/TodesengelX/reolink-native-linux/issues/31
[#32]: https://github.com/TodesengelX/reolink-native-linux/pull/32
[#34]: https://github.com/TodesengelX/reolink-native-linux/pull/34
[#35]: https://github.com/TodesengelX/reolink-native-linux/pull/35
[#36]: https://github.com/TodesengelX/reolink-native-linux/pull/36
[#37]: https://github.com/TodesengelX/reolink-native-linux/issues/37

## [0.1.8] — 2026-08-12

### Fixed

- **Playback failed with a black screen that retried forever** on systems with
  FFmpeg 8 or newer. Reolink devices serve HTTPS with a self-signed
  certificate, which the app has always accepted; FFmpeg 8.0 changed its
  default to reject it. Live view was unaffected because it uses RTSP. This
  only ever hit builds from source (Arch and other current distros) — the
  AppImage and Flatpak bundle an older FFmpeg — but it would have reached
  those too as their base images move forward.
- **Playback stopped dead at every event marker.** The NVR streams one
  recording file per connection and stores motion events as separate files, so
  continuous footage ended exactly where an event began. Playback now
  continues across recording boundaries automatically.
- **Removing a device and adding it back left its header stuck** on the first
  camera's name and "connecting…" forever, and a re-add could briefly show
  "undefined" in place of the camera count.

### Changed

- Clicking an event now starts playback **5 seconds before** the moment, so the
  approach is visible rather than only the aftermath.

### Internal

- Continuous integration: every push and pull request now builds and runs the
  test suite, including a second build against the newest Qt and FFmpeg so
  upstream changes surface before they reach anyone building from source.
- New regression test covering the TLS behaviour above.

## [0.1.7] — 2026-08-05

### Added

- Per-camera view rotation: right-click a camera in the sidebar →
  **Rotate view 90°** turns its picture in 90° steps, persisted per camera
  and applied in live view and both playback modes — for devices whose
  firmware misreports orientation. ([#3])

### Fixed

- HD live view failed ("Could not find codec parameters") on cameras whose
  newer firmware doesn't report the main-stream codec the way the app
  expected — it assumed H.264 and choked on H.265 streams. The codec report
  is now normalized across firmware spellings, and when it's genuinely
  unknown the stream is probed instead of assumed. ([#4])
- Cameras attached through a Home Hub could show rotated 90° because the hub
  declares their resolution transposed while the stream arrives upright; the
  auto-rotation heuristic now also requires the decoded frame to actually be
  portrait before correcting. ([#3])

[#3]: https://github.com/TodesengelX/reolink-native-linux/issues/3
[#4]: https://github.com/TodesengelX/reolink-native-linux/issues/4

## [0.1.6] — 2026-08-05

### Added

- **Synced multi-camera playback**: a 4-pane playback grid driven by one
  calendar and one timeline. The
  timeline shows the union of every camera's recordings with a thin coverage
  lane per camera, and one playhead drives all panes to the same wall-clock
  moment; a camera with no footage there says so instead of looking broken.
- Playback grid interactions: drag cameras in from the sidebar or between
  panes (swaps, never drops), double-click to maximize a pane and again to
  restore, digital zoom with drag-to-pan in every pane, and an SD/HD toggle
  on the maximized pane that plays the full-resolution main stream with
  in-place seeking.
- Live view: drag cameras from the sidebar into any grid cell and drag panes
  between cells to rearrange; the arrangement persists across restarts.
- Sidebar recovery actions: right-click a device for **Reconnect** and
  **Update credentials…** — fix a wrong password in place instead of
  removing and re-adding the device.

### Fixed

- A device that was unreachable when the app started stayed "connecting…"
  forever; unreachable devices now retry automatically with backoff and
  recover on their own. Sign-in failures are shown with the device's
  attempts-left lockout warning and are deliberately never auto-retried.
- Adding a device now checks it first: a wrong address or rejected password
  is an inline message in the dialog instead of a phantom row.
- Rearranging grids no longer reconnects running streams — panes carry their
  streams with them, in live view and playback both. Restoring a maximized
  view reconnects nothing.
- Switching live-view layouts briefly holds hidden panes' streams so flipping
  between presets (or maximize and back) is instant.
- Concurrent commands to a device are now queued instead of racing, which
  was the main source of the NVR web server's intermittent 502 errors.

## [0.1.5] — 2026-08-02

### Fixed

- **Launching the app again raises the running window instead of starting a
  second copy.** Because closing the window leaves the app monitoring in the
  tray, relaunching from the launcher is the normal way back in — but every
  launch used to build a whole second client, with its own tray icon, NVR login
  and decoder set. They accumulated over a day of use.
- **Hardware video decoding now works in the AppImage.** The bundled `libva`
  could not load the host's VAAPI driver, so every stream silently fell back to
  software decode. The host's own `libva` is now used, with the bundled copy
  kept as a fallback so the app still starts on systems that have none.

## [0.1.4] — 2026-08-01

### Added

- System tray with background monitoring — close to tray, start on login, and
  an unread-event badge, so detection alerts keep working with the window shut.
- Offline and online alerts for cameras and for the NVR itself.
- Real thumbnails for each event in the inbox, and filtering events by camera.
- Detection events marked as red ticks on the playback timeline.
- Clip export — save the recording around the playhead to a file.
- Weekly recording-schedule editor: a 7×24 grid per recording type.

### Fixed

- Tray **Quit** always exits the app, instead of only removing the tray icon.

## [0.1.3] — 2026-07-30

### Added

- Clicking a detection notification opens the app, switches to Playback and
  plays that event back.
- The app version is shown in the nav bar.

### Fixed

- Clicking a notification now raises the window on Wayland. The compositor
  ignores a bare activation request as focus stealing, so the notification
  daemon's activation token is forwarded instead.

## [0.1.2] — 2026-07-30

### Fixed

- The AppImage runs natively on Wayland instead of falling back to XWayland;
  it now bundles the Qt Wayland platform and EGL client-buffer plugins.

## [0.1.1] — 2026-07-30

### Added

- Detection-zone editor — paint the parts of the image a camera should ignore.
- 6-camera live grid.
- Desktop notifications for detections, gated on each camera's Push setting.
- Built-in update checker, with one-click self-update for the AppImage.
- Event retention cap so the inbox stops growing without bound.

### Changed

- Device tree nests cameras under their NVR, with drawn NVR/camera icons and
  clearer online status.
- Right-click menus and the Add Device dialog restyled to match the rest of
  the app.

## [0.1.0] — 2026-07-11

Initial development release: live view, playback, events and device settings,
published as an AppImage and a Flatpak bundle.

[0.2.1]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.8...v0.2.0
[0.1.8]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.7...v0.1.8
[0.1.7]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.6...v0.1.7
[0.1.6]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.5...v0.1.6
[0.1.5]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.4...v0.1.5
[0.1.4]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.3...v0.1.4
[0.1.3]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.2...v0.1.3
[0.1.2]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.1...v0.1.2
[0.1.1]: https://github.com/TodesengelX/reolink-native-linux/compare/v0.1.0...v0.1.1
[0.1.0]: https://github.com/TodesengelX/reolink-native-linux/releases/tag/v0.1.0

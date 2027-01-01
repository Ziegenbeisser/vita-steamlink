# Vita Steam Link

<img src="sce_sys/icon0.png" alt="" width="96" align="right">

A Steam Remote Play client for the PS Vita, built with VitaSDK. It finds computers running Steam on
your network, pairs with them, and streams games to the Vita with video, audio and controller input.

> **Status: beta.** Pairing, video, audio and controls run on real hardware. The log file (see
> [Troubleshooting](#troubleshooting)) helps when something does not.

| | |
| --- | --- |
| ![List of computers](docs/screenshots/computers.png) | ![Pairing with a PIN](docs/screenshots/pairing.png) |
| ![Picture settings](docs/screenshots/settings.png) | ![Rear touch zone editor](docs/screenshots/rear-touch-zones.png) |

## How it works

| Part | Implementation |
| --- | --- |
| Protocol (discovery, pairing, streaming) | [ihslib](https://github.com/mariotaku/ihslib), an open-source implementation of Steam's In-Home Streaming protocol |
| Video | H.264, decoded by the Vita's hardware decoder (`SceAvcdec`) straight into GPU textures |
| Audio | Opus, decoded with libopus and played through `SceAudioOut` |
| Input | The Vita's controls are presented to the host as a virtual gamepad |
| UI | vita2d, with text drawn from the Vita's own vector fonts (`ScePvf`) |

ihslib only ships SDL/POSIX backends, so `src/platform` adds Vita ones: threads on pthread, UDP on
SceNet, and a HID provider for the built-in controls.

## Install

1. A Vita or PS TV with HENkaku/Ensō and VitaShell.
2. Download `VitaSteamLink.vpk` from this repository's Releases, copy it to the Vita and install it with VitaShell.
3. On the PC: Steam running and logged in, with **Settings → Remote Play → Enable Remote Play** on.
   The Vita and the PC must be on the same network (the Vita only has 2.4 GHz Wi-Fi; a wired PC helps).

## Use

Start the app. Computers running Steam appear in the list within a couple of seconds. The top right
shows the Wi-Fi state and the Vita's address.

**Host list**

| Button | Action |
| --- | --- |
| D-pad up/down | Select a computer |
| Cross | Connect |
| Triangle | Settings |
| Start | Exit |

The first time you connect to a computer, the Vita shows a 4-digit PIN. Steam on the PC pops up a
prompt asking for it. After that the computer remembers the Vita.

Circle cancels while the app connects or waits for the PIN. While the stream is starting, hold
L + R + Start for a second instead. When something goes wrong, the message says what to do about it:
Cross tries the same computer again, Circle goes back to the list.

**Settings** (Triangle on the host list; L and R switch between the three sections)

- Picture: resolution (960x544 / 1280x720), bitrate (3 to 15 Mbit/s), frame rate (60 / 30 fps),
  statistics overlay.
- Sound: on/off, and the audio buffer (40 to 300 ms). A larger buffer rides out Wi-Fi jitter
  without stuttering, at the cost of that much extra audio delay.
- Controls, button bindings: each Vita button, and a short press of the PS button, can be a gamepad button or
  trigger, a mouse button, a keyboard key, a key combination (Shift+Tab, Alt+Tab, Alt+Enter, Alt+F4),
  or nothing.
- Controls, front and rear touch zones: an editor shows the console's front or back. Drag on the picture to
  draw a rectangle, then pick its action. Tap a zone to select it, drag it to move it. Up to 8 zones
  per panel. The rear page shows red dots where your fingers currently rest on the rear pad, so
  zones can be placed under them.
- Front touches outside every zone either move the host's mouse pointer (and hold the left button)
  or do nothing.
- "Reset controls" puts all bindings and zones back to their defaults, after asking.

**Default controls in a stream**

| Control | Sent to the host as |
| --- | --- |
| Cross / Circle / Square / Triangle | A / B / X / Y |
| D-pad, sticks, Start, Select | Same (Select is Back) |
| L / R | LB / RB |
| Rear touch, top left / top right | LT / RT |
| Rear touch, bottom left / bottom right | L3 / R3 |
| Front touch | Mouse pointer, holding the left button |
| PS button, short press | Shift+Tab (Steam overlay); rebindable, or "Nothing" to leave the button to the system |
| PS button, held | Handed back to the system (LiveArea) |
| L + R + Select | Steam (guide) button, not rebindable |
| Hold L + R + Start for 1 second | Quit the stream, not rebindable |

960x544 at 5 Mbit/s is the default and the sensible choice: it is the Vita's native resolution, and
its Wi-Fi does not carry much more reliably. 1280x720 is scaled down by the decoder.

## Build

Needs VitaSDK (`$VITASDK` set, or installed in `~/vitasdk`) and CMake, on Linux or WSL.

```sh
vdpm mbedtls
vdpm libvita2d
git clone https://github.com/mariotaku/ihslib third_party/ihslib   # if not already present
git -C third_party/ihslib checkout 1881b9a05f2033a9e9c41252515e96b8af8185cf
git -C third_party/ihslib apply ../../patches/ihslib-vita.patch
./build.sh
```

`build.sh` writes `VitaSteamLink.vpk` next to itself. libopus, freetype, libpng, libjpeg and zlib come
with the default VitaSDK package set. The protobuf-c runtime is vendored in `third_party/protobuf-c`.

`patches/ihslib-vita.patch` holds the changes to ihslib:

- The app can tell the host its maximum resolution, frame rate and bitrate, which upstream
  hard-codes to 1080p60 at 30 Mbit/s.
- Stream setup enables the remote gamepad channel when the host offers it. Upstream always
  disables it, and the host then ignores every gamepad report.
- Pairing uses Steam's current "PIN-masked key exchange". Current Steam clients answer
  `k_ERemoteDeviceAuthorizationFailed` to the older ticket-only pairing that upstream still sends.
  This part is two commits by Simone Caronni (`ca7503a`, `a0d3d70` in
  [scaronni/ihslib](https://github.com/scaronni/ihslib)), applied to the pinned upstream revision.

- Memory and packet handling fixes. A resend timer could use memory that an arriving acknowledgement
  had just freed, several gamepad reports in one message could overflow their buffer, and a button
  released within the same frame could stay pressed on the host. `tools/run_tests.sh` covers them.

`tools/pair_test.py` is a small PC-side test client for the pairing protocol
(`pip install pycryptodome`). It was used to confirm the key exchange against a real Steam host, and
is the quick way to check whether a future Steam update changed pairing again.

`python tools/simulate.py OUTPUT_DIR` plays the app's own code on the PC, against a scripted Steam
host and scripted buttons. It saves a picture of every screen and reports text that overlaps or
leaves the screen, and wrong reactions. It needs Pillow, gcc and VitaSDK's headers (on Windows, the
last two in WSL).

## Layout

```
src/main.c                 App state machine, UI, ihslib callbacks
src/video.c                Hardware H.264 decoding and presentation
src/audio.c                Opus decoding and audio output
src/input.c                Applies the bindings: Vita controls -> gamepad, mouse, keyboard
src/actions.c              The list of things a button or touch zone can be bound to
src/settings.c             Settings screens, button bindings, touch zone editor
src/screens.c              All other screens
src/ui.c                   Shapes, icons, hints and animation shared by the screens
src/text.c                 Text from the Vita's vector fonts
src/config.c               Device identity and settings (ux0:data/vitasteamlink/config.bin)
src/log.c                  Log file
src/platform/              ihslib backends for the Vita (threads, network, HID)
patches/                   Changes applied to ihslib
ui/                        Pictures for the app's screens, made by tools/make_ui.py
tools/make_art.py          Regenerates the icon and LiveArea images
tools/make_ui.py           Regenerates ui/ and src/ui_sprites.h
tools/simulate.py          Runs the app's screens on the PC (see Build)
tools/pair_test.py         PC-side test client for the pairing protocol
tools/run_tests.sh         Host-side tests of the patched library (packet window, resends, HID reports)
tools/vita_wifi.py         Reads the log and crash dumps from the Vita over Wi-Fi
tools/parse_core.py        Reads a crash dump
```

## Troubleshooting

Every run writes `ux0:data/vitasteamlink/log.txt` (replaced on each start). It records the stream
parameters the host chose and any decoder or network error codes.

With [vitacompanion](https://github.com/devnoname120/vitacompanion) running on the Vita,
`python tools/vita_wifi.py logs` fetches the log and all crash dumps without a cable. The script says
how to tell it the Vita's address.

- **No computers listed**: check the Wi-Fi indicator at the top right, that Remote Play is enabled
  in Steam, and that the router does not isolate wireless clients. Discovery uses UDP broadcast on
  port 27036.
- **"A security code is set"**: Steam has a Remote Play security code set; that flow is
  not implemented yet. Remove the code in Steam's Remote Play settings.
- **"The PIN did not match"**: the PIN typed into Steam did not match. Steam itself cannot check the
  PIN and always reports success; the Vita detects the mismatch. Connect again for a new PIN.
- **Pairing fails every time**: delete `ux0:data/vitasteamlink/config.bin` to generate a new device
  identity, then pair again.
- **Only one paired computer**: the key negotiated during pairing is stored for one host. Pairing
  with a second computer replaces it, and the first one will ask for a PIN again.
- **Black screen or constant decode errors**: turn on the statistics overlay and check the log. The
  decoder is created with 5 reference frames (falling back to 4, then 2); an encoder using more than
  that will fail to decode.

## Known limitations

- H.264 only (the Vita has no HEVC decoder), stereo audio only.
- No rumble, gyro, or microphone.
- The host's mouse cursor is always drawn as an arrow, not as the real cursor image.
- A request to a computer cannot be taken back: after a cancel, the next one may wait a few seconds.
- No on-screen keyboard (single keys can be bound to buttons and touch zones).
- Streaming over the internet (Steam's relay network) is not supported, LAN only.
- The stream is not SPS-patched for zero-delay output the way some Vita streaming clients do, so the
  decoder may hold a few frames before showing them.

## Licenses

- ihslib: LGPL-3.0. It is statically linked, so anyone you give the VPK to must also be able to get
  this source (or the object files) to relink against a modified ihslib.
- protobuf-c: BSD-2-Clause (`third_party/protobuf-c/LICENSE`).
- vita2d: MIT. Opus: BSD-3-Clause. Mbed TLS: Apache-2.0.

Steam and Steam Remote Play are trademarks of Valve Corporation. This project is not affiliated
with or endorsed by Valve.

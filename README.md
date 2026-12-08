# DS5Dongle

Turn a Raspberry Pi Pico 2 W into a wireless adapter for the DualSense (and DualSense Edge) controller. The PC sees a
wired DualSense: games get HD haptics, adaptive triggers, the controller speaker, the headset jack and the microphone,
over Bluetooth.

This is a fork of [awalol/DS5Dongle](https://github.com/awalol/DS5Dongle). It focuses on low latency and reliability,
with the goal of making the controller feel as close as possible to one connected to a PS5. Changes from upstream are
listed in [CHANGELOG.md](CHANGELOG.md).

## Features

- 🎮 Full DualSense and DualSense Edge support, seen by the PC as a wired controller
- 🔊 HD haptics and adaptive triggers
- 🎧 Controller speaker and 3.5 mm headset output
- 🎤 Controller and headset microphone as a USB audio input
- ⚡ Low latency: controller input reaches the PC in under 1 ms on average
- 🔘 Pair, reboot, flash or forget controllers with the Pico's BOOTSEL button
- 🔧 Runs at 200 MHz for a faster Bluetooth bus: a mild overclock that adds little heat and needs no heatsink

## How close is it to a PS5?

The goal of this fork is that the controller feels the same as on a PS5. Every change was measured in games
(Cyberpunk 2077 and GTA V) with a [measurement build](#measurement-build) before and after.

| | On this dongle | Compared with a PS5 |
|---|---|---|
| **Input** | The controller sends 690 reports a second over Bluetooth; each reaches the PC in 0.9 ms on average | No slower that we can find. Sony does not publish PS5 figures |
| **Haptics** | Passed through as the game sends them, at full strength; game peaks reach full scale. Converting to the controller's 8-bit wireless format loses about 3% of the strength | Same wireless haptics format |
| **Rumble** | The game's motor values and rumble mode, unchanged and at full strength | Same |
| **Adaptive triggers** | The game's trigger effects, unchanged | Same |
| **Speaker** | Each audio frame is sent as soon as it is ready, and the controller buffers less, about 35 ms sooner than upstream's defaults | Not measured on a PS5 |
| **Pairing** | Pair once; after that PS connects the controller. The dongle never searches unless you click BOOTSEL | Same idea |

What a dongle cannot match:

- **Windows audio delay.** Windows takes about 30 ms to pass a game's haptics and speaker audio to any USB sound
  device (20 ms in exclusive mode). That happens before the dongle, so no firmware can remove it.
- **Radio interference.** About once every two seconds a controller report arrives 5–16 ms late, independent of
  audio or rumble traffic. This is the radio link, not the dongle's processing.

## What this fork improves

**Lower latency**

- Controller input goes to the PC the moment it arrives instead of waiting for the next pass of the main loop, and the
  new real-time polling mode sends only new reports. Average delay to the PC dropped from 4.5 ms (250 Hz) or 1.3 ms
  (1000 Hz) to 0.9 ms. See [Latency settings](#latency-settings).
- Haptics and speaker audio reach the controller about 10.7 ms sooner (single packet mode), and the controller speaker
  plays about 25 ms sooner (smaller controller buffer), with no dropped frames or crackle in testing.

**Reliability**

- **No more stalls from logging.** Normal builds used to write log messages to the UART pins, and each one could stall
  Bluetooth and audio for milliseconds. Normal builds now contain no logging at all.
- **Using only the touchpad no longer disconnects the controller.** The inactivity timeout now counts touchpad use and
  every button as activity.
- **No false alarms after a disconnect.** The dongle used to tell the PC that a disconnected controller had an empty
  battery, a headset and a dock, which blinked the low-battery LED and could put the PC to sleep (dock sleep) as soon as
  a docked controller reconnected.
- **Settings stay put.** An outdated config tool or web page can no longer reset every setting, and a corrupted stored
  config is detected and reset instead of being used.
- **Safer input handling.** Short or malformed replies from the controller or the PC can no longer be read past their
  end.
- **The radio stays quiet.** The dongle no longer searches for controllers for 38 seconds after every power-up, and no
  longer keeps the radio chip's bus busy with LED updates while waiting.
- The pairing key is no longer written to the log, and a DualSense Edge using the generic "Wireless Controller" name
  is recognized.

**Plug and play**

- The defaults are the low-latency settings, so a freshly flashed dongle needs no configuration.
- A **measurement build** shows delays, dropped packets, haptics strength, rumble output and the Bluetooth link while
  you play, for checking a setup or reporting a problem.

The full list is in [CHANGELOG.md](CHANGELOG.md).

## Getting started

### 1. Get the firmware

- **Download** the newest `ds5-bridge-<version>.uf2` from [Releases](../../releases). Builds for other boards are in
  `other-boards.zip`, and `config_tool.py` is attached as well.
- Or **build it yourself**, see [Building](#building).

### 2. Flash it

1. Hold the **BOOTSEL** button on the Pico 2 W while plugging it into your computer.
2. It appears as a USB drive. Drag the `.uf2` file onto it.
3. The Pico restarts with the new firmware. Your paired controllers and settings are kept.

To update later without unplugging, triple-click BOOTSEL (see [BOOTSEL button](#bootsel-button)).

### 3. Pair the controller

1. Click **BOOTSEL** once. The Pico's LED blinks while it searches, for about 38 seconds.
2. Put the DualSense into pairing mode: hold **PS + Create** until the light bar flashes.
3. Once connected, the LED stays on and the controller appears on your PC.

From then on, press **PS** to connect. The controller reconnects by itself, even after the dongle was unplugged or the
PC restarted. The dongle only appears on the PC while a controller is connected.

### 4. Set up Windows

Haptics reach the controller as audio: the dongle is a 4-channel sound device, where channels 1-2 are the speaker
and channels 3-4 are the left and right haptic motors. Windows sound processing can weaken, delay or mix those
channels, so set the device up once, with the controller connected:

1. Press **Win + R**, run `mmsys.cpl`, and on the **Playback** tab open **Properties** of the DualSense device.
2. **Levels:** volume **100**. Windows scales all four channels with it, so a lower volume also weakens the haptics.
   Under **Balance**, all four channels should be at 100. To make the speaker quieter, use the game's volume instead.
3. **Enhancements:** tick **Disable all enhancements**. Speaker Fill in particular would copy game sound into the
   haptics channels.
4. **Advanced:** the format is fixed at 16 bit, 48000 Hz, which is right. Leave both **Exclusive Mode** boxes ticked:
   games that use exclusive mode get audio, and with it the haptics, about 10 ms sooner.
5. **Spatial sound:** **Off**. Windows Sonic or Dolby Atmos would process and remix the channels.
6. Click **OK**. Keep your usual speakers or headset as the Windows default device; games with DualSense support find
   the controller's audio device by themselves.

Also recommended:

- **Steam Input off for games with DualSense support** (Steam: the game's Properties → Controller → Disable Steam
  Input), and don't run DSX or DS4Windows alongside them. These tools pass the controller on as a virtual one, which
  adds delay and can break the haptics and adaptive triggers.
- **Plug the dongle into a USB port on the back of the PC**, not a hub. If the controller is far away or behind the
  PC, a short USB extension cable that puts the dongle in view of the controller helps more than anything else.
- **Turn off USB selective suspend** (Control Panel → Power Options → Change plan settings → Change advanced power
  settings → USB settings), so Windows never powers the port down to save energy, which can cause audio dropouts.
- **In games, turn on NVIDIA Reflex (On + Boost) or AMD Anti-Lag**, where available. This cuts far more delay from
  pressing a button to seeing it on screen than anything on the dongle can.

## BOOTSEL button

While the firmware runs, the BOOTSEL button controls the dongle:

| Press | Action |
|---|---|
| Click | **Search for a controller** for about 38 seconds (LED blinks). A connected controller is disconnected first and stays paired. During the search, pair a new DualSense (PS + Create) or press PS on another paired one to switch to it. |
| Double click | **Reboot** the dongle. Drops the connection; does not search. |
| Triple click | **Reboot into BOOTSEL** to flash new firmware, without unplugging. |
| Hold (~1.5 s) | **Forget all controllers.** Pairings are deleted and blocked from reconnecting by themselves, even after a power cycle. The LED flashes six times. To use one again, click to search and put it in pairing mode. |

Clicks register after a short pause, to allow for a second or third click.

## Settings

The defaults are chosen to work without changes. To change settings, use the config tool from this repository (needs
Python and `pip install hidapi`; the controller must be connected):

```sh
python tools/config_tool.py get                          # show all settings
python tools/config_tool.py fields                       # list settings and their ranges
python tools/config_tool.py set packet_mode=0            # change and save
python tools/config_tool.py set packet_mode=0 --no-save  # change until the dongle restarts
```

The upstream [web config](https://ds5.awalol.eu.org) works too, as long as it uses the same config version as the
firmware. The config tool from this repository always does.

### Latency settings

**Polling rate** (`polling_rate_mode`). The PC asks the dongle for input every 4, 2 or 1 ms (250, 500, 1000 Hz), or in
real-time mode every 1 ms but only receives new controller reports, never repeats. Measured in a game, the delay from
a controller report reaching the dongle to the PC reading it averaged:

| Mode | Average delay |
|---|---|
| 0: 250 Hz | 4.5 ms |
| 2: 1000 Hz | 1.3 ms |
| 3: real-time (default) | 0.9 ms |

The fixed rates repeat the last report whenever nothing new has arrived, as a wired controller does; a new report can
then wait behind a repeat. Use them only if a game misbehaves in real-time mode. Reconnect the dongle after changing
this setting.

**Packet mode** (`packet_mode`). Haptics and speaker audio travel in 10.7 ms frames. Single packet mode (default) sends
each frame as soon as it is ready; double packet mode sends two frames per Bluetooth packet, which delays haptics and
speaker audio by about 10.7 ms but sends half as many packets. Switch to double packet mode if haptics stutter or the
speaker crackles at a distance or with Wi-Fi interference.

**Audio buffer** (`audio_buffer_length`, 16–128). How much audio the controller buffers before playing it. The speaker
plays about 25 ms sooner at 32 (default) than at 48 or 64, which perform the same. 16 is about 10 ms faster still but
crackles in games. 24 played clean in a Cyberpunk 2077 session and should be roughly 5-10 ms faster than 32
(estimated, not measured), but it leaves less margin for Bluetooth hiccups, so try it only with the dongle close to
the controller. Raise it if the speaker crackles or haptics stutter.

New defaults apply to new installs and after a settings reset; an existing configuration keeps its values.

### Volume lock

The **Ignore volume changes** setting (`lock_volume`) has three modes:

- `0`: Off.
- `1`: Game/software. Ignores volume and mute changes in HID output reports; system USB Audio controls still work.
- `2`: System volume. Ignores volume and mute changes through USB Audio, including the Windows device volume;
  game/software controls still work.

Both ignore modes cover the speaker, headphones and microphone. Set the volume and mute state you want before
ignoring system volume changes. The Windows slider may still move, because Windows can cache its own value. Ignoring
system volume changes cannot stop a game or the Windows per-application mixer from lowering audio before it reaches
the dongle.

## Optional features

### Custom button chords

Up to 9 slots map a trigger to a keyboard shortcut, a media key or a firmware action.

Triggers:

- `Button`: single tap
- `Button*2`: double tap, two presses within 250 ms
- `Button1+Button2`: fires when both buttons become held, and can fire again after either is released
- `Button1+Button2*2`: the chord formed twice

Analog stick directions work as buttons in any trigger: `LeftStickUp`, `LeftStickDown`, `LeftStickLeft`,
`LeftStickRight`, and the same for `RightStick…` (short forms `LSUp`, `RSLeft`, …). A direction counts as pressed past
about 63% deflection and released below about 44%, so a stick resting near the edge does not retrigger.

If a button has both single- and double-tap actions, the single-tap action waits until the 250 ms window closes.
Otherwise a single tap fires immediately.

```sh
python tools/config_tool.py shortcut                                  # show the slots
python tools/config_tool.py shortcut 1=PS+Create:Win+PrintScreen
python tools/config_tool.py shortcut 2=PS+UP:VolumeUp
python tools/config_tool.py shortcut 3=PS+DOWN:VolumeDown
python tools/config_tool.py shortcut 4=PS:Win+G
python tools/config_tool.py shortcut 5=PS+LeftStickUp:VolumeUp
python tools/config_tool.py shortcut 6=PS*2:Win+Tab
python tools/config_tool.py shortcut 1=off
```

Several slots can be set in one command. Changes are saved by default; use `--no-save` for a change that lasts until
the dongle restarts.

Actions:

- **Keyboard**: modifiers plus one key, such as `Win+Shift+S`, `Win+PrintScreen`, `Win+G` or `F13`. Raw HID usage IDs
  such as `0x16` are also accepted.
- **Media**: `VolumeUp`, `VolumeDown`, `Mute`, `PlayPause`, `Next`, `Prev`, `Stop`, `BrightnessUp` or `BrightnessDown`.
  These take no modifiers.
- **Firmware**: `bt_disconnect` disconnects the controller.

Set `enable_keyboard=1` and reconnect USB to enable keyboard and media actions. Firmware actions work without it.

Limitations:

- Trigger buttons still reach the game, so a chord using **PS** may also open the Steam overlay or Game Bar. Prefer
  buttons without a global binding.
- Stick movement still reaches the game while a stick chord is used.
- Opposite directions of the same stick (for example `LeftStickUp+LeftStickDown`) cannot form a chord.
- Two D-pad directions cannot form a chord, because the controller reports only one at a time; the tool rejects them.
- Volume actions adjust the DualSense audio device only, not the current default audio device (a Windows limitation).

### Touchpad as mouse

The touchpad can drive the cursor, for using the desktop without a mouse.

| Gesture | Result |
|---|---|
| One finger moves | Moves the cursor (fast swipes are accelerated) |
| Two fingers move | Scrolls vertically and horizontally (natural direction) |
| Touchpad click | Left click; with two fingers down, right click. Hold the click and move to drag |
| Quick tap | Left click; a two-finger tap is a right click (can be turned off) |
| **PS + touchpad click** | Turns the mouse off or back on (it starts on) |

Enable it and reconnect USB:

```sh
python tools/config_tool.py set touchpad_mouse=1   # 1: mouse + gamepad, 2: mouse only
```

| Setting | Values |
|---|---|
| `touchpad_mouse` | `0` off (default), `1` mouse + gamepad, `2` mouse only |
| `touchpad_mouse_speed` | `1`-`20` cursor speed, `10` default |
| `touchpad_mouse_scroll_speed` | `1`-`20` two-finger scroll speed, `10` default |
| `touchpad_mouse_scroll_invert` | `0` natural scrolling (default), `1` traditional |
| `touchpad_mouse_tap_disable` | `0` tap to click (default), `1` click only |
| `touchpad_mouse_accel` | `0`-`10` pointer acceleration: fast swipes move further. `0` off, `3` default |

- `touchpad_mouse=1` also sends the touchpad to games, so Steam Input or a game may react to it too.
- `touchpad_mouse=2` hides the touchpad from games while the mouse is on. Turn the mouse off with PS + touchpad click
  to give it back.
- The PS + touchpad click chord never reaches the game as a touchpad click, but the PS press does, so it may open the
  Steam overlay or Game Bar.

The mouse adds a collection to the Consumer Control HID interface; enabling it exposes that interface and the
keyboard one, like `enable_keyboard`. With `touchpad_mouse=0` the USB descriptors are unchanged.

### Wake PC on PS button

With `enable_wake=1` (or the **Wake PC from sleep on PS button** toggle in the web config), a controller button press
while the PC sleeps sends an **F15** key press that wakes it. F15 has no default binding in Windows or apps, so a stray
press never types anything. The dongle then presents two extra HID interfaces (a keyboard and a consumer control) and
advertises USB remote wakeup; with the setting off (default) they are not there.

Only **S3 sleep** is supported, not Modern Standby (S0ix). Run `powercfg /a` and check that "Standby (S3)" is listed.

After enabling it and reconnecting USB:

1. Open Device Manager → the new **HID Keyboard Device** (and its parent **USB Composite Device**) → Properties → Power
   Management → tick **Allow this device to wake the computer**.
2. Check with `powercfg /devicequery wake_armed`.
3. Sleep the PC and press any controller button; it should wake within about a second.
4. `powercfg /lastwake` should name the HID Keyboard Device.

> Wake also needs `SelectiveSuspendEnabled = 1` (a `REG_DWORD`) on the controller's audio interface (`MI_00`). Windows
> only writes it at first install, so after enabling wake it may need to be set by hand, under each instance's
> `Device Parameters` key:
>
> ```
> HKLM\SYSTEM\CurrentControlSet\Enum\USB\VID_054C&PID_0CE6&MI_00\<instance>\Device Parameters
>     SelectiveSuspendEnabled    (REG_DWORD) = 1
> ```
>
> `PID_0CE6` is the DualSense (`PID_0DF2` for the Edge), and there can be more than one instance. This elevated
> PowerShell command sets it on all of them:
>
> ```powershell
> Get-ChildItem 'HKLM:\SYSTEM\CurrentControlSet\Enum\USB\VID_054C&PID_0CE6&MI_00' | ForEach-Object {
>   New-ItemProperty "$($_.PSPath)\Device Parameters" SelectiveSuspendEnabled -Value 1 -PropertyType DWord -Force }
> ```
>
> Then reconnect USB or reboot. Upstream issues [#60](https://github.com/awalol/DS5Dongle/issues/60) and
> [#61](https://github.com/awalol/DS5Dongle/issues/61) have more background.

## Notes

### Microphone

The controller microphone appears as a USB audio input, "Headset Microphone" on Windows. After selecting it, raise its
input level in Windows: it often defaults to 0 or very low, which makes the mic seem dead.

### Low-battery LED

When the controller's battery is at or below 10% and not charging, the Pico's LED blinks once a second instead of
staying on. It returns to solid as soon as the controller charges or the level rises. The warning also shows when
`disable_pico_led` is set. Build with `-DENABLE_BATT_LED=OFF` to turn it off.

### Other boards

- **Pico W** (RP2040): haptics only, no speaker. Build with `-DPICO_W_BUILD=ON`, or use the build in
  `other-boards.zip`.
- **[Waveshare RP2350B-Plus-W](https://www.waveshare.com/wiki/RP2350B-Plus-W)**: an RP2350B board with the same wireless
  chip as the Pico 2 W, 16 MB flash and USB-C. Build with `-DWAVESHARE_RP2350B_PLUS_W_BUILD=ON`, or use the build in
  `other-boards.zip`.

## Troubleshooting

- **Haptics stutter or the speaker crackles:** set `packet_mode=0`, or raise `audio_buffer_length` (for example to 48).
  Moving the dongle closer, for example with a USB extension cable, also helps.
- **The dongle does not appear on the PC:** it only appears while a controller is connected. Press PS, or pair it
  first.
- **The controller does not reconnect:** it may have been forgotten (BOOTSEL hold) or paired to another device. Click
  BOOTSEL and pair it again.
- **The microphone seems silent:** raise its input level in Windows sound settings.
- **Haptics feel weak, or game sound comes through as vibration:** check the Windows sound settings in
  [Set up Windows](#4-set-up-windows): volume 100, enhancements and spatial sound off.

## Building

### Windows 11 (one command, no WSL)

Download [`tools/build-windows.ps1`](tools/build-windows.ps1) to any folder and run it in PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File .\build-windows.ps1
```

From a checkout, run `tools\build-windows.ps1` from the repository root instead; it uses your checkout.

The script installs every prerequisite (CMake, Ninja, Python, Git and the Arm GNU toolchain, through `winget` or
portable downloads), clones the project if needed plus the pinned Pico SDK and TinyUSB into `%USERPROFILE%\.ds5-build`,
builds the firmware and puts `ds5-bridge.uf2` next to the script and on your Desktop. It is safe to re-run.

Options: `-Repo <url>` and `-Ref <branch|tag>` build another fork or version; `-Variant debug` builds the debug variant.

### macOS

```sh
tools/build-macos.sh
```

The script prepares a Pico SDK checkout inside the repository, offers to install missing Homebrew tools, initializes
submodules, pins TinyUSB and builds the firmware. Use `--clean` to rebuild from scratch, or `--sdk-dir <path>` to use an
existing SDK (it asks before checking that SDK out to the required versions).

### Other platforms

1. Install Pico SDK 2.3.1 and pin its TinyUSB submodule to `98741b55`; the SDK's own submodule still points at
   TinyUSB 0.18.0, which is too old:

   ```sh
   git -C <sdk>/lib/tinyusb fetch --depth 1 origin 98741b55959564746998d0453c32d87064629d7c
   git -C <sdk>/lib/tinyusb checkout --detach 98741b55959564746998d0453c32d87064629d7c
   ```

2. Initialize this repository's submodules: `git submodule update --init --recursive`
3. Configure and build:

   ```sh
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DPICO_SDK_PATH=<sdk>
   cmake --build build --target ds5-bridge
   ```

Build options:

| Option | Effect |
|---|---|
| `-DPICO_W_BUILD=ON` | Pico W build |
| `-DWAVESHARE_RP2350B_PLUS_W_BUILD=ON` | Waveshare RP2350B-Plus-W build |
| `-DENABLE_STATS=ON` | Measurement build, see below |
| `-DENABLE_UART_STDIO=ON` | Log output on the default UART pins (other builds contain no logging) |
| `-DENABLE_BATT_LED=OFF` | No low-battery LED warning |
| `-DDS5_SYS_CLOCK_KHZ=180000` | System clock: `200000` (Pico 2 W and Pico W default), `180000` or `150000` (Waveshare default) |
| `-DDS5_WARNINGS_AS_ERRORS=ON` | Fail on any compiler warning in `src/` (CI uses it) |

Local builds (default `VERSION=dev`) also accept a reboot-to-BOOTSEL command from the web config's **Reboot to
Bootloader** button. Release and CI builds leave it out; use the triple click instead.

### Measurement build

The measurement firmware records input and output delays, Bluetooth queue levels, dropped haptics frames, the audio
rate, main loop stalls, how strong the haptics are (and what converting them to 8 bits loses), the rumble and trigger
output the game sends, and the Bluetooth link's role, mode and input gaps. It behaves like the normal firmware
otherwise. Pull request builds upload it as the `ds5-bridge-stats` artifact; it is not part of releases.

Flash it, connect the controller, then run (needs `pip install hidapi`):

```sh
python tools/stats.py                # one line per second; Ctrl+C prints a summary
python tools/stats.py --csv run.csv  # also save every second to a CSV file
```

The column meanings are listed at the top of `tools/stats.py`.

Two audio tests need Windows and `pip install hidapi sounddevice numpy`:

- `python tools/audio_latency.py` plays clicks into the haptics channels and reports how long Windows takes to deliver
  them to the dongle. Needs the measurement firmware.
- `python tools/speaker_loopback.py` compares `audio_buffer_length` values by playing tone bursts through the
  controller speaker and timing them on the controller microphone. Works with any firmware and does not change the
  saved settings.

### Clock speed and RAM code

The audio path (Opus encoding and decoding, the resampler and the Bluetooth and USB packet handling) runs from RAM
instead of flash, which removes flash-fetch stalls from the time-critical code. The full audio path would run at the
stock 150 MHz clock.

The Pico 2 W build runs at 200 MHz (core voltage 1.20 V), because the bus to the Bluetooth chip runs at a
quarter of the system clock: 50 MHz instead of 37.5 MHz, the most the chip supports. Reading Bluetooth packets over
that bus is the largest remaining part of the input delay. Measured in Cyberpunk 2077 (together with the second
Bluetooth check per loop pass), the average input delay went from 0.87 to 0.71 ms, the worst from 3.1 to 2.1 ms, and
main loop passes over 1 ms became 9 times rarer, with no dropped audio or haptics.

200 MHz is above the RP2350's rated 150 MHz, so it is an overclock, but a mild one: many RP2350 boards run well
above 200 MHz. It adds only a little heat, which is harmless for the chip, so no heatsink is needed. If a dongle is
ever unstable (random reboots or Bluetooth dropouts), build with `-DDS5_SYS_CLOCK_KHZ=180000` or
`-DDS5_SYS_CLOCK_KHZ=150000`.

## Credits

- [awalol/DS5Dongle](https://github.com/awalol/DS5Dongle), the upstream project this fork is based on, and its
  contributors. Upstream has a [Discord server](https://discord.gg/hM4ntchGCa) and a list of other community forks
  with different feature sets.
- [rafaelvaloto/Pico_W-Dualsense](https://github.com/rafaelvaloto/Pico_W-Dualsense): project inspiration
- [egormanga/SAxense](https://apps.sdore.me/SAxense): Bluetooth haptics proof of concept
- [Sony DualSense on the Controllers wiki](https://controllers.fandom.com/wiki/Sony_DualSense): report structure
  documentation
- [Paliverse/DualSenseX](https://github.com/Paliverse/DualSenseX): speaker report packet
- [Nielk1's research report and packet samples](https://github.com/egormanga/SAxense/issues/1)

Found a bug in this fork? Please [open an issue](../../issues).

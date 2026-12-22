# Changelog

Notable changes in this fork of [awalol/DS5Dongle](https://github.com/awalol/DS5Dongle).
The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

## [1.0.0] - 2026-12-22

First stable release of this fork. The firmware is the same as 1.0.0-rc.2, which held up in daily use with no
changes needed. The 1.0.0-rc.2 and 1.0.0-rc.1 sections below list everything that changed since awalol/DS5Dongle
v0.8.0.

## [1.0.0-rc.2] - 2026-12-08

Lower worst-case input delay. Measured in Cyberpunk 2077 against rc.1: average input delay 0.87 → 0.71 ms, worst
3.1 → 2.1 ms, main loop passes over 1 ms 9 times rarer, no dropped audio or haptics.

### Added

- Windows setup steps in the README: sound settings for the dongle (volume, enhancements, spatial sound), Steam
  Input, USB port and power settings.

### Changed

- The Pico 2 W build runs at 200 MHz instead of 150 MHz (core voltage 1.20 V), a mild overclock that adds little
  heat and needs no heatsink. That makes the bus to the Bluetooth chip 33% faster (50 MHz instead of 37.5 MHz), and
  reading packets over it is the largest remaining part of the input delay. All processing is also faster. Build
  with `-DDS5_SYS_CLOCK_KHZ=180000` or `150000` if a dongle is unstable. The clock is now set during startup by the SDK, which also removes a 1 s wait at boot from the Pico W
  build.
- The main loop checks for Bluetooth data a second time after the audio work, so controller input that arrives
  during it no longer waits for the next pass.
- Normal builds no longer contain any logging. The firmware used to format log messages with nowhere to send them,
  and Bluetooth code that runs from RAM for speed called into flash to log. The firmware is about 30 KB smaller.
  Logging comes back in builds that have an output: `-DENABLE_UART_STDIO=ON` or `-DENABLE_SERIAL=ON`.

### Fixed

- The release download with the builds for other boards is now `other-boards.zip`. It was named `other board.zip`,
  which GitHub renamed to `other.board.zip`, so the README pointed to a file that did not exist.

## [1.0.0-rc.1] - 2026-12-06

First release of this fork, based on awalol/DS5Dongle v0.8.0.

### Added

- A measurement build (`-DENABLE_STATS=ON`) and `tools/stats.py`, which show input and output delays, Bluetooth queue
  levels, dropped haptics frames, the audio rate and main loop stalls while you play. It also shows how strong the
  haptics are and what converting them to 8 bits loses, the rumble and trigger output the game sends, and the
  Bluetooth link's role, mode and input gaps. Normal builds are unchanged.
- `tools/audio_latency.py`, which measures how long Windows takes to deliver haptics audio to the dongle (needs the
  measurement build), and `tools/speaker_loopback.py`, which compares `audio_buffer_length` values through the
  controller speaker and microphone.

### Fixed

- After a controller disconnects, the dongle reports a neutral controller to the host. It used to replay a captured
  report claiming a plugged-in headset, a docked controller and an empty battery, which made the low-battery LED
  blink for two seconds after every disconnect and could trigger dock sleep as soon as a docked controller
  reconnected.
- The LED no longer turns on when settings are changed with no controller connected.
- While waiting for a controller, the dongle no longer rewrites the LED on every loop pass, which kept the radio
  chip's bus busy.
- The inactivity timeout counts touchpad use and every button as activity, so using only the touchpad (for example
  as a mouse) no longer disconnects the controller.
- A DualSense Edge advertising the generic "Wireless Controller" name is accepted.
- An update from a config tool or web page built for another config version is ignored instead of resetting every
  setting.
- A stored config that fails its CRC check is reset to defaults instead of being used.
- Malformed or short feature report replies from the controller can no longer be read past their end.
- Function commands (update, save, reconnect) are only accepted on report 0xF6, so a write to another report id can
  no longer save the config by accident.
- The host command buffer copy is bounded by the buffer size.

### Security

- The controller's pairing key is no longer printed to the log.

### Changed

- Controller input reaches the PC sooner: reports go to USB as soon as they arrive instead of on the next main loop
  pass, and new installs default to the real-time polling mode instead of 500 Hz. Measured in a game, the average
  delay from the dongle to the PC is 0.9 ms in real-time mode, against 1.3 ms at 1000 Hz and 4.5 ms at 250 Hz.
  Existing settings keep their polling mode.
- New installs default to an `audio_buffer_length` of 32 instead of 48, which plays the controller speaker about
  25 ms sooner without crackle in either packet mode. Existing settings keep their value.
- The dongle only searches for controllers to pair after a BOOTSEL click, no longer for about 38 seconds after every
  power-up or after a failed reconnect. Paired controllers still reconnect with PS at any time. A pairing started with
  BOOTSEL that fails still searches again.
- A BOOTSEL click while a controller is connected now disconnects it and starts a search, instead of only
  disconnecting. Pressing PS on another paired controller during the search still switches to it.
- New installs default to single packet mode, which gets haptics and speaker audio to the controller about 10.7 ms
  sooner. Measured in a game, no haptics frames were dropped. Existing settings keep their value.
- Normal builds no longer send log output to the UART pins: each message could stall the main loop, and with it
  Bluetooth and audio, for milliseconds. Build with `-DENABLE_UART_STDIO=ON` to restore it.
- `tools/build-windows.ps1` builds this fork by default when run on its own.

### Removed

- Unused code: commented-out test programs and experiments, unused functions and declarations, and the
  `<iostream>` include that every source file pulled in.

### Build and CI

- The host tests and firmware builds run on every pull request into `master`, including pull requests from forks.
- Branch builds run with read-only repository access; only the release upload job can write.
- GitHub Actions are pinned to commit SHAs, and Dependabot proposes updates.
- The project's own sources build with `-Wall -Wextra`, and CI fails on any warning in them
  (`-DDS5_WARNINGS_AS_ERRORS=ON`).

[Unreleased]: https://github.com/tona1337/DS5Dongle/compare/v1.0.0...HEAD
[1.0.0]: https://github.com/tona1337/DS5Dongle/compare/v1.0.0-rc.2...v1.0.0
[1.0.0-rc.2]: https://github.com/tona1337/DS5Dongle/compare/v1.0.0-rc.1...v1.0.0-rc.2
[1.0.0-rc.1]: https://github.com/tona1337/DS5Dongle/releases/tag/v1.0.0-rc.1

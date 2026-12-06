#!/usr/bin/env python3
"""
Measure how long Windows takes to deliver audio to the ds5dongle.

Games send haptics as audio on channels 3 and 4 of the dongle's sound device.
This plays short clicks there and asks a measurement build of the firmware
(-DENABLE_STATS=ON) when each one arrived over USB. The result is the delay
from a program handing audio to Windows to the dongle reading it: the
program's own buffer, the Windows audio engine and the USB audio driver. It
does not include the dongle's haptics processing or the controller.

  python tools/audio_latency.py               # 20 clicks, shared mode like games
  python tools/audio_latency.py --exclusive   # WASAPI exclusive mode, for comparison
  python tools/audio_latency.py --list        # list sound devices

The controller vibrates briefly for every click.

Requires: pip install hidapi sounddevice numpy
"""
import argparse
import statistics
import struct
import sys
import threading
import time

from config_tool import FEATURE_REPORT_LEN, open_device

REPORT_AUDIO = 0xFE
AUDIO_REPORT_VERSION = 1
AUDIO_FORMAT = "<BHI"  # StatsAudioReport in src/stats.h
AUDIO_SIZE = struct.calcsize(AUDIO_FORMAT)

RATE = 48000
CHANNELS = 4
CLICK_FRAMES = 96          # 2 ms of full scale on the haptics channels
DEVICE_NAMES = ("dualsense", "wireless controller")


def load_audio():
    try:
        import numpy
        import sounddevice
    except ImportError:
        sys.exit("Missing dependency. Install with:  pip install sounddevice numpy")
    return numpy, sounddevice


def read_click(dev):
    """(click_count, host time the click arrived at the dongle)."""
    t0 = time.perf_counter()
    data = dev.get_feature_report(REPORT_AUDIO, FEATURE_REPORT_LEN)
    t1 = time.perf_counter()
    raw = bytes(data[1:]) if data and data[0] == REPORT_AUDIO else bytes(data or b"")
    if len(raw) < AUDIO_SIZE:
        sys.exit("Reading the click report failed. Is a measurement build (-DENABLE_STATS=ON) flashed?")
    version, count, age_us = struct.unpack_from(AUDIO_FORMAT, raw)
    if version != AUDIO_REPORT_VERSION:
        sys.exit(f"Click report version {version}, this script reads {AUDIO_REPORT_VERSION}. "
                 "Use the script from the same commit as the firmware.")
    # The firmware measured the age while answering; the middle of the
    # request is the best estimate of that moment on the host clock.
    return count, (t0 + t1) / 2 - age_us / 1e6


def find_wasapi_device(sd):
    wasapi = next((i for i, api in enumerate(sd.query_hostapis()) if "WASAPI" in api["name"]), None)
    if wasapi is None:
        sys.exit("No WASAPI audio API found; this test needs Windows.")
    for index, device in enumerate(sd.query_devices()):
        if (device["hostapi"] == wasapi and device["max_output_channels"] >= CHANNELS and
                any(name in device["name"].lower() for name in DEVICE_NAMES)):
            return index
    sys.exit("The dongle's sound device was not found. Is the controller connected? "
             "Run with --list to see the devices.")


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--clicks", type=int, default=20, help="number of clicks (default 20)")
    parser.add_argument("--exclusive", action="store_true", help="use WASAPI exclusive mode")
    parser.add_argument("--list", action="store_true", help="list sound devices and exit")
    args = parser.parse_args()

    np, sd = load_audio()
    if args.list:
        print(sd.query_devices())
        return

    device = find_wasapi_device(sd)
    dev = open_device()
    count, _ = read_click(dev)

    lock = threading.Lock()
    pending = {"armed": False, "written_at": None}
    click = np.zeros((CLICK_FRAMES, CHANNELS), dtype=np.int16)
    click[:, 2:] = 32767

    def callback(outdata, frames, _time, _status):
        outdata.fill(0)
        with lock:
            if pending["armed"] and frames >= CLICK_FRAMES:
                outdata[:CLICK_FRAMES] = click
                # The moment the click is handed to Windows, as a game would.
                pending["written_at"] = time.perf_counter()
                pending["armed"] = False

    stream = sd.OutputStream(device=device, samplerate=RATE, channels=CHANNELS, dtype="int16",
                             latency="low", callback=callback,
                             extra_settings=sd.WasapiSettings(exclusive=args.exclusive))
    mode = "exclusive" if args.exclusive else "shared"
    print(f"Playing {args.clicks} clicks on '{sd.query_devices(device)['name']}' ({mode} mode, "
          f"stream latency {stream.latency * 1000:.1f} ms)")

    delays = []
    with stream:
        time.sleep(0.5)  # let the stream settle
        for n in range(args.clicks):
            with lock:
                pending["armed"] = True
                pending["written_at"] = None
            deadline = time.perf_counter() + 1.0
            arrived = None
            while time.perf_counter() < deadline:
                new_count, arrived_at = read_click(dev)
                if new_count != count:
                    count = new_count
                    arrived = arrived_at
                    break
                time.sleep(0.002)
            with lock:
                written = pending["written_at"]
            if arrived is None or written is None:
                print(f"  click {n + 1}: not detected")
            else:
                delays.append((arrived - written) * 1000)
                print(f"  click {n + 1}: {delays[-1]:5.1f} ms")
            time.sleep(0.3)  # longer than the firmware's 200 ms quiet gap
    dev.close()

    if not delays:
        sys.exit("No clicks were detected.")
    print(f"\nWindows audio delay ({mode} mode) over {len(delays)} clicks: "
          f"median {statistics.median(delays):.1f} ms, min {min(delays):.1f} ms, max {max(delays):.1f} ms")


if __name__ == "__main__":
    main()

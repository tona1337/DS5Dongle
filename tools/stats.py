#!/usr/bin/env python3
"""
Show live timing statistics from a measurement build of the ds5dongle firmware.

Build the firmware with -DENABLE_STATS=ON (CI uploads it as the
ds5-bridge-stats artifact), flash it, connect the controller and run:

  python tools/stats.py                  # one line per second, summary on Ctrl+C
  python tools/stats.py --csv run.csv    # also save every window to a CSV file
  python tools/stats.py --seconds 300    # stop by itself after 5 minutes

The firmware counts events between two reads of feature report 0xFC (layout:
StatsReport in src/stats.h). Each line covers the time since the line before.

Columns:
  in    controller input reports per second over Bluetooth, the average and
        worst delay from arrival to the PC reading them, and the longest gap
        between two reports
  out   rumble/trigger/LED reports per second from the PC, and the average and
        worst delay from queueing to the Bluetooth stack
  aud   haptics/speaker packets per second over Bluetooth, the same delays,
        and the longest gap between two of them
  q     highest Bluetooth send queue level (of 10) and packets dropped
  hap   haptics frames per second and frames dropped before sending
  spk   speaker frames per second and frames dropped
  usb   audio sample rate the PC is sending (should be close to 48000)
  loop  longest main loop pass and how many passes took over 1 ms
  wait  blocking Bluetooth control waits and the longest one
  rssi  Bluetooth signal strength in dBm

Requires: pip install hidapi
"""
import argparse
import csv
import struct
import sys
import time

from config_tool import FEATURE_REPORT_LEN, open_device

REPORT_STATS = 0xFC
REPORT_VERSION = 1

FIELDS = (
    ("version", "B"),
    ("flags", "B"),
    ("window_ms", "H"),
    ("bt_in_reports", "H"),
    ("bt_in_gap_max_us", "H"),
    ("usb_in_reports", "H"),
    ("usb_in_lat_avg_us", "H"),
    ("usb_in_lat_max_us", "H"),
    ("usb_in_failures", "H"),
    ("usb_out_reports", "H"),
    ("ctl_sent", "H"),
    ("ctl_lat_avg_us", "H"),
    ("ctl_lat_max_us", "H"),
    ("aud_sent", "H"),
    ("aud_lat_avg_us", "H"),
    ("aud_lat_max_us", "H"),
    ("aud_gap_max_us", "H"),
    ("send_queue_max", "B"),
    ("send_queue_drops", "H"),
    ("l2cap_errors", "H"),
    ("usb_audio_frames", "I"),
    ("haptic_frames", "H"),
    ("haptic_drops", "H"),
    ("spk_frames", "H"),
    ("spk_drops", "H"),
    ("loops", "I"),
    ("loop_max_us", "H"),
    ("loops_over_1ms", "H"),
    ("blocking_waits", "H"),
    ("blocking_max_us", "H"),
    ("rssi", "b"),
)
FORMAT = "<" + "".join(f for _, f in FIELDS)
SIZE = struct.calcsize(FORMAT)
NAMES = [n for n, _ in FIELDS]

# Sums and maxima kept for the summary.
COUNTS = ("bt_in_reports", "usb_in_reports", "usb_in_failures", "usb_out_reports",
          "ctl_sent", "aud_sent", "send_queue_drops", "l2cap_errors",
          "usb_audio_frames", "haptic_frames", "haptic_drops", "spk_frames",
          "spk_drops", "loops", "loops_over_1ms", "blocking_waits")
MAXES = ("bt_in_gap_max_us", "usb_in_lat_max_us", "ctl_lat_max_us", "aud_lat_max_us",
         "aud_gap_max_us", "send_queue_max", "loop_max_us", "blocking_max_us")
AVERAGES = (("usb_in_lat_avg_us", "usb_in_reports"),
            ("ctl_lat_avg_us", "ctl_sent"),
            ("aud_lat_avg_us", "aud_sent"))


def read_stats(dev):
    try:
        data = dev.get_feature_report(REPORT_STATS, FEATURE_REPORT_LEN)
    except OSError as exc:
        sys.exit(f"Reading report 0x{REPORT_STATS:02X} failed ({exc}). "
                 "Is a measurement build (-DENABLE_STATS=ON) flashed?")
    raw = bytes(data[1:]) if data and data[0] == REPORT_STATS else bytes(data or b"")
    if len(raw) < SIZE:
        sys.exit(f"Short stats report: {len(raw)} bytes, expected {SIZE}. "
                 "Is a measurement build (-DENABLE_STATS=ON) flashed?")
    s = dict(zip(NAMES, struct.unpack_from(FORMAT, raw)))
    if s["version"] != REPORT_VERSION:
        sys.exit(f"Stats report version {s['version']}, this script reads version "
                 f"{REPORT_VERSION}. Use the stats.py from the same commit as the firmware.")
    return s


def ms(us):
    text = f"{us / 1000:.1f}"
    return ">65" if us >= 0xFFFF else text


def line(s):
    w = max(s["window_ms"], 1) / 1000
    rate = lambda key: s[key] / w
    connected = "" if s["flags"] & 0x01 else "  (no controller)"
    return (
        f"in {rate('bt_in_reports'):4.0f}Hz {ms(s['usb_in_lat_avg_us'])}/{ms(s['usb_in_lat_max_us'])}ms"
        f" gap {ms(s['bt_in_gap_max_us'])} | "
        f"out {rate('usb_out_reports'):4.0f}/s {ms(s['ctl_lat_avg_us'])}/{ms(s['ctl_lat_max_us'])}ms | "
        f"aud {rate('aud_sent'):3.0f}/s {ms(s['aud_lat_avg_us'])}/{ms(s['aud_lat_max_us'])}ms"
        f" gap {ms(s['aud_gap_max_us'])} | "
        f"q {s['send_queue_max']} drop {s['send_queue_drops']} | "
        f"hap {rate('haptic_frames'):3.0f} drop {s['haptic_drops']} | "
        f"spk {rate('spk_frames'):3.0f} drop {s['spk_drops']} | "
        f"usb {rate('usb_audio_frames'):5.0f} | "
        f"loop {ms(s['loop_max_us'])}ms >1ms {s['loops_over_1ms']} | "
        f"wait {s['blocking_waits']}/{ms(s['blocking_max_us'])}ms | "
        f"rssi {s['rssi']}{connected}"
    )


def summary(windows):
    if not windows:
        return "No complete windows recorded."
    seconds = sum(s["window_ms"] for s in windows) / 1000
    tot = {k: sum(s[k] for s in windows) for k in COUNTS}
    worst = {k: max(s[k] for s in windows) for k in MAXES}
    avg = {}
    for key, count in AVERAGES:
        n = sum(s[count] for s in windows)
        avg[key] = sum(s[key] * s[count] for s in windows) / n if n else 0
    per_s = lambda key: tot[key] / seconds if seconds else 0
    with_drops = sum(1 for s in windows if s["haptic_drops"] or s["send_queue_drops"])
    rssi = [s["rssi"] for s in windows if s["flags"] & 0x01]
    flags = windows[-1]["flags"]
    mode = "single" if flags & 0x08 else "double"
    speaker = "on" if flags & 0x04 else "off"
    return "\n".join((
        f"Summary over {seconds:.0f} s ({len(windows)} windows), packet mode {mode}, speaker {speaker}",
        f"  Input:   {per_s('bt_in_reports'):.0f} reports/s from the controller, "
        f"delay to PC avg {avg['usb_in_lat_avg_us'] / 1000:.2f} ms, worst {ms(worst['usb_in_lat_max_us'])} ms, "
        f"longest gap {ms(worst['bt_in_gap_max_us'])} ms, USB failures {tot['usb_in_failures']}",
        f"  Output:  {per_s('usb_out_reports'):.0f} reports/s from the PC, "
        f"queue delay avg {avg['ctl_lat_avg_us'] / 1000:.2f} ms, worst {ms(worst['ctl_lat_max_us'])} ms",
        f"  Audio:   {per_s('aud_sent'):.1f} packets/s, queue delay avg {avg['aud_lat_avg_us'] / 1000:.2f} ms, "
        f"worst {ms(worst['aud_lat_max_us'])} ms, longest gap {ms(worst['aud_gap_max_us'])} ms",
        f"  Queue:   highest level {worst['send_queue_max']}/10, dropped {tot['send_queue_drops']}, "
        f"L2CAP errors {tot['l2cap_errors']}",
        f"  Haptics: {per_s('haptic_frames'):.1f} frames/s, dropped {tot['haptic_drops']}",
        f"  Speaker: {per_s('spk_frames'):.1f} frames/s, dropped {tot['spk_drops']}",
        f"  USB audio from PC: {per_s('usb_audio_frames'):.1f} Hz",
        f"  Main loop: {per_s('loops'):.0f} passes/s, worst {ms(worst['loop_max_us'])} ms, "
        f"{tot['loops_over_1ms']} passes over 1 ms",
        f"  Blocking waits: {tot['blocking_waits']}, worst {ms(worst['blocking_max_us'])} ms",
        f"  RSSI: {min(rssi) if rssi else '?'} to {max(rssi) if rssi else '?'} dBm",
        f"  Windows with dropped haptics or packets: {with_drops} of {len(windows)}",
    ))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--interval", type=float, default=1.0, help="seconds between reads (default 1)")
    parser.add_argument("--seconds", type=float, default=0, help="stop after this many seconds")
    parser.add_argument("--csv", help="also write every window to this CSV file")
    args = parser.parse_args()

    dev = open_device()
    read_stats(dev)  # discard the window since boot or the last run
    windows = []
    out = open(args.csv, "w", newline="") if args.csv else None
    writer = csv.DictWriter(out, fieldnames=NAMES) if out else None
    if writer:
        writer.writeheader()
    start = time.monotonic()
    print("Reading statistics, Ctrl+C to stop. Delays are avg/worst.")
    try:
        while not args.seconds or time.monotonic() - start < args.seconds:
            time.sleep(args.interval)
            s = read_stats(dev)
            windows.append(s)
            if writer:
                writer.writerow(s)
                out.flush()
            print(f"{time.monotonic() - start:6.0f}s  {line(s)}")
    except KeyboardInterrupt:
        pass
    finally:
        if out:
            out.close()
        dev.close()
    print()
    print(summary(windows))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""
Show live timing statistics from a measurement build of the ds5dongle firmware.

Build the firmware with -DENABLE_STATS=ON (CI uploads it as the
ds5-bridge-stats artifact), flash it, connect the controller and run:

  python tools/stats.py                  # one line per second, summary on Ctrl+C
  python tools/stats.py --csv run.csv    # also save every window to a CSV file
  python tools/stats.py --seconds 300    # stop by itself after 5 minutes

The firmware counts events between two reads of feature reports 0xFC
(StatsReport in src/stats.h), 0xFD (StatsLoopReport) and 0xFF
(StatsHapticsReport). Each line covers the time since the line before.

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
  lvl   average/highest haptics level sent to the controller, in 8-bit steps
        (127 is full scale); the average leaves out silence
  rmb   highest heavy/light rumble motor value the PC asked for (0-255)
  trg   reports from the PC that set a trigger effect
  spk   speaker frames per second and frames dropped
  usb   audio sample rate the PC is sending (should be close to 48000)
  loop  longest main loop pass, how many passes took over 1 ms, and the
        slowest part of the loop with its longest run
  wait  blocking Bluetooth control waits and the longest one
  link  received signal relative to the controller's ideal range: 0 is good,
        negative is weaker (not dBm); then the dongle's role (central or
        peripheral) and the link mode (active, or sniff with its interval)
  >5ms  (in the "in" column) gaps over 5 ms between controller reports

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
REPORT_LOOP = 0xFD
LOOP_REPORT_VERSION = 2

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

# Main loop sections, in the order of enum StatsSection in src/stats.h.
SECTIONS = ("bt_poll", "usb_task", "audio", "input", "button", "other")
LOOP_HEADER = (("loop_version", "B"), ("section_count", "B"), ("loop_window_ms", "H"))
SECTION_FIELDS = (("max_us", "H"), ("over_500us", "H"), ("total_us", "I"))
LINK_FIELDS = (
    ("link_role", "B"),
    ("link_mode", "B"),
    ("link_interval", "H"),
    ("link_mode_changes", "H"),
    ("link_role_changes", "H"),
    ("bt_in_gaps_over_5ms", "H"),
)
LOOP_FORMAT = ("<" + "".join(f for _, f in LOOP_HEADER) + "".join(f for _, f in SECTION_FIELDS) * len(SECTIONS)
               + "".join(f for _, f in LINK_FIELDS))
LOOP_SIZE = struct.calcsize(LOOP_FORMAT)
LOOP_NAMES = ([n for n, _ in LOOP_HEADER] + [f"{s}_{n}" for s in SECTIONS for n, _ in SECTION_FIELDS]
              + [n for n, _ in LINK_FIELDS])
LINK_ROLES = {0: "central", 1: "peripheral", 0xFF: "none"}
LINK_MODES = {0: "active", 1: "hold", 2: "sniff", 3: "park"}

# Haptics levels, StatsHapticsReport in src/stats.h. Levels are 8-bit steps.
REPORT_HAPTICS = 0xFF
HAPTICS_REPORT_VERSION = 1
HAPTICS_FIELDS = (
    ("hap_version", "B"),
    ("hap_window_ms", "H"),
    ("hap_samples", "I"),
    ("hap_silent", "I"),
    ("hap_lost", "I"),
    ("hap_low", "I"),
    ("hap_mid", "I"),
    ("hap_high", "I"),
    ("hap_clipped", "I"),
    ("hap_in_peak", "H"),
    ("hap_out_peak_x100", "H"),
    ("hap_mean_x100", "H"),
    ("hap_round_loss_x100", "H"),
    ("hap_clip_loss_x100", "H"),
    ("rumble_reports", "H"),
    ("rumble_improved", "H"),
    ("rumble_active", "H"),
    ("rumble_heavy_peak", "B"),
    ("rumble_light_peak", "B"),
    ("trigger_reports", "H"),
    ("rumble_reduction", "B"),
)
HAPTICS_FORMAT = "<" + "".join(f for _, f in HAPTICS_FIELDS)
HAPTICS_SIZE = struct.calcsize(HAPTICS_FORMAT)
HAPTICS_NAMES = [n for n, _ in HAPTICS_FIELDS]
HAPTICS_BUCKETS = ("hap_lost", "hap_low", "hap_mid", "hap_high", "hap_clipped")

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


class DongleGone(Exception):
    """The dongle stopped answering, e.g. unplugged or no controller."""


def read_feature(dev, report_id, size):
    try:
        data = dev.get_feature_report(report_id, FEATURE_REPORT_LEN)
    except OSError as exc:
        raise DongleGone(str(exc)) from exc
    raw = bytes(data[1:]) if data and data[0] == report_id else bytes(data or b"")
    if len(raw) < size:
        raise DongleGone(f"short report 0x{report_id:02X}: {len(raw)} of {size} bytes")
    return raw


def read_window(dev):
    """One window of all three reports as a single dict."""
    s = dict(zip(NAMES, struct.unpack_from(FORMAT, read_feature(dev, REPORT_STATS, SIZE))))
    s.update(zip(LOOP_NAMES, struct.unpack_from(LOOP_FORMAT, read_feature(dev, REPORT_LOOP, LOOP_SIZE))))
    s.update(zip(HAPTICS_NAMES, struct.unpack_from(
        HAPTICS_FORMAT, read_feature(dev, REPORT_HAPTICS, HAPTICS_SIZE))))
    return s


def check_versions(s):
    found = (s["version"], s["loop_version"], s["hap_version"])
    expected = (REPORT_VERSION, LOOP_REPORT_VERSION, HAPTICS_REPORT_VERSION)
    if found != expected:
        sys.exit(f"Stats report versions {found}, this script reads {expected}. "
                 "Use the stats.py from the same commit as the firmware.")


def ms(us):
    return ">65" if us >= 0xFFFF else f"{us / 1000:.1f}"


def slowest_section(s):
    name = max(SECTIONS, key=lambda sec: s[f"{sec}_max_us"])
    return name, s[f"{name}_max_us"]


def line(s):
    w = max(s["window_ms"], 1) / 1000
    rate = lambda key: s[key] / w
    connected = "" if s["flags"] & 0x01 else "  (no controller)"
    worst, worst_us = slowest_section(s)
    return (
        f"in {rate('bt_in_reports'):4.0f}Hz {ms(s['usb_in_lat_avg_us'])}/{ms(s['usb_in_lat_max_us'])}ms"
        f" gap {ms(s['bt_in_gap_max_us'])} >5ms {s['bt_in_gaps_over_5ms']:2} | "
        f"out {rate('usb_out_reports'):4.0f}/s {ms(s['ctl_lat_avg_us'])}/{ms(s['ctl_lat_max_us'])}ms | "
        f"aud {rate('aud_sent'):3.0f}/s {ms(s['aud_lat_avg_us'])}/{ms(s['aud_lat_max_us'])}ms"
        f" gap {ms(s['aud_gap_max_us'])} | "
        f"q {s['send_queue_max']} drop {s['send_queue_drops']} | "
        f"hap {rate('haptic_frames'):3.0f} drop {s['haptic_drops']} | "
        f"lvl {s['hap_mean_x100'] / 100:5.1f}/{s['hap_out_peak_x100'] / 100:5.1f} | "
        f"rmb {s['rumble_heavy_peak']:3}/{s['rumble_light_peak']:3} trg {s['trigger_reports']:3} | "
        f"spk {rate('spk_frames'):3.0f} drop {s['spk_drops']} | "
        f"usb {rate('usb_audio_frames'):5.0f} | "
        f"loop {ms(s['loop_max_us'])}ms >1ms {s['loops_over_1ms']} ({worst} {ms(worst_us)}) | "
        f"wait {s['blocking_waits']}/{ms(s['blocking_max_us'])}ms | "
        f"link {s['rssi']} {link_state(s)}{connected}"
    )


def link_state(s):
    """The dongle's role and the link mode, e.g. 'peripheral/active' or 'central/sniff 7.5ms'."""
    mode = LINK_MODES.get(s["link_mode"], str(s["link_mode"]))
    if s["link_mode"] and s["link_interval"]:
        mode += f" {s['link_interval'] * 0.625:.1f}ms"
    return f"{LINK_ROLES.get(s['link_role'], str(s['link_role']))}/{mode}"


def haptics_levels(windows):
    """Summary lines on how strong the haptics were and what the conversion lost."""
    samples = sum(s["hap_samples"] for s in windows)
    active = samples - sum(s["hap_silent"] for s in windows)
    if not active:
        return ["    no haptics signal from the PC"]
    # The window means and losses are shares of each window's total level;
    # weight them by its non-silent samples.
    weight = lambda s: s["hap_samples"] - s["hap_silent"]
    weighted = lambda key: sum(s[key] * weight(s) for s in windows) / active / 100
    in_peak = max(s["hap_in_peak"] for s in windows)
    out_peak = max(s["hap_out_peak_x100"] for s in windows) / 100
    buckets = {k: sum(s[k] for s in windows) / active * 100 for k in HAPTICS_BUCKETS}
    return [
        f"    signal {active / samples * 100:.0f}% of the time, average level {weighted('hap_mean_x100'):.1f} "
        f"of 127, highest {out_peak:.1f} (PC peak {in_peak / 32768 * 100:.0f}% of full scale)",
        f"    levels: under 1 step {buckets['hap_lost']:.0f}% (sent as zero), 1-8 {buckets['hap_low']:.0f}%, "
        f"8-32 {buckets['hap_mid']:.0f}%, 32-127 {buckets['hap_high']:.0f}%, "
        f"clipped {buckets['hap_clipped']:.1f}%",
        f"    strength lost: {weighted('hap_round_loss_x100'):.1f}% to rounding toward zero, "
        f"{weighted('hap_clip_loss_x100'):.1f}% to clipping",
    ]


def rumble_summary(windows):
    """Summary lines on the rumble and trigger output the PC sent."""
    reports = sum(s["rumble_reports"] for s in windows)
    improved = sum(s["rumble_improved"] for s in windows)
    active = sum(s["rumble_active"] for s in windows)
    triggers = sum(s["trigger_reports"] for s in windows)
    reduction = windows[-1]["rumble_reduction"]
    lines = [f"  Rumble:  {reports} reports with rumble emulation"
             + (f" ({improved} asking for the improved mode), {active} with a motor running, "
                f"highest heavy {max(s['rumble_heavy_peak'] for s in windows)}, "
                f"light {max(s['rumble_light_peak'] for s in windows)} of 255" if reports else "")]
    lines.append(f"  Triggers: {triggers} reports setting a trigger effect")
    lines.append("  Rumble strength reduction from the PC: "
                 + ("never set" if reduction == 0xFF else f"{reduction} (x 12.5%)"))
    return lines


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
    link = [s["rssi"] for s in windows if s["flags"] & 0x01]
    flags = windows[-1]["flags"]
    mode = "single" if flags & 0x08 else "double"
    speaker = "on" if flags & 0x04 else "off"
    loop_seconds = sum(s["loop_window_ms"] for s in windows) / 1000
    section_lines = []
    for sec in SECTIONS:
        share = sum(s[f"{sec}_total_us"] for s in windows) / 1e4 / loop_seconds if loop_seconds else 0
        longest = max(s[f"{sec}_max_us"] for s in windows)
        slow = sum(s[f"{sec}_over_500us"] for s in windows)
        section_lines.append(f"    {sec:9} {share:5.1f}% of the time, longest {ms(longest):>4} ms, "
                             f"{slow / seconds if seconds else 0:5.1f}/s over 0.5 ms")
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
        *haptics_levels(windows),
        *rumble_summary(windows),
        f"  Speaker: {per_s('spk_frames'):.1f} frames/s, dropped {tot['spk_drops']}",
        f"  USB audio from PC: {per_s('usb_audio_frames'):.1f} Hz",
        f"  Main loop: {per_s('loops'):.0f} passes/s, worst {ms(worst['loop_max_us'])} ms, "
        f"{tot['loops_over_1ms']} passes over 1 ms",
        *section_lines,
        f"  Blocking waits: {tot['blocking_waits']}, worst {ms(worst['blocking_max_us'])} ms",
        f"  Link quality: {min(link) if link else '?'} to {max(link) if link else '?'} (0 is good)",
        f"  Link: dongle {link_state(windows[-1])} at the end, "
        f"{sum(s['link_mode_changes'] for s in windows)} mode changes, "
        f"{sum(s['link_role_changes'] for s in windows)} role changes, "
        f"input gaps over 5 ms: {sum(s['bt_in_gaps_over_5ms'] for s in windows) / seconds if seconds else 0:.1f}/s",
        f"  Windows with dropped haptics or packets: {with_drops} of {len(windows)}",
    ))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--interval", type=float, default=1.0, help="seconds between reads (default 1)")
    parser.add_argument("--seconds", type=float, default=0, help="stop after this many seconds")
    parser.add_argument("--csv", help="also write every window to this CSV file")
    args = parser.parse_args()

    dev = open_device()
    try:
        check_versions(read_window(dev))  # discards the window since boot or the last run
    except DongleGone as exc:
        dev.close()
        sys.exit(f"Reading the statistics failed ({exc}). "
                 "Is a measurement build (-DENABLE_STATS=ON) flashed?")

    windows = []
    out = open(args.csv, "w", newline="") if args.csv else None
    writer = csv.DictWriter(out, fieldnames=NAMES + LOOP_NAMES + HAPTICS_NAMES) if out else None
    if writer:
        writer.writeheader()
    start = time.monotonic()
    print("Reading statistics, Ctrl+C to stop. Delays are avg/worst.")
    try:
        while not args.seconds or time.monotonic() - start < args.seconds:
            time.sleep(args.interval)
            s = read_window(dev)
            windows.append(s)
            if writer:
                writer.writerow(s)
                out.flush()
            print(f"{time.monotonic() - start:6.0f}s  {line(s)}")
    except KeyboardInterrupt:
        pass
    except DongleGone:
        print("The dongle disconnected (unplugged, or the controller turned off).")
    finally:
        if out:
            out.close()
        dev.close()
    print()
    print(summary(windows))


if __name__ == "__main__":
    main()

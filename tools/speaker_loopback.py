#!/usr/bin/env python3
"""
Compare controller audio buffer settings with a speaker-to-microphone loopback.

Plays short tone bursts through the controller speaker and records them back
through the controller microphone, for each audio_buffer_length value given.
The microphone path is the same for every value, so the difference between
the round trips is what that setting adds or saves on the way to the speaker.
The absolute round trip also contains the Windows audio and microphone paths.

  python tools/speaker_loopback.py                      # 64, 48, 32, 16
  python tools/speaker_loopback.py --lengths 64,32 --bursts 15

Each value is applied in RAM only; the original value is restored at the end
and nothing is written to flash. Keep the room quiet, unplug any headset from
the controller and turn its Windows volume up. Works with any firmware build.

Requires: pip install hidapi sounddevice numpy
"""
import argparse
import statistics
import sys
import threading
import time

from config_tool import open_device, read_config, write_config

RATE = 48000
OUT_CHANNELS = 4           # speaker L/R, haptics L/R
BURST_MS = 5
BURST_HZ = 1000
GAP_S = 0.8                # between bursts, well over the ~0.35 s round trip
SETTLE_S = 1.0             # after changing the setting
DEVICE_NAMES = ("dualsense", "wireless controller")


def load_audio():
    try:
        import numpy
        import sounddevice
    except ImportError:
        sys.exit("Missing dependency. Install with:  pip install sounddevice numpy")
    return numpy, sounddevice


def find_devices(sd):
    wasapi = next((i for i, api in enumerate(sd.query_hostapis()) if "WASAPI" in api["name"]), None)
    if wasapi is None:
        sys.exit("No WASAPI audio API found; this test needs Windows.")
    out_dev = in_dev = None
    for index, device in enumerate(sd.query_devices()):
        if device["hostapi"] != wasapi or not any(n in device["name"].lower() for n in DEVICE_NAMES):
            continue
        if device["max_output_channels"] >= OUT_CHANNELS and out_dev is None:
            out_dev = index
        if device["max_input_channels"] >= 1 and in_dev is None:
            in_dev = index
    if out_dev is None or in_dev is None:
        sys.exit("The dongle's speaker or microphone device was not found. Is the controller connected?")
    return out_dev, in_dev


class Loopback:
    """Plays bursts on request and timestamps their return on the microphone."""

    def __init__(self, np, sd, out_dev, in_dev):
        self.np = np
        t = np.arange(int(RATE * BURST_MS / 1000)) / RATE
        tone = (np.sin(2 * np.pi * BURST_HZ * t) * 0.8 * 32767).astype(np.int16)
        self.burst = np.zeros((len(tone), OUT_CHANNELS), dtype=np.int16)
        self.burst[:, 0] = tone  # speaker left
        self.burst[:, 1] = tone  # speaker right
        self.lock = threading.Lock()
        self.armed = False
        self.written_at = None
        self.heard_at = None
        self.noise = 200.0
        in_channels = sd.query_devices(in_dev)["max_input_channels"]
        self.out = sd.OutputStream(device=out_dev, samplerate=RATE, channels=OUT_CHANNELS, dtype="int16",
                                   latency="low", callback=self._play,
                                   extra_settings=sd.WasapiSettings(exclusive=False))
        self.inp = sd.InputStream(device=in_dev, samplerate=RATE, channels=in_channels, dtype="int16",
                                  latency="low", callback=self._listen,
                                  extra_settings=sd.WasapiSettings(exclusive=False))

    def _play(self, outdata, frames, _time, _status):
        outdata.fill(0)
        with self.lock:
            if self.armed and frames >= len(self.burst):
                outdata[:len(self.burst)] = self.burst
                self.written_at = time.perf_counter()
                self.armed = False

    def _listen(self, indata, frames, _time, _status):
        now = time.perf_counter()
        level = self.np.abs(indata.astype(self.np.int32)).max(axis=1)
        with self.lock:
            if self.written_at is None:
                # Track the background level before a burst is played.
                self.noise = 0.95 * self.noise + 0.05 * float(level.mean())
                return
            if self.heard_at is not None:
                return
            loud = self.np.nonzero(level > max(8 * self.noise, 1500))[0]
            if len(loud):
                # The block ends at `now`; step back to the first loud sample.
                self.heard_at = now - (frames - loud[0]) / RATE

    def measure(self, bursts):
        delays = []
        for _ in range(bursts):
            with self.lock:
                self.written_at = None
                self.heard_at = None
                self.armed = True
            time.sleep(GAP_S)
            with self.lock:
                if self.written_at is not None and self.heard_at is not None:
                    delays.append((self.heard_at - self.written_at) * 1000)
        return delays


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--lengths", default="64,48,32,16",
                        help="comma-separated audio_buffer_length values (16-128)")
    parser.add_argument("--bursts", type=int, default=12, help="bursts per value (default 12)")
    args = parser.parse_args()
    lengths = [int(v) for v in args.lengths.split(",")]
    if any(not 16 <= v <= 128 for v in lengths):
        sys.exit("audio_buffer_length values must be between 16 and 128.")

    np, sd = load_audio()
    out_dev, in_dev = find_devices(sd)
    dev = open_device()
    cfg = read_config(dev)
    original = cfg["audio_buffer_length"]
    if cfg["speaker_select"] == 3:
        sys.exit("The controller speaker is disabled (speaker_select=3).")
    if cfg["mic_select"] == 3:
        sys.exit("The controller microphone is disabled (mic_select=3).")

    loop = Loopback(np, sd, out_dev, in_dev)
    results = {}
    try:
        with loop.out, loop.inp:
            time.sleep(SETTLE_S)
            for length in lengths:
                cfg["audio_buffer_length"] = length
                write_config(dev, cfg, save=False)
                time.sleep(SETTLE_S)
                delays = loop.measure(args.bursts)
                results[length] = delays
                if delays:
                    print(f"audio_buffer_length {length:3}: median {statistics.median(delays):6.1f} ms "
                          f"(min {min(delays):.1f}, max {max(delays):.1f}, heard {len(delays)}/{args.bursts})")
                else:
                    print(f"audio_buffer_length {length:3}: no bursts heard")
    finally:
        cfg["audio_buffer_length"] = original
        write_config(dev, cfg, save=False)
        dev.close()
        print(f"Restored audio_buffer_length {original}.")

    heard = {k: statistics.median(v) for k, v in results.items() if v}
    if len(heard) >= 2 and original in heard:
        print("\nCompared with the current setting:")
        for length, median in heard.items():
            print(f"  {length:3}: {median - heard[original]:+6.1f} ms")


if __name__ == "__main__":
    main()

"""Host regression: python tests/test_stats.py (requires g++ on PATH).

tools/stats.py and tools/audio_latency.py decode feature reports 0xFC to 0xFF
by hand; this keeps their field lists in step with the structs in src/stats.h.
"""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import audio_latency  # noqa: E402
import stats  # noqa: E402


def python_offsets(fields):
    """name offset lines for (name, struct format) pairs, plus the size."""
    lines, offset = [], 0
    for name, fmt in fields:
        lines.append(f'{name} {offset}')
        offset += struct.calcsize('<' + fmt)
    return lines + [f'size {offset}']


def firmware_offsets(struct_name, members):
    """The same lines, as the compiler lays out the packed struct."""
    prints = ''.join(
        f'    std::printf("{name} %zu\\n", offsetof({struct_name}, {member}));\n'
        for name, member in members)
    source = ('#include <cstddef>\n#include <cstdio>\n#include "stats.h"\n'
              'int main() {\n' + prints +
              f'    std::printf("size %zu\\n", sizeof({struct_name}));\n}}\n')
    with tempfile.TemporaryDirectory() as directory:
        tmp = Path(directory)
        (tmp / 'layout.cpp').write_text(source)
        exe = tmp / 'layout.exe'
        subprocess.run(['g++', '-std=c++17', '-I', str(ROOT / 'src'),
                        str(tmp / 'layout.cpp'), '-o', str(exe)], check=True)
        out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
    return [line for line in out.split('\n') if line]


class StatsLayoutTests(unittest.TestCase):
    def test_counters_layout_matches_firmware(self):
        members = [(name, name) for name, _ in stats.FIELDS]
        self.assertEqual(firmware_offsets('StatsReport', members), python_offsets(stats.FIELDS))

    def test_loop_layout_matches_firmware(self):
        header = (('loop_version', 'version'), ('section_count', 'section_count'),
                  ('loop_window_ms', 'window_ms'))
        members = list(header)
        fields = list(stats.LOOP_HEADER)
        for i, section in enumerate(stats.SECTIONS):
            for name, fmt in stats.SECTION_FIELDS:
                members.append((f'{section}_{name}', f'section[{i}].{name}'))
                fields.append((f'{section}_{name}', fmt))
        for name, fmt in stats.LINK_FIELDS:
            members.append((name, name))
            fields.append((name, fmt))
        self.assertEqual(firmware_offsets('StatsLoopReport', members), python_offsets(fields))
        self.assertEqual(stats.LOOP_SIZE, struct.calcsize(stats.LOOP_FORMAT))

    def test_audio_layout_matches_firmware(self):
        names = ('version', 'click_count', 'click_age_us')
        fields = list(zip(names, audio_latency.AUDIO_FORMAT.lstrip('<')))
        members = [(name, name) for name in names]
        self.assertEqual(firmware_offsets('StatsAudioReport', members), python_offsets(fields))

    def test_haptics_layout_matches_firmware(self):
        members = [(name, name.removeprefix('hap_')) for name, _ in stats.HAPTICS_FIELDS]
        self.assertEqual(firmware_offsets('StatsHapticsReport', members),
                         python_offsets(stats.HAPTICS_FIELDS))

    def test_ids_match_firmware(self):
        header = (ROOT / 'src' / 'stats.h').read_text()
        self.assertIn(f'#define STATS_REPORT_ID 0x{stats.REPORT_STATS:02X}', header)
        self.assertIn(f'#define STATS_REPORT_VERSION {stats.REPORT_VERSION}', header)
        self.assertIn(f'#define STATS_LOOP_REPORT_ID 0x{stats.REPORT_LOOP:02X}', header)
        self.assertIn(f'#define STATS_LOOP_REPORT_VERSION {stats.LOOP_REPORT_VERSION}', header)
        self.assertIn(f'#define STATS_AUDIO_REPORT_ID 0x{audio_latency.REPORT_AUDIO:02X}', header)
        self.assertIn(f'#define STATS_AUDIO_REPORT_VERSION {audio_latency.AUDIO_REPORT_VERSION}', header)
        self.assertIn(f'#define STATS_HAPTICS_REPORT_ID 0x{stats.REPORT_HAPTICS:02X}', header)
        self.assertIn(f'#define STATS_HAPTICS_REPORT_VERSION {stats.HAPTICS_REPORT_VERSION}', header)
        # The section names follow enum StatsSection.
        enum = [line.split(',')[0].strip() for line in header.splitlines()
                if line.strip().startswith('STATS_SEC_') and 'COUNT' not in line]
        self.assertEqual([e.removeprefix('STATS_SEC_').lower() for e in enum], list(stats.SECTIONS))


if __name__ == '__main__':
    unittest.main()

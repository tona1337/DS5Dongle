"""Host regression: python tests/test_stats.py (requires g++ on PATH).

tools/stats.py decodes feature report 0xFC by hand; this keeps its field list
in step with StatsReport in src/stats.h.
"""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import stats  # noqa: E402


class StatsLayoutTests(unittest.TestCase):
    def test_layout_matches_firmware(self):
        # Offsets as tools/stats.py sees them.
        expected = []
        offset = 0
        for name, fmt in stats.FIELDS:
            expected.append(f'{name} {offset}')
            offset += struct.calcsize('<' + fmt)
        expected.append(f'size {offset}')

        # Offsets as the firmware compiler lays out the packed struct.
        prints = ''.join(
            f'    std::printf("{name} %zu\\n", offsetof(StatsReport, {name}));\n'
            for name, _ in stats.FIELDS)
        source = ('#include <cstddef>\n#include <cstdio>\n#include "stats.h"\n'
                  'int main() {\n' + prints +
                  '    std::printf("size %zu\\n", sizeof(StatsReport));\n}\n')
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / 'layout.cpp').write_text(source)
            exe = tmp / 'layout.exe'
            subprocess.run(['g++', '-std=c++17', '-I', str(ROOT / 'src'),
                            str(tmp / 'layout.cpp'), '-o', str(exe)], check=True)
            actual = subprocess.run([str(exe)], check=True, capture_output=True,
                                    text=True).stdout.split('\n')
        self.assertEqual([l for l in actual if l], expected)
        self.assertEqual(stats.SIZE, offset)

    def test_ids_match_firmware(self):
        header = (ROOT / 'src' / 'stats.h').read_text()
        self.assertIn(f'#define STATS_REPORT_ID 0x{stats.REPORT_STATS:02X}', header)
        self.assertIn(f'#define STATS_REPORT_VERSION {stats.REPORT_VERSION}', header)


if __name__ == '__main__':
    unittest.main()

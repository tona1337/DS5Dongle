"""Host regression: python tests/test_config_layout.py (requires g++ on PATH).

tools/config_tool.py packs and unpacks Config_body by hand from its FIELDS
table; this keeps that table in step with the struct in src/config.h, so a
field added or reordered on one side only fails here instead of writing
settings into the wrong fields.
"""
import importlib.util
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('config_tool', ROOT / 'tools/config_tool.py')
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)


class ConfigLayoutTests(unittest.TestCase):
    def test_fields_match_config_body(self):
        expected, offset = [], 0
        for name, kind, _validator, _help in tool.FIELDS:
            expected.append(f'{name} {offset}')
            offset += struct.calcsize('<' + tool.KIND_TO_CODE[kind])
        expected.append(f'size {offset}')

        prints = ''.join(
            f'    std::printf("{name} %zu\\n", offsetof(Config_body, {name}));\n'
            for name, *_ in tool.FIELDS)
        source = ('#include <cstddef>\n#include <cstdio>\n#include "config.h"\n'
                  'int main() {\n' + prints +
                  '    std::printf("size %zu\\n", sizeof(Config_body));\n}\n')
        with tempfile.TemporaryDirectory() as directory:
            tmp = Path(directory)
            (tmp / 'layout.cpp').write_text(source)
            exe = tmp / 'layout.exe'
            # ENABLE_WAKE_HID as in the firmware build; config.h compiles either way.
            subprocess.run(['g++', '-std=c++17', '-DENABLE_WAKE_HID', '-I', str(ROOT / 'src'),
                            str(tmp / 'layout.cpp'), '-o', str(exe)], check=True)
            out = subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
        self.assertEqual([line for line in out.split('\n') if line], expected)
        self.assertEqual(tool.BODY_SIZE, offset)


if __name__ == '__main__':
    unittest.main()

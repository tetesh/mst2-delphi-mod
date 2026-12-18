"""Exercise normalized settings across old schemas and installed-raster receipts."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class ProjectionRuntimeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory()
        work = Path(cls.temporary.name)
        source = work / 'runtime.c'
        source.write_text(r'''
#include "projection_settings.h"
int main(int argc, char **argv) {
    struct projection_settings s;
    char input[PROJECTION_SETTINGS_SERIALIZED_SIZE], output[sizeof(input)], reason[128];
    size_t n;
    int size;
    (void)argv;
    projection_settings_defaults(&s);
    if (argc > 1) {
        n = fread(input, 1, sizeof(input), stdin);
        if (n == sizeof(input) || memchr(input, 0, n)) return 2;
        input[n] = 0;
        if (projection_settings_parse(input, &s, NULL, NULL, reason, sizeof(reason))) return 3;
    }
    size = projection_settings_serialize(&s, output, sizeof(output));
    return size < 0 || fwrite(output, 1, (size_t)size, stdout) != (size_t)size;
}
''')
        cls.binary = work / 'runtime'
        subprocess.run(['cc', '-std=gnu99', '-Wall', '-Wextra', '-Werror',
                        '-I', str(ROOT / 'src/common'), str(source), '-o', str(cls.binary)], check=True)
        cls.defaults = subprocess.check_output([cls.binary], text=True)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def parse(self, text, ok=True):
        result = subprocess.run([self.binary, 'parse'], input=text, text=True, capture_output=True)
        self.assertEqual(result.returncode == 0, ok, (text, result.stderr))
        return result.stdout

    def test_legacy_complete_and_three_section_defaults(self):
        old = self.defaults.replace('show_street_name=true\n', '')
        old = old.replace('[android-auto.aid-12]\nhide_app_turn_card=true',
                          '[android-auto.aid-12]\nhide_app_turn_card=false')
        expected = self.defaults.replace('[android-auto.aid-12]\nhide_app_turn_card=true',
                                         '[android-auto.aid-12]\nhide_app_turn_card=false')
        self.assertEqual(self.parse(old), expected)
        self.assertEqual(self.parse(old.split('[carplay.aid-12]')[0]), expected)

    def test_both_raster_receipts_preserve_independent_flags(self):
        flags = self.defaults.replace('[android-auto.aid-12]\nhide_app_turn_card=true',
                                      '[android-auto.aid-12]\nhide_app_turn_card=false')
        flags = flags.replace('safe_area_bottom=0\nshow_street_name=true',
                              'safe_area_bottom=0\nshow_street_name=false', 1)
        for profile in ('aid-10', 'aid-12'):
            value = 'active_video_profile=' + profile + '\n\n' + flags
            self.assertEqual(self.parse(value), value)

    def test_invalid_metadata_text_flags_and_missing_original_fields(self):
        for prefix in ('active_video_profile=auto\n', 'active_video_profile=aid-13\n',
                       'active_video_profile=aid-10\nactive_video_profile=aid-12\n',
                       'unexpected_key=true\n'):
            self.parse(prefix + self.defaults, False)
        for value in ('yes', '1', 'TRUE', ''):
            self.parse(self.defaults.replace('show_street_name=true', 'show_street_name=' + value, 1), False)
        self.parse(self.defaults.replace('show_street_name=true\n',
                                         'show_street_name=true\nshow_street_name=false\n', 1), False)
        self.parse(self.defaults.replace('dpi=130\n', '', 1), False)


if __name__ == '__main__':
    unittest.main()

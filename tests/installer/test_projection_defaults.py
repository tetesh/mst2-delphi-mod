"""Keep the shared runtime defaults, packaged INI and video profiles aligned."""
import configparser
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]

class ProjectionDefaultsTest(unittest.TestCase):
    def test_installer_template_matches_runtime_and_geometry(self):
        ini = configparser.ConfigParser()
        text = (ROOT / 'installer/config.ini').read_text()
        ini.read_string('[global]\n' + text)
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            code = work / 'defaults.c'
            code.write_text('#include "projection_settings.h"\nint main(void) { struct projection_settings s; '
                            'char b[PROJECTION_SETTINGS_SERIALIZED_SIZE]; projection_settings_defaults(&s); '
                            'int n=projection_settings_serialize(&s,b,sizeof(b)); '
                            'return n<0 || fwrite(b,1,n,stdout)!=(size_t)n; }\n')
            binary = work / 'defaults'
            subprocess.run(['cc', '-std=gnu99', '-Wall', '-Wextra', '-Werror', '-I',
                            str(ROOT / 'src/common'), str(code), '-o', str(binary)], check=True)
            actual = configparser.ConfigParser()
            actual.read_string(subprocess.check_output([binary], text=True))
        for profile in ('aid-10', 'aid-12'):
            section = 'android-auto.' + profile
            self.assertEqual(dict(actual[section]), dict(ini[section]))
            video = json.loads((ROOT / 'video-profiles' / (profile + '.json')).read_text())
            self.assertEqual(ini.getint(section, 'dpi'), video['aa_dpi'])
            for side, value in video['ui_insets'].items():
                self.assertEqual(ini.getint(section, 'safe_area_' + side), value)
        self.assertEqual(dict(actual['carplay.aid-10']), dict(ini['carplay.aid-10']))
        self.assertEqual(dict(actual['carplay.aid-12']), dict(ini['carplay.aid-12']))
        for section in actual.sections():
            self.assertTrue(actual.getboolean(section, 'show_street_name'))
        self.assertTrue(actual.getboolean('android-auto.aid-12', 'hide_app_turn_card'))

if __name__ == '__main__':
    unittest.main()

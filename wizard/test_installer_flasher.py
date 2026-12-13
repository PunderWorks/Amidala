"""Checks flasher.js against the esptool-js bundle it loads.

Run: python3 -m unittest discover -s wizard -p "test_*.py"

flasher.js called loader.afterFlash() behind an `if (loader.afterFlash)`
guard, but the vendored esptool-js 0.4.7 has no such method, so the board was
never reset after flashing. Nothing failed: the guard hid it. These tests read
both files, so a call to a method the bundle doesn't have (after a rename, or
an esptool-js upgrade) fails here instead.
"""
import os
import re
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
FLASHER = os.path.join(HERE, 'firmware-installer', 'flasher.js')


def read(path):
    with open(path, encoding='utf-8') as f:
        return f.read()


def bundle_path(flasher):
    m = re.search(r"'(esptool-js/esptool-js-[0-9.]+\.bundle\.js)'", flasher)
    assert m, 'flasher.js no longer names its esptool-js bundle'
    return os.path.join(HERE, 'firmware-installer', 'vendor', m.group(1))


def defines_method(bundle, name):
    return re.search(r'(?:async\s+)?\b' + re.escape(name) + r'\([^)]*\)\s*\{', bundle) is not None


class FlasherUsesTheBundlesApi(unittest.TestCase):
    def setUp(self):
        self.flasher = read(FLASHER)
        self.bundle = read(bundle_path(self.flasher))

    def test_every_loader_method_it_calls_exists(self):
        called = set(re.findall(r'\bloader\.([A-Za-z_]\w*)\s*\(', self.flasher))
        self.assertTrue(called, 'found no loader method calls in flasher.js')
        missing = sorted(m for m in called if not defines_method(self.bundle, m))
        self.assertEqual(missing, [], 'esptool-js bundle has no method(s): ' + ', '.join(missing))

    def test_no_method_is_hidden_behind_an_existence_check(self):
        # `if (loader.x)` is how the missing afterFlash() went unnoticed.
        self.assertIsNone(re.search(r'if\s*\(\s*loader\.\w+\s*\)', self.flasher))

    def test_resets_the_board_after_writing(self):
        write = self.flasher.find('loader.writeFlash(')
        reset = self.flasher.find('loader.hardReset(')
        self.assertNotEqual(write, -1)
        self.assertGreater(reset, write, 'flasher.js must call loader.hardReset() after writeFlash()')


if __name__ == '__main__':
    unittest.main()

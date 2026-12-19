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
REPO = os.path.dirname(HERE)
FLASHER = os.path.join(HERE, 'firmware-installer', 'flasher.js')
INSTALLER_HTML = os.path.join(HERE, 'firmware-installer', 'index.html')
MATRIX_YML = os.path.join(REPO, '.github', 'workflows', 'build-firmware-matrix.yml')


def select_options(html, select_id):
    m = re.search(
        r'<select\s+id="' + re.escape(select_id) + r'">(.*?)</select>',
        html,
        re.DOTALL,
    )
    assert m, f'missing <select id="{select_id}">'
    return re.findall(r'<option\s+value="([^"]+)"', m.group(1))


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


class InstallerAndMatrixStayInSync(unittest.TestCase):
    def setUp(self):
        self.html = read(INSTALLER_HTML)
        self.flasher = read(FLASHER)
        self.matrix = read(MATRIX_YML)

    def test_board_selector_matches_v2_and_v2lite(self):
        boards = select_options(self.html, 'sel-board')
        self.assertEqual(boards, ['v2', 'v2lite'])
        self.assertNotIn('n16r8', boards)

    def test_flasher_board_flash_mb_matches_selector(self):
        m = re.search(r'const\s+BOARD_FLASH_MB\s*=\s*\{([^}]+)\}', self.flasher)
        self.assertIsNotNone(m, 'missing BOARD_FLASH_MB in flasher.js')
        pairs = re.findall(r'(\w+)\s*:\s*(\d+)', m.group(1))
        mapping = {k: int(v) for k, v in pairs}
        self.assertEqual(mapping, {'v2': 16, 'v2lite': 16})

    def test_matrix_boards_drive_and_dome_match_installer(self):
        bm = re.search(r'board:\s*\[([^\]]+)\]', self.matrix)
        self.assertIsNotNone(bm, 'missing matrix.board list')
        matrix_boards = [
            re.sub(r'^esp32s3-', '', b.strip())
            for b in bm.group(1).split(',')
            if b.strip()
        ]
        self.assertEqual(matrix_boards, select_options(self.html, 'sel-board'))

        drive_block = re.search(r'\n        drive:\n((?:          - .*\n)+)', self.matrix)
        dome_block = re.search(r'\n        dome:\n((?:          - .*\n)+)', self.matrix)
        self.assertIsNotNone(drive_block, 'missing matrix.drive list')
        self.assertIsNotNone(dome_block, 'missing matrix.dome list')
        matrix_drives = re.findall(r'slug:\s*(\w+)', drive_block.group(1))
        matrix_domes = re.findall(r'slug:\s*(\w+)', dome_block.group(1))

        self.assertEqual(sorted(matrix_drives), sorted(select_options(self.html, 'sel-drive')))
        self.assertEqual(sorted(matrix_domes), sorted(select_options(self.html, 'sel-dome')))

    def test_matrix_uploads_factory_and_ota_and_installer_fetches_factory(self):
        self.assertIn('firmware.factory.bin', self.matrix)
        self.assertIn('factory_name="${base}-factory.bin"', self.matrix)
        self.assertIn('firmware.bin', self.matrix)
        self.assertIn('ota_name="${base}-ota.bin"', self.matrix)
        self.assertIn('steps.rename.outputs.factory_filename', self.matrix)
        self.assertIn('steps.rename.outputs.ota_filename', self.matrix)
        self.assertIn(
            'const filename = `amidala-${board}-drive_${drive}-dome_${dome}-factory.bin`;',
            self.html,
        )


if __name__ == '__main__':
    unittest.main()

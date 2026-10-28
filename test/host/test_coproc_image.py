"""Check ESP chip IDs and descriptor magic against fixed image header vectors."""
import pathlib
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]


class CoprocImageTest(unittest.TestCase):
    def check_image(self, chip, expected, *, magic=0xE9, desc=b'\x32\x54\xcd\xab', size=208):
        # ESP image header: magic at 0, little-endian chip ID at 12;
        # esp_app_desc_t starts after the 24-byte header and 8-byte segment header.
        data = bytearray(208)
        data[0] = magic
        data[12:14] = chip.to_bytes(2, 'little')
        data[32:36] = desc
        with tempfile.TemporaryDirectory() as directory:
            image = pathlib.Path(directory) / 'coproc.bin'
            image.write_bytes(data[:size])
            script = pathlib.Path(directory) / 'check.cmake'
            script.write_text(
                f'include("{ROOT}/cmake/aether_coproc.cmake")\n'
                f'aether_check_coproc("{image}" "{expected}" "test")\n')
            return subprocess.run(['cmake', '-P', str(script)], capture_output=True, text=True)

    def test_matching_chips(self):
        for chip, expected in [(13, '0d00'), (23, '1700')]:
            with self.subTest(chip=chip):
                result = self.check_image(chip, expected)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_crossed_chips(self):
        for chip, expected in [(23, '0d00'), (13, '1700')]:
            with self.subTest(chip=chip):
                result = self.check_image(chip, expected)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('requires an ESP32-', result.stderr)

    def test_invalid_headers(self):
        for kwargs in [dict(magic=0), dict(desc=b'\x00' * 4), dict(size=207)]:
            with self.subTest(kwargs=kwargs):
                self.assertNotEqual(self.check_image(13, '0d00', **kwargs).returncode, 0)


if __name__ == '__main__':
    unittest.main()

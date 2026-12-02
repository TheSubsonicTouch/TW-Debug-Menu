"""Isolated installer smoke tests; never touches a real game or save."""
import pathlib
import subprocess
import sys
import tempfile
import unittest

INSTALLER = pathlib.Path(__file__).with_name('install_unlock_all.py')

class InstallerTests(unittest.TestCase):
    def test_install_reinstall_restore(self):
        with tempfile.TemporaryDirectory() as tmp:
            game = pathlib.Path(tmp)
            (game / 'TriadWars.exe').touch()
            ls = game / 'LocalServer'
            ls.mkdir()
            normal = b'# normal server\n'
            (ls / 'handlers.py').write_bytes(b'# mission skip hook\n')
            (ls / 'handlers.py.before-mission-skip').write_bytes(normal)
            (ls / 'mission_skip.py').touch()
            (ls / 'mission_skip.request').touch()
            menu = b'menu fixture' * 100000
            (game / 'dinput8.dll').write_bytes(menu)
            def run(*args):
                subprocess.run([sys.executable, str(INSTALLER), '--game-dir', tmp, *args], check=True, stdout=subprocess.PIPE)
            run()
            self.assertEqual((ls / 'handlers.py').read_bytes(), normal)
            self.assertFalse((ls / 'mission_skip.py').exists())
            self.assertFalse((ls / 'mission_skip.request').exists())
            self.assertEqual((game / 'dinput8_48.dll').read_bytes(), menu)
            self.assertTrue((ls / 'unlock_all.py').exists())
            run()
            self.assertEqual((game / 'dinput8_48.dll').read_bytes(), menu)
            run('--restore')
            self.assertEqual((game / 'dinput8.dll').read_bytes(), menu)
            self.assertFalse((game / 'dinput8_48.dll').exists())
            self.assertFalse((ls / 'unlock_all.py').exists())

if __name__ == '__main__':
    unittest.main()

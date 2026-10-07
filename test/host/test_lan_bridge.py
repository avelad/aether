"""Independent address and neighbour examples for the host LAN bridge."""
import importlib.util
from pathlib import Path
import sys
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "sim"))

spec = importlib.util.spec_from_file_location('lan_bridge', Path(__file__).resolve().parents[2] / 'sim/lan_bridge.py')
bridge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bridge)


class LANBridge(unittest.TestCase):
    def test_subnet_bounds(self):
        addresses = bridge.scan_addresses('192.168.178.46', '255.255.255.0')
        self.assertEqual(len(addresses), 254)
        self.assertEqual(addresses[0], '192.168.178.1')
        self.assertEqual(addresses[-1], '192.168.178.254')
        addresses = bridge.scan_addresses('10.23.45.46', '255.255.0.0')
        self.assertEqual(len(addresses), 254)
        self.assertEqual(addresses[0], '10.23.45.1')
        self.assertEqual(addresses[-1], '10.23.45.254')
        self.assertEqual(bridge.scan_addresses('10.0.0.2', '255.255.255.254'), [])

    def test_neighbour_scope_and_incomplete_entries(self):
        text = '\n'.join([
            '? (192.168.178.1) at 60:b5:8d:6b:20:d0 on en8 ifscope [ethernet]',
            '? (192.168.178.2) at (incomplete) on en8 ifscope [ethernet]',
            '? (192.168.178.3) at a:b:c:d:e:f on en8 ifscope [ethernet]',
            '? (192.168.178.4) at 01:02:03:04:05:06 on en0 ifscope [ethernet]',
            '? (192.168.179.1) at 01:02:03:04:05:06 on en8 ifscope [ethernet]',
        ])
        self.assertEqual(bridge.neighbours(text, 'en8', {'192.168.178.1', '192.168.178.2', '192.168.178.3', '192.168.178.4'}),
                         {'192.168.178.1': '60:b5:8d:6b:20:d0', '192.168.178.3': '0a:0b:0c:0d:0e:0f'})


if __name__ == '__main__':
    unittest.main()

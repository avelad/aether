#!/usr/bin/env python3
"""Check compiled source/dependency isolation and optional pre-change sizes."""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--baseline-v1', type=Path)
parser.add_argument('--baseline-air', type=Path)
args = parser.parse_args()
USB_SOURCES = {'net_usb.cpp', 'usb_ethernet_manager.cpp', 'usb_ethernet_transport.cpp',
               'usb_host_service.cpp', 'board_usb_power.cpp', 'settings_usb.c'}
USB_DEPENDENCIES = {'espressif__iot_eth', 'espressif__iot_usbh_cdc', 'espressif__iot_usbh_ecm'}
for board, baseline in [('t_display_p4', args.baseline_v1),
                         ('t_display_p4_v2', None), ('t_display_p4_air', args.baseline_air)]:
    build = ROOT / ('build_' + board)
    description = json.loads((build / 'project_description.json').read_text())
    components = set(description['build_components'])
    commands = json.loads((build / 'compile_commands.json').read_text())
    sources = {Path(command['file']).name for command in commands}
    v2 = board == 't_display_p4_v2'
    assert (USB_DEPENDENCIES <= components) if v2 else not (USB_DEPENDENCIES & components), board
    assert (USB_SOURCES <= sources) if v2 else not (USB_SOURCES & sources), board
    binary = (build / 'aether.bin').read_bytes()
    note = b'Supplies 5 V to Type-A. Ethernet works independently.'
    assert (note in binary) == v2, board
    if v2:
        config = (ROOT / 'sdkconfig.t_display_p4_v2').read_text()
        assert '# CONFIG_ECM_AUTO_LINK_UP_AFTER_NO_NOTIFICATION is not set' in config
        assert 'CONFIG_USB_HOST_HUBS_SUPPORTED=y' in config
        assert 'CONFIG_USB_HOST_ENABLE_ENUM_FILTER_CALLBACK=y' in config
    if baseline:
        assert len(binary) == baseline.stat().st_size, f'{board}: size changed'
    print(f'{board}: {len(binary):,} bytes; USB sources/dependencies/strings {"present" if v2 else "absent"}'
          + ('; size unchanged' if baseline else ''))

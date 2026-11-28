#!/usr/bin/python3
# SPDX-License-Identifier: MIT
"""Select an explicitly installed IPA pair by running kernel release."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

CELLULAR = Path('/usr/local/lib/mi6-cellular')
STATE = Path('/var/lib/mi6-cellular')


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    release = os.uname().release
    if not release or Path(release).name != release or release in ('.', '..'):
        raise SystemExit('Invalid running kernel release')
    directory = CELLULAR / 'rebuilt' / release
    if not directory.is_dir():
        original = str(CELLULAR / 'ipa-prepare.py')
        os.execv(sys.executable, [sys.executable, original])
    compatible = Path('/sys/firmware/devicetree/base/compatible').read_bytes().split(b'\0')
    if os.geteuid() != 0 or b'xiaomi,sagit' not in compatible:
        raise SystemExit('IPA overlay requires root on a Xiaomi Mi 6')
    if not (STATE / 'ipa-enabled').is_file():
        print('IPA is disabled in the existing R7 settings.', flush=True)
        return
    manifest = json.loads((directory / 'manifest.json').read_text())
    module = directory / 'ipa.ko'
    if (manifest['kernel_release'] != release or
            digest(Path('/sys/kernel/notes')) != manifest['kernel_notes_sha256'] or
            digest(module) != manifest['module_sha256']):
        raise SystemExit('Rebuilt IPA module/kernel identity mismatch; refusing to load')
    if any((STATE / flag).exists() for flag in (
            'ipa-probe-once', 'ipa-driver-probe-once', 'modem-stock-probe-once')):
        raise SystemExit('Existing R7 one-time modem experiment is pending')
    subprocess.run(['/sbin/modprobe', '-a', 'qmi_helpers', 'qcom_common', 'mdt_loader'], check=True)
    subprocess.run(['/sbin/insmod', str(module)], check=True)
    driver = Path('/sys/bus/platform/devices/1e40000.ipa/driver')
    for _ in range(100):
        if driver.is_symlink():
            print(f'Rebuilt IPA bound before modem startup ({release}).', flush=True)
            return
        time.sleep(0.2)
    raise SystemExit('Rebuilt IPA did not bind before modem startup')


if __name__ == '__main__':
    main()

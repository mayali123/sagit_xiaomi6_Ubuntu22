#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Prepare version-specific IPA files for an existing R7 Ubuntu installation."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=Path('out'))
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    build = args.build
    result = json.loads((build / 'BUILD_RESULT.json').read_text())
    release = result['kernel_release']
    module = build / 'external/ipa/ipa.ko'
    notes = build / 'kernel.notes'
    if not re.fullmatch(r'6\.0\.0-mi6-suspend1-[A-Za-z0-9._-]{1,24}', release):
        parser.error('Use a distinct build suffix so the existing R7 boot keeps its own IPA module')
    if (release != (build / 'include/config/kernel.release').read_text().strip() or
            sha(module) != result['ipa_external_sha256'] or
            sha(notes) != result['kernel_notes_sha256']):
        parser.error('IPA does not match the supplied build record')
    vermagic = subprocess.check_output(['modinfo', '-F', 'vermagic', str(module)], text=True).split()
    if not vermagic or vermagic[0] != release:
        parser.error('IPA vermagic does not match the kernel release')
    args.out.mkdir(parents=True)
    lib = args.out / 'usr/local/lib/mi6-cellular'
    directory = lib / 'rebuilt' / release
    directory.mkdir(parents=True)
    shutil.copyfile(module, directory / 'ipa.ko')
    manifest = {'kernel_release': release, 'kernel_notes_sha256': sha(notes), 'module_sha256': sha(module)}
    (directory / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    shutil.copyfile(ROOT / 'cellular/ipa-prepare-rebuilt.py', lib / 'ipa-prepare-rebuilt.py')
    dropin = args.out / 'etc/systemd/system/mi6-cellular-ipa.service.d/40-mi6-ipa-rebuilt.conf'
    dropin.parent.mkdir(parents=True)
    dropin.write_text('[Service]\nExecStart=\n'
                      'ExecStart=/usr/bin/python3 /usr/local/lib/mi6-cellular/ipa-prepare-rebuilt.py\n')
    print(json.dumps(manifest, indent=2))


if __name__ == '__main__':
    main()

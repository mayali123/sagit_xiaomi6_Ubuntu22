#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build the R7 kernel, final DTB, and matching modules out of tree."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
EXTERNAL = {
    'camera': ('external/imx386', 'mi6-camera'),
    'v4l2loopback': ('external/v4l2loopback', 'mi6-opencv'),
    'imu': ('imu/driver', 'mi6-imu'),
    'usb-host': ('usb-host', 'mi6-usb-host'),
    'audio-codec': ('audio/machine-codec', 'mi6-audio'),
    'audio-tfa': ('audio/tfa98xx', 'mi6-audio'),
    'wifi': ('wifi-reconnect/source', 'mi6-wifi-reconnect-20261121'),
    'ipa': ('cellular/ipa-gsi31-wrr1', None),
}


def sha(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024**2), b''):
            digest.update(block)
    return digest.hexdigest()


def build_id(path):
    notes = subprocess.check_output(['readelf', '-n', str(path)], text=True)
    values = re.findall(r'Build ID: ([0-9a-f]+)', notes)
    if len(values) != 1 or len(values[0]) != 40:
        raise RuntimeError(f'Expected one SHA-1 GNU build ID in {path}')
    return values[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, default=ROOT / 'out')
    parser.add_argument('--jobs', type=int, default=min(8, os.cpu_count() or 1))
    parser.add_argument('--suffix', default='-r7local', help='Choose a unique kernel release suffix')
    parser.add_argument('--cross-compile', help='GNU compiler prefix, including trailing hyphen')
    parser.add_argument('--alpine-root', type=Path, help='Optional existing x86_64 Alpine build root for bubblewrap')
    parser.add_argument('--dock-pd', action='store_true',
                        help='Build the experimental Mi 6 fixed-5V USB-C dock profile')
    parser.add_argument('--resume', action='store_true', help='Continue a build with the same inputs')
    args = parser.parse_args()
    if args.jobs < 1 or not re.fullmatch(r'(?:-[A-Za-z0-9._-]{1,24})?', args.suffix):
        parser.error('Use a positive job count and a suffix such as -r7local')
    if args.dock_pd and not args.suffix:
        parser.error('The dock profile requires a distinct kernel release suffix')
    out = args.out.resolve()
    if out == ROOT or out in ROOT.parents or out.is_relative_to(ROOT / 'kernel'):
        parser.error('Choose a separate output directory')
    env = {**os.environ, 'KBUILD_BUILD_USER': 'mi6', 'KBUILD_BUILD_HOST': 'ubuntu22-build',
           'KBUILD_BUILD_VERSION': '30', 'KBUILD_BUILD_TIMESTAMP': '2026-11-07 01:39:21 UTC'}
    cross = args.cross_compile or ('aarch64-alpine-linux-musl-' if args.alpine_root else 'aarch64-linux-gnu-')
    config = ROOT / 'config/kernel.config'
    inputs = {'suffix': args.suffix, 'cross_compile': cross, 'config': sha(config),
              'source': str(ROOT), 'alpine_root': str(args.alpine_root.resolve()) if args.alpine_root else None}
    if args.dock_pd:
        inputs['dock_pd'] = True
    state = out / 'build-inputs.json'
    if out.exists():
        if not args.resume or not state.is_file() or json.loads(state.read_text()) != inputs:
            parser.error('Output exists. Use a new directory or resume with identical inputs')
    else:
        out.mkdir(parents=True)
        shutil.copyfile(config, out / '.config')
        if args.dock_pd:
            subprocess.run([ROOT / 'kernel/scripts/config', '--file', out / '.config',
                            '--enable', 'TYPEC', '--enable', 'TYPEC_TCPM'], check=True)
        state.write_text(json.dumps(inputs, indent=2) + '\n')

    if args.alpine_root:
        tc = args.alpine_root.resolve()
        source_path, build_path = '/src', '/build'
        prefix = ['bwrap', '--unshare-user', '--uid', '0', '--gid', '0', '--ro-bind', str(tc), '/',
                  '--ro-bind', str(ROOT / 'kernel'), source_path, '--bind', str(out), build_path,
                  '--tmpfs', '/tmp', '--proc', '/proc', '--dev', '/dev',
                  '--setenv', 'PATH', '/usr/bin:/bin:/usr/sbin:/sbin']
    else:
        source_path, build_path = str(ROOT / 'kernel'), str(out)
        prefix = []
    if any(ch.isspace() for ch in source_path + build_path):
        parser.error('Kbuild needs source and build paths without spaces')

    def run(*command, capture=False):
        return subprocess.run(prefix + list(command), env=env, check=True, text=True, capture_output=capture)

    def make(*targets):
        run('make', '-C', source_path, 'O=' + build_path, 'ARCH=arm64',
            'CROSS_COMPILE=' + cross, 'LOCALVERSION=' + args.suffix, *targets)

    jobs = '-j' + str(args.jobs)
    make('olddefconfig')
    make(jobs, 'Image.gz', 'modules')
    release = (out / 'include/config/kernel.release').read_text().strip()
    if release != '6.0.0-mi6-suspend1' + args.suffix:
        raise RuntimeError(f'Unexpected KERNELRELEASE {release}')
    stage = out / 'stage'
    stage_args = ('INSTALL_MOD_PATH=' + build_path + '/stage', 'INSTALL_MOD_STRIP=1', 'DEPMOD=/bin/true')
    make(*stage_args, 'modules_install')
    symvers = out / 'Module.symvers'
    # Use current generated symbol CRCs. Wi-Fi provides its own ath10k exports.
    core_symvers = symvers.read_bytes()
    for name, (source, install_dir) in EXTERNAL.items():
        module_relative = 'external/ath/ath10k' if name == 'wifi' else 'external/' + name
        module = out / module_relative
        shutil.copytree(ROOT / source, module, dirs_exist_ok=True)
        module_arg = 'M=' + build_path + '/' + module_relative
        if name == 'wifi':
            ath_headers = ROOT / 'kernel/drivers/net/wireless/ath'
            for header in ('ath.h', 'dfs_pattern_detector.h', 'regd.h', 'spectral_common.h'):
                shutil.copyfile(ath_headers / header, module.parent / header)
            symvers.write_bytes(b''.join(line for line in core_symvers.splitlines(True) if b'/ath10k/' not in line))
        try:
            make(jobs, module_arg, 'modules')
            if install_dir:
                make(module_arg, *stage_args, 'INSTALL_MOD_DIR=updates/' + install_dir, 'modules_install')
        finally:
            if name == 'wifi':
                symvers.write_bytes(core_symvers)

    if args.dock_pd:
        dock = 'M=' + build_path + '/external/usb-host/dock-pd'
        make(jobs, dock, 'modules')
        make(dock, *stage_args, 'INSTALL_MOD_DIR=updates/mi6-usb-host', 'modules_install')

    modules = stage / 'lib/modules' / release
    for link in (modules / 'build', modules / 'source'):
        if link.is_symlink():
            link.unlink()
    subprocess.run(['depmod', '-b', str(stage), release], check=True)
    for name in ('ath10k_core', 'ath10k_snoc'):
        path = subprocess.check_output(['modinfo', '-b', str(stage), '-k', release, '-n', name], text=True).strip()
        if '/updates/mi6-wifi-reconnect-20261121/' not in path:
            raise RuntimeError(f'{name} is not selected from the R7 override: {path}')

    make('scripts/dtc/dtc')
    dts = (ROOT / 'platform/final-device-tree.dts').read_text()
    if args.dock_pd:
        dts += '\n' + (ROOT / 'platform/dock-pd.dtsi').read_text()
    (out / 'final-device-tree.dts').write_text(dts)
    run(build_path + '/scripts/dtc/dtc', '-q', '-I', 'dts', '-O', 'dtb', '-o',
        build_path + '/msm8998-xiaomi-sagit.dtb', build_path + '/final-device-tree.dts')
    shutil.copyfile(out / 'arch/arm64/boot/Image.gz', out / 'Image.gz')
    run(cross + 'objcopy', '--dump-section', '.notes=' + build_path + '/kernel.notes', build_path + '/vmlinux')
    ipa = out / 'external/ipa/ipa.ko'
    core_id = build_id(out / 'vmlinux')
    msm_id = build_id(out / 'drivers/gpu/drm/msm/msm.ko')
    runtime_overlay = out / 'runtime-overlay'
    shutil.copytree(ROOT / 'runtime', runtime_overlay, dirs_exist_ok=True)
    guard = runtime_overlay / 'usr/local/sbin/mi6-graphics-guard'
    text = guard.read_text()
    for name, value in (('KERNEL_ID', core_id), ('KERNEL_IDS', None), ('MSM_ID', msm_id)):
        assignment = f"{name} = '{value}'" if value else 'KERNEL_IDS = (KERNEL_ID,)'
        text, count = re.subn(r'^' + name + r' = .*$', assignment, text, flags=re.M)
        if count != 1:
            raise RuntimeError('Unexpected graphics guard template: ' + name)
    guard.write_text(text)
    result = {'kernel_release': release, 'compiler': run(cross + 'gcc', '--version', capture=True).stdout.splitlines()[0],
              'config_sha256': sha(out / '.config'), 'image_gz_sha256': sha(out / 'Image.gz'),
              'device_tree_sha256': sha(out / 'msm8998-xiaomi-sagit.dtb'),
              'module_symvers_sha256': sha(symvers), 'kernel_notes_sha256': sha(out / 'kernel.notes'),
              'kernel_build_id': core_id, 'msm_build_id': msm_id,
              'ipa_external_sha256': sha(ipa) if ipa.is_file() else None,
              'staged_modules': len([p for p in modules.rglob('*') if p.name.endswith(('.ko', '.ko.xz', '.ko.zst'))])}
    if args.dock_pd:
        result['dock_pd_module_sha256'] = sha(out / 'external/usb-host/dock-pd/mi6-dock-pd.ko')
    (out / 'BUILD_RESULT.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()

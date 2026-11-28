#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Pack a sagit Android boot v0 image from a built kernel and local initramfs."""
import argparse
import gzip
import hashlib
from pathlib import Path
import struct
from uuid import UUID

PAGE = 4096
BOOT_PARTITION_SIZE = 64 * 1024**2


def pad(data):
    return data + bytes((-len(data)) % PAGE)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=Path('out'))
    parser.add_argument('--initramfs', type=Path, required=True)
    parser.add_argument('--root-uuid', type=UUID, required=True, help='UUID of the target Ubuntu ext4 filesystem')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--console', action='store_true', help='Start Ubuntu in text mode without GDM')
    args = parser.parse_args()

    image = args.build / 'Image.gz'
    with gzip.open(image, 'rb') as stream:
        if stream.read(64)[56:60] != b'ARM\x64':
            parser.error('Image.gz is not an ARM64 kernel Image')
    dtb = (args.build / 'msm8998-xiaomi-sagit.dtb').read_bytes()
    if len(dtb) < 40 or struct.unpack_from('>II', dtb) != (0xd00dfeed, len(dtb)) or b'xiaomi,sagit\0' not in dtb:
        parser.error('Expected a Xiaomi Mi 6 (sagit) device tree')
    with gzip.open(args.initramfs, 'rb') as stream:
        if stream.read(6) not in (b'070701', b'070702'):
            parser.error('Generate a gzip cpio initramfs with COMPRESS=gzip')

    kernel = image.read_bytes() + dtb
    ramdisk = args.initramfs.read_bytes()
    header = bytearray(PAGE)
    header[:8] = b'ANDROID!'
    struct.pack_into('<10I', header, 8, len(kernel), 0x8000, len(ramdisk), 0x1000000,
                     0, 0xf00000, 0x100, PAGE, 0, 0)
    header[48:53] = b'sagit'
    command_line = (f'root=UUID={args.root_uuid} rw rootwait rootdelay=5 console=tty1 '
                    'clk_ignore_unused modprobe.blacklist=ipa loglevel=4')
    if args.console:
        command_line += ' systemd.unit=multi-user.target'
    cmd = command_line.encode('ascii')
    header[64:64 + len(cmd)] = cmd
    digest = hashlib.sha1()
    for section in (kernel, ramdisk, b''):
        digest.update(section)
        digest.update(struct.pack('<I', len(section)))
    header[576:596] = digest.digest()

    content = bytes(header) + pad(kernel) + pad(ramdisk)
    if len(content) > BOOT_PARTITION_SIZE:
        parser.error('boot image exceeds the sagit boot partition (64 MiB)')
    with args.output.open('xb') as output:
        output.write(content)
    print(hashlib.sha256(content).hexdigest(), args.output)


if __name__ == '__main__':
    main()

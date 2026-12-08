#!/usr/bin/env python3
"""Install the a71Pkg UEFI platform into the Mu-Silicium checkout.

Runs as a firmware preflight with UNIXNU_UEFI set. The package lives in this
repository so the platform stays reviewable next to the board data, and the
edits this board needs in the shared tree ride along as a patch so a fresh
checkout builds the same firmware.
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
# The assembled tree omits uefi/, so read the package from the device repository.
DEVICE = Path(os.environ.get('UNIXNU_DEVICE') or HERE)
UEFI = Path(os.environ['UNIXNU_UEFI'])
SOURCE = DEVICE / 'uefi' / 'Platforms' / 'Samsung' / 'a71Pkg'
TARGET = UEFI / 'Platforms' / 'Samsung' / 'a71Pkg'
CONFIG = DEVICE / 'uefi' / 'Resources' / 'Configs' / 'a71.toml'
PATCH = DEVICE / 'uefi' / 'patches' / 'handoff-and-seclog.patch'

if not (UEFI / 'Resources/Scripts/mkbootimg.py').is_file():
    sys.exit(f'{UEFI} is not a Mu-Silicium checkout')

shutil.copytree(SOURCE, TARGET, dirs_exist_ok=True)
shutil.copyfile(CONFIG, UEFI / 'Resources/Configs/a71.toml')
# Device prebuilt binaries (the A71's own UFSDxe; see its README).
BINARIES = DEVICE / 'uefi' / 'Binaries' / 'a71'
if BINARIES.is_dir():
    shutil.copytree(BINARIES, UEFI / 'Binaries' / 'a71', dirs_exist_ok=True)
print(f'a71Pkg -> {TARGET}')


def git_apply(*args):
    return subprocess.run(['git', 'apply', '-p1', *args], cwd=UEFI,
                          stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


# SEC has to publish the bootloader's x0 as the entry-argument HOB, and BootShim
# writes the sec_log marker. Both are shared-tree code, so they live in the patch
# rather than in the package copy.
if git_apply('--check', str(PATCH)).returncode == 0:
    if git_apply(str(PATCH)).returncode != 0:
        sys.exit(f'failed to apply {PATCH}')
    print(f'applied {PATCH.name}')
elif git_apply('--reverse', '--check', str(PATCH)).returncode == 0:
    print(f'{PATCH.name} already applied')
else:
    sys.exit(f'{PATCH} does not apply to {UEFI}; the checkout is not the expected revision')

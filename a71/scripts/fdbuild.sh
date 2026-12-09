#!/bin/bash
# Replicates UniXNU/scripts/unixnu/firmware.py build() for a71, minus UniXNU.
set -e
UEFI=/home/signalss/a71/uefi
EDK2=/home/signalss/a71/UniXNU/out/feeds/mu_basecore-8f10084c
WORK=/home/signalss/a71/tmp/work
CONF="$WORK/edk2-conf"
mkdir -p "$CONF"
for n in target tools_def build_rule; do
  [ -f "$CONF/$n.txt" ] || cp "$EDK2/BaseTools/Conf/$n.template" "$CONF/$n.txt"
done
if [ ! -f "$EDK2/BaseTools/Source/C/bin/GenFw" ]; then
  nice -n 10 make -C "$EDK2/BaseTools/Source/C" -j4 > "$WORK/basetools.log" 2>&1
fi
rm -f "$UEFI/BootShim/BootShim.elf" "$UEFI/BootShim/BootShim.bin"
make -C "$UEFI/BootShim" REQUIRES_KERNEL_HEADER=1 FD_BASE=0x9FC00000 FD_SIZE=0x300000
PACKAGES="$UEFI:$UEFI/Platforms/Samsung:$UEFI/Common/Mu:$UEFI/Common/Mu_OEM_Sample:$EDK2:$UEFI/Silicon/Qualcomm:$UEFI/Silicon/Silicium:/home/signalss/a71/UniXNU/package:/home/signalss/a71/UniXNU/drivers/DarwinBoot"
export WORKSPACE="$UEFI"
export EDK_TOOLS_PATH="$EDK2/BaseTools"
export CONF_PATH="$CONF"
export PACKAGES_PATH="$PACKAGES"
export PYTHON_COMMAND=python3
export PATH="$EDK2/BaseTools/BinWrappers/PosixLike:$EDK2/BaseTools/Source/C/bin:$PATH"
export CLANG_BIN=/home/signalss/a71/UniXNU/out/a71/ipados-17.7.11-21H461/a71/toolchain/
export SOURCE_DATE_EPOCH=$(git -C "$UEFI" log -1 --format=%ct)
cd "$UEFI"
nice -n 10 build -p Platforms/Samsung/a71Pkg/a71.dsc -a AARCH64 -b DEBUG -t CLANGPDB -n 4 \
  -D FD_BASE=0x9fc00000 -D FD_SIZE=0x300000 -D FD_BLOCKS=768 \
  -D DEVICE_MODEL=0 -D ENABLE_SECUREBOOT=0

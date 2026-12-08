#!/usr/bin/env bash
# The HakiOS chain as a UEFI starts it, without a phone.
#
#   scripts/shim-boot-test.sh [--shim FILE] [--payload FILE]
#
# HakiShim.efi is booted by a real aarch64 UEFI in QEMU's virt machine with
# EFI/HakiOS/haki.payload in the volume; the loader is not a file there, it is
# the payload's own first entry. What is held, in the serial log:
#
#   - the shim finds the volume and reads the whole payload
#   - the loader is taken from the payload, not read from the volume again
#   - the shim maps the loader PE by hand and calls its entry (gBS->LoadImage
#     of this loader never returns on the phone, see HakiShim.c)
#   - the loader says XNULOADER
#
# It does not hold the phone's own parts in place: the stock display driver,
# the UFS driver and the decompressing RAM disk are the phone's, not QEMU's.
# The loader is expected to stop after its banner (it has no A71 kernel here).
#
# Left out (exit 0, saying so) where qemu-system-aarch64 or an aarch64 UEFI
# firmware is not installed.
set -u

here=$(cd "$(dirname "$0")/.." && pwd)
uefi=${UNIXNU_UEFI:-$(cd "$here/../../uefi" && pwd)}
hakios=${HAKIOS_ROOT:-$(cd "$here/../hakios" && pwd)}
shim="$uefi/Build/a71Pkg/DEBUG_CLANGPDB/AARCH64/a71Pkg/Application/HakiShim/HakiShim/DEBUG/HakiShim.efi"
payload="$hakios/build/images/a71/a71.payload"

while [ $# -gt 0 ]; do
	case $1 in
	--shim)    shim=$2; shift 2 ;;
	--payload) payload=$2; shift 2 ;;
	*) echo "usage: $0 [--shim FILE] [--payload FILE]" >&2; exit 2 ;;
	esac
done

for file in "$shim" "$payload"; do
	[ -f "$file" ] || { echo "shim-boot-test: no $file" >&2; exit 2; }
done

# The emulator and the firmware the repository's QEMU tests use.
QEMU=${QEMU:-qemu-system-aarch64}
QEMU_CPU=${QEMU_CPU:-cortex-a76}
QEMU_GIC=${QEMU_GIC:-3}
QEMU_FIRMWARE=${QEMU_FIRMWARE:-}
QEMU_FIRMWARE_PLACES=${QEMU_FIRMWARE_PLACES:-/usr/share/AAVMF/AAVMF_CODE.fd /usr/share/qemu-efi-aarch64/QEMU_EFI.fd /usr/share/edk2/aarch64/QEMU_EFI.fd}
if [ -f "$hakios/build.config.qemu" ]; then
	HAKIOS=$hakios
	export HAKIOS
	# shellcheck source=/dev/null
	. "$hakios/build.config.qemu"
fi

firmware=
for candidate in $QEMU_FIRMWARE $QEMU_FIRMWARE_PLACES; do
	[ -f "$candidate" ] && firmware=$candidate && break
done
if ! command -v "$QEMU" > /dev/null || [ -z "$firmware" ]; then
	echo "shim-boot-test: no $QEMU or aarch64 UEFI firmware here: left out"
	exit 0
fi

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/esp/EFI/BOOT" "$work/esp/EFI/HakiOS"
cp "$shim" "$work/esp/EFI/BOOT/BOOTAA64.EFI"
cp "$payload" "$work/esp/EFI/HakiOS/haki.payload"
truncate -s 64M "$work/vars.fd"

timeout 90 "$QEMU" -M "virt,gic-version=$QEMU_GIC" -cpu "$QEMU_CPU" -m 4G \
	-drive if=pflash,format=raw,readonly=on,file="$firmware" \
	-drive if=pflash,format=raw,file="$work/vars.fd" \
	-drive file=fat:rw:"$work/esp",format=raw,if=virtio -device virtio-rng-pci \
	-display none -serial stdio -monitor none -no-reboot > "$work/boot.log" 2>&1

failed=0
check() {
	local what=$1
	shift
	if "$@"; then
		echo "ok   $what"
	else
		echo "FAIL $what"
		failed=1
	fi
}

check "the shim found the volume"      grep -aq "HAKISHIM: volume found" "$work/boot.log"
check "the whole payload was read"     grep -aq "HAKISHIM: payload: [0-9]* bytes" "$work/boot.log"
check "the loader came from the payload" grep -aq "HAKISHIM: loader: [0-9]* bytes in the payload" "$work/boot.log"
check "loader PE mapped by hand"       grep -aq "HAKISHIM: loader: icache flushed, calling entry" "$work/boot.log"
check "loader entry returned"          grep -aq "HAKISHIM: loader: entry returned" "$work/boot.log"
check "the loader said XNULOADER"      grep -aq "XNULOADER v3" "$work/boot.log"

if [ "$failed" -ne 0 ]; then
	echo "== the last of the shim's log"
	grep -aE "HAKISHIM|XNULOADER" "$work/boot.log" | tail -20
fi
[ "$failed" -eq 0 ] && echo "shim-boot-test: ok"
exit "$failed"

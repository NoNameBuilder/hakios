#!/usr/bin/env bash
# Build, flash and judge one UniXNU boot attempt on the A71.
#
#   scripts/boot-test.sh analyze     pull last_kmsg from recovery and judge it
#   scripts/boot-test.sh build       build firmware and boot image only
#   scripts/boot-test.sh flash       build, pack and write boot.img to the device
#   scripts/boot-test.sh cycle       flash, then wait for the device and analyze
#
# It never reboots the device: booting is the one manual step. The script only
# writes a freshly verified image, checks the readback, and waits for adb to
# come back before it reads the log.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
unixnu=${UNIXNU_ROOT:-$(cd "$here/../../UniXNU" && pwd)}
uefi=${UNIXNU_UEFI:-$(cd "$here/../../uefi" && pwd)}
boot_part=/dev/block/by-name/boot
part_bytes=$((64 * 1024 * 1024)) # SM-A715F boot partition
tmp_img=/tmp/boot-a71.img

cd "$here"  # verify.py payload resolves ../../hakios/... from the cwd

log() { printf '%s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

build() {
  log "== firmware"
  (cd "$unixnu" && ./unixnu build firmware payload --uefi "$uefi" -D "$here")
  "$here/scripts/keys-test.sh"
  python3 "$here/scripts/verify.py" fw --uefi "$uefi"
  python3 "$here/scripts/verify.py" payload
  python3 "$here/scripts/verify.py" sec \
    --efi "$(ls -1 "$uefi"/Build/a71Pkg/*/AARCH64/SiliciumPkg/Sec/Sec/DEBUG/Sec.efi | tail -1)"
  python3 "$here/scripts/verify.py" fd \
    --fd "$(ls -1 "$uefi"/Build/a71Pkg/*/FV/SILICIUM_UEFI.fd | tail -1)" \
    --fv "$(ls -1 "$uefi"/Build/a71Pkg/*/FV/FVMAIN.Fv | tail -1)"
  log "== boot image"
  (cd "$unixnu" && ./unixnu bootimg --uefi "$uefi" -D "$here")
  img=$(ls -1 "$unixnu"/out/a71/*/a71/boot/boot.img | tail -1)
  fd=$(ls -1 "$uefi"/Build/a71Pkg/*/FV/SILICIUM_UEFI.fd | tail -1)
  python3 "$here/scripts/verify.py" bootimg --image "$img" --fd "$fd"
  log "== image: $img ($(stat -c %s "$img") bytes)"
  sha256sum "$img"
}

device_serial=${A71_SERIAL:-RZ8N71R3BSA}

need_device() {
  adb get-state >/dev/null 2>&1 || die "no adb device; boot the phone into recovery"

  local serials count serial
  serials=$(adb devices | sed -n '2,$p' | awk '$2 == "device" || $2 == "recovery" { print $1 }')
  count=$(printf '%s\n' "$serials" | grep -c . || true)
  [ "$count" -eq 1 ] || die "$count devices on adb; connect only the A71 (expected $device_serial)"
  serial=$(printf '%s\n' "$serials" | head -1)
  [ "$serial" = "$device_serial" ] || die "adb device $serial is not the A71 ($device_serial)"

  # A serial number is not proof on its own: this refuses any handset whose
  # model or partition table does not match the board the image was built for.
  local model part
  model=$(adb shell getprop ro.product.device | tr -d '\r')
  [ "$model" = "a71" ] || die "ro.product.device is '$model', not a71; refusing to touch $serial"
  part=$(adb shell 'readlink -f /dev/block/by-name/boot' | tr -d '\r')
  case $part in
    */by-name/boot|/dev/block/sd*|/dev/block/mmcblk0p*) ;;
    *) die "boot partition resolves to '$part'; refusing to write it" ;;
  esac
  boot_part=$part
}

flash() {
  need_device
  img=$(ls -1 "$unixnu"/out/a71/*/a71/boot/boot.img | tail -1)
  size=$(stat -c %s "$img")
  [ "$size" -le "$part_bytes" ] || die "image $size exceeds boot partition $part_bytes"

  # The partition has to be at least as large as what is written, otherwise dd
  # would spill into whatever follows it on the disk. blockdev reports bytes;
  # the sysfs fallback reports 512-byte sectors, so scale it before comparing.
  local blocks
  blocks=$(adb shell "blockdev --getsize64 $boot_part 2>/dev/null || true" | tr -d '\r')
  case $blocks in
    ''|*[!0-9]*)
      blocks=$(adb shell "cat /sys/class/block/$(basename "$boot_part")/size 2>/dev/null || true" | tr -d '\r')
      case $blocks in
        ''|*[!0-9]*) die "cannot read the size of $boot_part" ;;
      esac
      blocks=$((blocks * 512))
      ;;
  esac
  [ "$blocks" -ge "$size" ] || die "$boot_part is $blocks bytes, image is $size"

  adb push "$img" "$tmp_img" >/dev/null
  adb shell "dd if=$tmp_img of=$boot_part bs=1M && sync"
  adb shell "rm -f $tmp_img"

  local readback local_md5
  # Read whole 4 KiB blocks off the partition, then cut to the image length
  # locally: the partition is 64 MiB and the image is shorter, so hashing the
  # raw partition would never match.
  readback=$(adb exec-out "dd if=$boot_part bs=4096 count=$(( (size + 4095) / 4096 )) 2>/dev/null" \
             | head -c "$size" | md5sum | cut -d' ' -f1)
  local_md5=$(md5sum "$img" | cut -d' ' -f1)
  [ "$readback" = "$local_md5" ] || die "readback $readback != image $local_md5"
  log "== flashed: $readback"

  adb shell 'rm -f /tmp/boot-a71.img' 2>/dev/null || true
}

analyze() {
  local dest="$here/artifacts/android/sec_log-$(date +%Y%m%d-%H%M%S).txt"
  mkdir -p "$here/artifacts/android"
  adb pull /proc/last_kmsg "$dest" >/dev/null
  log "== log: $dest"
  python3 "$here/scripts/verify.py" log "$dest"
  # The firmware and the shim tag every line, and the last one is where the
  # previous boot stopped: this is the whole point of the persistent log.
  log "== last firmware lines"
  grep -aE "^(UNIXNU|HAKISHIM):" "$dest" | tail -40 || true
}

wait_for_device() {
  log "== waiting for recovery (boot the phone now)"
  adb wait-for-device
}

case ${1:-cycle} in
  analyze) analyze ;;
  build)   build ;;
  flash)   build; flash ;;
  cycle)   build; flash; wait_for_device; analyze ;;
  *)       die "unknown command: $1 (analyze|build|flash|cycle)" ;;
esac

#!/bin/bash
# Host checks for A71KeysDxe: the decoder and the stock-firmware facts it relies on.
# No phone, no emulator.  Exit status is the verdict.
set -euo pipefail

here=$(cd "$(dirname "$0")/.." && pwd)
tmp="$here/../../tmp"
mkdir -p "$tmp"
bin="$tmp/a71-keys-test"
glue="$tmp/a71-keys-glue"
trap 'rm -f "$bin" "$glue"' EXIT

cc=${CC:-cc}
"$cc" -std=c11 -Wall -Wextra -Werror -O2 \
  -I "$here/tests/keys/shim" \
  -I "$here/uefi/Platforms/Samsung/a71Pkg/Drivers/A71KeysDxe" \
  "$here/uefi/Platforms/Samsung/a71Pkg/Drivers/A71KeysDxe/A71KeysCore.c" \
  "$here/tests/keys/shim/uefi_shim.c" \
  "$here/tests/keys/keys_test.c" \
  -o "$bin"

"$bin"

# The UEFI glue: timer type and period, installed protocol pair, PON retry and
# the failure paths.  A71KeysDxe.c is included by glue_test.c itself.
"$cc" -std=c11 -Wall -Wextra -Werror -O2 \
  -I "$here/tests/keys/glueshim" \
  -I "$here/uefi/Platforms/Samsung/a71Pkg/Drivers/A71KeysDxe" \
  "$here/uefi/Platforms/Samsung/a71Pkg/Drivers/A71KeysDxe/A71KeysCore.c" \
  "$here/tests/keys/glueshim/glue_shim.c" \
  "$here/tests/keys/glue_test.c" \
  -o "$glue"

"$glue"

uefi=${UNIXNU_UEFI:-"$here/../../uefi"}
efi="$uefi/Build/a71Pkg/DEBUG_CLANGPDB/AARCH64/a71Pkg/Drivers/A71KeysDxe/A71KeysDxe/DEBUG/A71KeysDxe.efi"
if [[ -f "$efi" ]]; then
  python3 "$here/scripts/check-stock-keys.py" --uefi "$uefi" --efi "$efi"
else
  python3 "$here/scripts/check-stock-keys.py" --uefi "$uefi"
fi

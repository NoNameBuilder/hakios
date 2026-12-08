# Samsung Galaxy A71 port

This puts Apple's iPadOS kernel on a Samsung Galaxy A71 phone. It lives in
the HakiOS repository (`devices` branch, `a71/`); this directory was folded
in from the retired `NoNameBuilder/UniXNU-a71` repository.

> [!WARNING]
> **Vibecoded.** AI agents wrote almost all of this. A person tested it on one phone.
> **Use at your own risk.** Flashing this can break or wipe your phone. The authors are not responsible for any damage or data loss. Back up your boot partition first and know how to put it back.

## Where it stands

- The boot parts build: firmware, HakiOS loader, kernel, boot image.
- The kernel starts and stops at "Waiting on IOMedia" — it runs, but has no root disk yet.
- The phone buttons (power, volume up, volume down) now work in the boot menu.
- Not done yet: screen, touch, Wi-Fi, sound and charging inside the new system.

Why iPadOS: the phone's chip has no pointer authentication, so it can only run the plain arm64 kernels. iPadOS 17 is the newest one that fits.

## What you need

- A Galaxy A71 (SM-A715F) with an unlocked bootloader.
- The main UniXNU checkout next to this folder (`../UniXNU`), the HakiOS checkout (`../hakios`), and the firmware tools (`../uefi`).
- Linux with `dtc`, `python3`, `clang`, `llvm-objcopy`.
- Once, from `../UniXNU`: `sudo scripts/linux/setup-toolchain.py /opt/unixnu-linux`

## Build and flash

```sh
# from ../../UniXNU (the packaging tool; the port's build entry is the helper below)
./unixnu build firmware --uefi ../../uefi -D ../hakios-devices/a71
./unixnu bootimg --uefi ../../uefi -D ../hakios-devices/a71
```

Or use the helper script in this repo:

```sh
scripts/boot-test.sh build    # build only, run checks
scripts/boot-test.sh flash    # build, write to the phone's boot partition, check the copy
scripts/boot-test.sh analyze  # read the phone's saved boot log and say how far it got
```

The script never reboots the phone. You do that yourself.

## Checks

```sh
scripts/keys-test.sh                   # phone buttons, tested on this computer
python3 scripts/verify.py fw --uefi ../uefi
python3 scripts/verify.py payload
```

## Folders

| Folder | What's in it |
| --- | --- |
| `uefi/Platforms/Samsung/a71Pkg/` | The firmware that runs first on the phone |
| `dts/`, `socs/sm7150/` | Describes the phone's hardware |
| `docs/hardware-baseline.md` | Where every address and value came from |
| `docs/verification.md` | Test results, honestly marked |

Full background: [the porting guide](https://unixnu.com/porting/).

# HakiOS on the Samsung Galaxy A71

This puts Apple's iPadOS kernel and Darwin user space on a Samsung Galaxy A71
phone. It is the `a71/` device package of the HakiOS repository
(`NoNameBuilder/hakios`, `devices` branch); this directory was folded in from the
retired `NoNameBuilder/UniXNU-a71` repository.

> [!WARNING]
> **Vibecoded.** AI agents wrote almost all of this. A person tested it on one phone.
> **Use at your own risk.** Flashing this can break or wipe your phone. The authors are not responsible for any damage or data loss. Back up your boot partition first and know how to put it back.

## Where it stands

- The boot parts build: firmware (stock A71 DXE drivers), HakiOS loader, kernel, boot image.
- The kernel boots with full-screen logs and the phone buttons work in the boot menu.
- A first RAM userland boot reached pid 1's check suites on the phone (photo log,
  2026-12-08): file, memory and device checks passed; it then stopped at the time
  check and a child `execve` returned EFAULT. A rebuilt image (busy-wait sleep,
  numeric errno, `wfe_mode=0`) is host-verified but **not yet flashed**.
- The final root is the `userdata` partition (its stock GPT name is kept; the loader and kernel
  recognise it by GUIDs and LBAs and publish it as canonical `darwin`) with Apple's iOS 16.5
  APFS images. Those images are verified on the host (sha256 in
  `docs/darwin-root.md`), the board file names the partition with a write gate
  past all three images, and a Boot+small RAM disk for the flash path is built
  and verified on the host. **Nothing has been written to the phone's flash yet.**
- Not done yet: screen refresh inside Darwin, touch, Wi-Fi, sound and charging
  in the new system. Each needs hardware runs; see `docs/bringup.md` for
  what is proven, by host checks or on the phone, and what is not.

Why iPadOS: the phone's chip has no pointer authentication, so it can only run the plain arm64 kernels. iPadOS 17 is the newest one that fits.

## What you need

- A Galaxy A71 (SM-A715F) with an unlocked bootloader.
- The HakiOS checkout next to this folder (`../hakios`), the packaging-tool
  checkout next to this folder as well (on disk at `../UniXNU`; the build entry
  is its `unixnu` command), and the firmware tools (`../uefi`).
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
| `docs/darwin-root.md` | The iOS 16.5 images, partition layout and write procedure |
| `docs/bringup.md` | Bring-up status and test results, honestly marked |

The loader and kernel sources live in the main HakiOS checkout (`../hakios`);
this repository carries only the A71 device package.

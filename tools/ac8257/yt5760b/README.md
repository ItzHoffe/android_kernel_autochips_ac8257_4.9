# YT5760B kernel bring-up

The local fork targets the XYAuto YT5760B 2 GB / 32 GB, 1280×720 LVDS variant
using the maintained LibreHU 4.9 branch. The first target retains the installed
1.80.3 ARM32 kernel ABI and Android vendor stack as the reference.

Run the configuration audit from Linux with a complete checkout:

```sh
python3 tools/ac8257/yt5760b/check_config.py \
  --source . --stock-config /path/to/installed-boot.config --output /path/to/audit
```

The input is the config extracted from the installed package's zImage.
The tool runs `olddefconfig` in a fresh directory, records every resolved
change, and exits 2 when a tracked board option drops out. A successful audit
only establishes configuration compatibility for those options.
The first candidate disables upstream KernelSU to keep the root implementation
outside this kernel compatibility check.

## What the unit needs

- The installed package uses an ARM32 zImage and Android version 1 boot
  header, with an appended DTB and a separate DTBO. Derive a board description
  from the installed pair. The generic demo reference uses different memory
  and board data.
- The running unit binds Goodix `gt9xx`, `lcm_transfer_ic`, and `adau1701`.
  Confirm that the matching display and touch paths build and that their
  platform data matches the stock configuration. The source change that retries
  touch probe after a failed boot probe does not establish a fix for a panel
  which stops responding after its driver has bound.
- Stock Wi-Fi, Bluetooth, GPS and FM use a set of ARMv7 vendor modules with
  symbol versioning. Resolve the matching drivers or module ABI before packaging.
  ARM64 needs replacement ARM64 modules and a matching board baseline.
- Compare the kernel image format and recovery verification against the device's
  stock recovery. Keep the tested scope to recovery first, with an exact stock
  image and verified recovery-only scatter available for rollback.

The fork contains upstream source and bring-up tools. The backup, extracted
stock config and device trees, vendor binaries, and live device reports stay in
the private workspace. This stage does not produce an installable image.

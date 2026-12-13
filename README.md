# LibreHU Linux 4.19 for the XYAuto YT5760B

This branch ports the LibreHU Linux **4.19.325** ARM64 kernel to the **XYAuto YT5760B** head unit with the AutoChips AC8257 SoC. The V7 Android build runs stock XYAuto Android 9 with its 32-bit vendor userspace. Board revisions can use different displays, touch controllers, and audio hardware. The test results below apply to the YT5760B with a Goodix touchscreen and ADAU1701 DSP used for this port.

The [original LibreHU Jancar UJC201 README](https://github.com/LibreHU/android_kernel_autochips_ac8257_4.9/blob/75f5ab4e2f864e662a181687f82c9a71e3d87b48/README.md) documents the upstream hardware and firmware.

## Tested on the YT5760B

| Area | Result |
| --- | --- |
| Android boot | Stock XYAuto reached Home with the V7 ARM64 kernel. The live VINTF compatibility check passed. |
| Display and recovery | The display and touchscreen worked in a separate ARM64 TWRP 3.7.1 test build. The color chart rendered green and magenta correctly, and the brightness slider adjusted in the expected direction. |
| Media audio | Local media played through the ADAU1701 DSP. Android mute silenced it while playback continued, and unmute restored the previous volume. |
| Background DSP startup | The DSP programmed its profile while Android started. In one comparison, boot animation ended at 39.6 seconds with the wake fix versus 62.9 seconds before background initialization. |
| ACC sleep and wake | The PMIC interrupt woke the same kernel boot from deep sleep. Media was audible after wake without a manual mute or volume change. |
| Startup fixes | `/proc/bootprof` recorded startup events, the watchdog trigger used level-low, and the IRQ 189 conflict stopped while DualARM retained the interrupt. |
| Vendor init fixes | The FPSGO module-load error and the unsupported `lz4k` write disappeared after updating the two stock vendor init files. `lz4` swap remained active. |

## Startup and ACC OFF timings

The saved stock XYAuto 1.80.3 boot completed in **20.2 seconds**. The V7 DSP wake build at `43846d66d` completed in **39.7 seconds**. Both measurements run from Linux kernel start to Android setting `sys.boot_completed=1`.

| Phase | Stock | V7 |
| --- | ---: | ---: |
| Device discovery (`ueventd`) | 0.6 s | 4.1 s |
| Filesystem checks and mounting (`mount_all`) | 0.5 s | 3.7 s |
| Mount finished to Zygote start | 1.0 s | 5.1 s |
| Zygote start to Android boot complete | 13.8 s | 21.0 s |

Both boots checked the same seven partitions. V7 reported a clean userdata filesystem and negotiated HS400 eMMC. V7's boot header adds `initcall_debug=1` and `loglevel=8`, and the saved trace includes 921 initcall completion messages. A boot-only test image removes those two options while keeping the same kernel, ramdisk and device tree. Its startup timings still need to be measured on the unit.

On **ACC OFF**, stock Android completed its modem power-off request in **0.33–0.35 seconds**. During one V7 cycle, the modem accepted `AT+EPOF` in **0.14 seconds**, while Android hit its radio wakelock timeout about **60.6 seconds** after requesting shutdown. Just before the request, LibreHU Service's incoming-call helper registered over the stock MediaTek radio callbacks. The helper discards solicited responses, leaving four Android requests pending. This is separate from the verified ACC wake fix above.

The pending ACC OFF test turns **Let incoming calls ring** off in **LibreHU Service → Phone → 4G modem (MediaTek)** on stock XYAuto, then reboots once so the stock phone framework registers fresh callbacks. The test should confirm that `EVENT_MODEM_POWER_OFF_DONE` returns promptly and, on units with a SIM, check that incoming calls still ring through stock telephony. Restore the original switch position to roll back.

## Building the kernel

The successful Android builds used Linux or WSL with Android Clang r416183b, the AArch64 Android GCC 4.9 cross-toolchain, GNU Make, and the usual kernel build utilities. Run the commands from the repository root in Bash. Set `YT5760B_ANDROID_CONFIG` to an existing full V7 Android kernel configuration, `CLANG` to the Clang executable, and `CROSS_COMPILE` to the cross-toolchain prefix ending in `aarch64-linux-android-`.

```bash
: "${YT5760B_ANDROID_CONFIG:?Set the path to the full V7 Android kernel configuration}"
: "${CLANG:?Set the path to the Clang executable}"
: "${CROSS_COMPILE:?Set the AArch64 Android cross-toolchain prefix}"

out="$PWD/out-yt5760b"
mkdir -p "$out"

KCONFIG_CONFIG="$out/.config" scripts/kconfig/merge_config.sh -m -O "$out" \
  "$YT5760B_ANDROID_CONFIG" \
  arch/arm64/configs/yt5760b_fcm4.fragment \
  arch/arm64/configs/yt5760b_bootprof.fragment

scripts/config --file "$out/.config" -e LIBREHU_CONN_MODULES

args=(
  O="$out" ARCH=arm64 CC="$CLANG" CROSS_COMPILE="$CROSS_COMPILE"
  CLANG_TRIPLE=aarch64-linux-gnu- ATC_FASTDISP_VERSION=2.0
  ATC_DISABLE_BATTERY_CHARGER=yes
)
make "${args[@]}" olddefconfig
make "${args[@]}" -j"$(nproc)" Image.gz modules
```

The compressed kernel is written to `out-yt5760b/arch/arm64/boot/Image.gz`. The two Android fragments add the compatibility, ACC wake, and Bootprof options to the full V7 Android configuration. The [YT5760B recovery defconfig](arch/arm64/configs/yt5760b_recovery_defconfig) is for recovery builds.

## Packaging and testing

- Use the stock-derived YT5760B device tree and the ramdisk for your firmware version. Apply the [IRQ 83 patch](scripts/dtc/yt5760b-irq83.sh), then the [IRQ 189 patch](scripts/dtc/yt5760b-irq189.sh) to the starting device tree before packing the Android boot image. Both scripts check the input before changing it.
- Match the kernel release and imported symbol CRCs for the six vendor connectivity modules. Boot image packaging also requires the matching stock Android ramdisk and panel configuration. The tested ADAU1701 setup uses the `yt5760b-adau1701.bin` firmware profile.
- The [FPSGO](scripts/yt5760b/fpsgo-init.py) and [zram](scripts/yt5760b/zram-init.py) helpers produce separate vendor init file updates and check the original file hashes. Apply them only to the matching firmware.
- Check the boot partition size on your unit. The tested unit has a 10 MiB boot partition. Keep verified backups of the installed boot image and any vendor files you plan to change. Validate the candidate and rollback hashes before installation. The reported tests kept `vbmeta` and `/data` intact.

## Open items

- **Startup performance.** Test the boot image with verbose logging reduced and compare device discovery, filesystem checks and mounting, and total boot time with the current V7 build.
- **Modem shutdown on ACC OFF.** On stock XYAuto with V7, test with LibreHU Service's incoming-call helper disabled. Check that Android receives `EVENT_MODEM_POWER_OFF_DONE` promptly and that stock incoming calls still ring on units with a SIM. See [Startup and ACC OFF timings](#startup-and-acc-off-timings) for both tests.
- **Display haze after ACC ON.** A dropdown reboot restores a clear picture. The saved stock trace shows GPIO 153 and 171 steps absent from V7's panel resume sequence. Validate the stock-derived sequence on the `yt5760b-4.19.325-panel-acc-test` branch through a short ACC cycle and a wake from deep sleep.
- **Goodix touch on ACC wake.** The short-cycle and full-sleep checks for the dedicated touch wake branch are still pending. The controller at I²C address `0x5d` has logged timeouts around ACC OFF.
- **PMIC restart.** The factory-style restart fix still needs a normal XYAuto reboot test.
- **ZLink.** Accessory setup still reports I²C timeouts on bus 2. Wireless Android Auto remains under investigation.
- **Reverse camera.** DualARM initialized and kept IRQ 189 during the test. The test unit has no reverse camera fitted, so live video remains unverified.

## License

See [COPYING](COPYING) and the license notices in the source files.

# XYAuto YT5760B Linux 5.15 port

This branch carries the three diagnostic recovery patches on the Android common kernel. The recovery container was checked offline. Hardware boot is unverified.

Upstream commit: `6d0e18b8974231aa59b05f2cb859bec3c0982c5a` in [Android common kernel](https://android.googlesource.com/kernel/common).

In a checkout at that exact commit, apply the patches with `git am /path/to/this/branch/patches/*.patch`.

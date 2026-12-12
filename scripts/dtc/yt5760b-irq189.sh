#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Patch the stock-derived DTB appended to the YT5760B Android boot kernel.
# Use with the YT5760B V7 config that disables CONFIG_MICROTRUST_TEE_SUPPORT.
set -eu
if [ "$#" -ne 2 ]; then
    printf 'Usage: %s <input.dtb> <output.dtb>\n' "$0" >&2
    exit 2
fi
[ "$(fdtget -t s "$1" /utos compatible)" = 'microtrust,utos' ]
[ "$(fdtget -t x "$1" /utos interrupts)" = '0 bc 1 0 bd 1' ]
[ "$(fdtget -t x "$1" /dualarm interrupts)" = '0 bd 8 0 be 8 0 bf 8 0 c0 8' ]
output=$(mktemp "${2}.XXXXXX")
trap 'rm -f -- "$output"' EXIT
cp -- "$1" "$output"
fdtput -t s "$output" /utos status disabled
[ "$(fdtget -t s "$output" /utos status)" = disabled ]
mv -- "$output" "$2"

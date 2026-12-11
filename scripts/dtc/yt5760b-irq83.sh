#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Patch the stock-derived DTB appended to the YT5760B boot kernel.
# Linux IRQ 181 maps to SYSIRQ 83 and GIC INTID 115 on the tested unit.
# The controller reported level sensitivity and active-low polarity.
set -eu

if [ "$#" -ne 2 ]; then
	printf 'Usage: %s <input.dtb> <output.dtb>\n' "$0" >&2
	exit 2
fi

node=/toprgu@10007000
if [ "$(fdtget -t x "$1" "$node" interrupts)" != '0 53 0' ]; then
	printf 'Unexpected TOPRGU interrupt specifier in %s\n' "$1" >&2
	exit 1
fi

output=$(mktemp "${2}.XXXXXX")
trap 'rm -f -- "$output"' EXIT
cp -- "$1" "$output"
fdtput -t x "$output" "$node" interrupts 0 53 8
[ "$(fdtget -t x "$output" "$node" interrupts)" = '0 53 8' ]
mv -- "$output" "$2"

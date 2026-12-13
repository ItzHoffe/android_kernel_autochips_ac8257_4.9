#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Add the stock panel wake GPIOs to the tested YT5760B Android boot DTB.
set -eu

if [ "$#" -ne 2 ]; then
    printf 'Usage: %s <input.dtb> <output.dtb>\n' "$0" >&2
    exit 2
fi

fb=/mtkfb@0
pinctrl=/pinctrl@1000b000
hold=xyauto,backlight-hold-gpios
pulse=xyauto,panel-pulse-gpios

[ "$(fdtget -t s "$1" "$fb" compatible)" = mediatek,mtkfb ]
[ "$(fdtget -t s "$1" "$pinctrl" compatible)" = mediatek,ac8257-pinctrl ]
[ "$(fdtget -t x "$1" "$pinctrl" '#gpio-cells')" = 2 ]
controller=$(fdtget -t x "$1" "$pinctrl" phandle)
for property in "$hold" "$pulse"; do
    if fdtget "$1" "$fb" "$property" >/dev/null 2>&1; then
        printf 'DTB already defines %s\n' "$property" >&2
        exit 1
    fi
done

output=$(mktemp "${2}.XXXXXX")
trap 'rm -f -- "$output"' EXIT
cp -- "$1" "$output"
fdtput -t x "$output" "$fb" "$hold" "$controller" 99 0
fdtput -t x "$output" "$fb" "$pulse" "$controller" ab 0
[ "$(fdtget -t x "$output" "$fb" "$hold")" = "$controller 99 0" ]
[ "$(fdtget -t x "$output" "$fb" "$pulse")" = "$controller ab 0" ]
mv -- "$output" "$2"

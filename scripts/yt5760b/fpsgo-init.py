#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Remove a single incompatible XYAuto init command. Usage: script input.rc output.rc."""

import argparse
import hashlib
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("target", type=Path)
args = parser.parse_args()

original = args.source.read_bytes()
if hashlib.sha256(original).hexdigest() != "a87d9abead042ce95f916add4f43a69b4f2a0b70fa9feab3c1ac1304db270988":
    parser.error("unexpected YT5760B V7 init file")
command = b'insmod /vendor/lib/modules/fpsgo.ko'
lines = original.splitlines(keepends=True)
if sum(line.strip() == command for line in lines) != 1:
    parser.error("expected exactly one matching init command")
with args.target.open("xb") as result:
    result.write(b"".join(line for line in lines if line.strip() != command))

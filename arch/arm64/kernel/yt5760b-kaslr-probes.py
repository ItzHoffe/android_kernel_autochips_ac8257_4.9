"""Insert stackless probes only into the validated Clang 12 V4 prologue."""
import sys
from pathlib import Path

# (original instruction, marker emitted after it)
sequence = [
    ("sub sp, sp, #96", 35),
    ("stp x29, x30, [sp, #16]", 36),
    ("str x25, [sp, #32]", 37),
    ("stp x24, x23, [sp, #48]", 38),
    ("stp x22, x21, [sp, #64]", 39),
    ("stp x20, x19, [sp, #80]", 40),
    ("add x29, sp, #16", 41),
    ("mrs x23, TPIDR_EL0", 42),
    ("ldr x8, [x23, #40]", 43),
    ("mov x20, x0", None),
    ("mov w0, #3", None),
    ("str x8, [sp, #8]", 44),
    ("str wzr, [sp, #4]", 45),
    ("bl yt5760b_record_c_stage", 46),
]

def marker(stage):
    # x7 is dead across this single-argument function's verified prologue.
    # The writer preserves x0-x8 and SP and only clobbers NZCV and x9-x17.
    return f"\tmov x7, x30\n\tmov w9, #{stage}\n\tbl yt5760b_record_stage\n\tmov x30, x7\n"

lines = Path(sys.argv[1]).read_text().splitlines(keepends=True)
output = []
active = False
position = 0
for line in lines:
    code = " ".join(line.partition("//")[0].split())
    if code == "kaslr_early_init:":
        if active:
            raise SystemExit("duplicate kaslr_early_init")
        active = True
    if (active and position < len(sequence) and code
            and not code.startswith(".") and not code.endswith(":")):
        expected, stage = sequence[position]
        if code != expected:
            raise SystemExit(f"unexpected prologue: {code!r}, expected {expected!r}")
        if position == 0:
            output.append(marker(34))
        output.append(line)
        if stage:
            output.append(marker(stage))
        position += 1
    else:
        output.append(line)
if position != len(sequence):
    raise SystemExit("incomplete kaslr_early_init prologue")
Path(sys.argv[2]).write_text("".join(output))

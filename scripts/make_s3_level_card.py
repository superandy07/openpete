#!/usr/bin/env python3
"""Builds a Spyro 3 memory card whose save loads into a chosen level.

The base is a card holding the save file BASCUS-94467SPY3_1 (default
games/spyro-3/cards/molten-crater.mcr, the card the card-save capture
leaves with its level set to 13). The save record sits at file offset
0x280 (the title's 0x900-byte read from offset 0x280,
games/spyro-3/oracle-card-load.conf); the layout is the decomp's
include/memcard.h:

  +0x005  currentLevel, the level the title's continue enters
          (func_title_80078EAC stores it; func_title_8007566C calls
          WarpToLevel(0, currentLevel) when it is nonzero)
  +0x8FC  u32 byte sum of +0x000..+0x8FB

The tool sets +0x005 to the level, rewrites the checksum, writes the card,
reads it back and refuses it unless the level byte and the checksum hold.
--level takes a level name or number of the --skip-to-level table, read
from the binary (--bin). The base's own checksum must hold.

Usage:
  scripts/make_s3_level_card.py --level molten_crater --out OUT
  scripts/make_s3_level_card.py --base CARD --level 25 --out OUT
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "lib"))
from hostenv import sandbox  # noqa: E402
import level_table  # noqa: E402

# The only launch is level_table.levels: headless, one VBL, to list the
# table (input-lock-guard: no-launch; xvfb-guard: no-launch).
os.environ["OPENPETE_VIBRATION"] = "0"

FILE_NAME = b"BASCUS-94467SPY3_1"
BLOCK = 0x2000
RECORD = 0x280
LEVEL = 0x005
CHECKSUM = 0x8FC


def record_offset(card):
    """Returns the card offset of the save record, or None when no block holds the save file."""
    for b in range(1, 16):
        d = card[0x80 * b:0x80 * b + 0x80]
        if d[0] == 0x51 and d[10:10 + len(FILE_NAME)] == FILE_NAME:
            return BLOCK * b + RECORD
    return None


def checksum(card, r):
    """Returns (stored, computed) checksums of the record at r."""
    return (int.from_bytes(card[r + CHECKSUM:r + CHECKSUM + 4], "little"),
            sum(card[r:r + CHECKSUM]) & 0xFFFFFFFF)


def verify(card, level):
    """Returns None when the record holds LEVEL and a checksum equal to its byte sum, else the reason."""
    r = record_offset(card)
    if r is None:
        return f"no {FILE_NAME.decode()} file"
    stored, computed = checksum(card, r)
    if card[r + LEVEL] != level:
        return f"level byte {card[r + LEVEL]} != {level}"
    if stored != computed:
        return f"checksum 0x{stored:X} != byte sum 0x{computed:X}"
    return None


def edit(card, level):
    """Returns CARD with the record's level set and its checksum rewritten; exits on a bad base."""
    r = record_offset(card)
    if r is None:
        sys.exit(f"no {FILE_NAME.decode()} file on the base card")
    stored, computed = checksum(card, r)
    if stored != computed:
        sys.exit(f"base card checksum 0x{stored:X} != byte sum 0x{computed:X}")
    b = bytearray(card)
    b[r + LEVEL] = level
    b[r + CHECKSUM:r + CHECKSUM + 4] = checksum(b, r)[1].to_bytes(4, "little")
    return bytes(b)


def main():
    """Parses the arguments, edits the base card and writes the verified card."""
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", required=True)
    ap.add_argument("--base", default="games/spyro-3/cards/molten-crater.mcr")
    ap.add_argument("--bin", default="build/linux-release/openpete",
                    help="openpete binary that lists the level table")
    ap.add_argument("--disc", default="games/spyro-3/spyro-3/build/SCUS-94467.cue")
    ap.add_argument("--level", required=True, help="level name or number of the --skip-to-level table")
    args = ap.parse_args()
    sandbox()
    try:
        name, number = level_table.resolve(level_table.levels(args.bin, "spyro-3", args.disc), args.level)
    except (KeyError, RuntimeError) as e:
        sys.exit(str(e))
    with open(args.base, "rb") as f:
        card = f.read()
    with open(args.out, "wb") as f:
        f.write(edit(card, number))
    with open(args.out, "rb") as f:
        why = verify(f.read(), number)
    if why:
        os.remove(args.out)
        sys.exit(f"{args.out}: refused: {why}")
    print(f"{args.out}: {len(card)} bytes, level {name} ({number}), checksum verified")


if __name__ == "__main__":
    main()

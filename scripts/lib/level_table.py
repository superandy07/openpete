"""A game's level table, read from the openpete binary.

The table is the one --skip-to-level resolves against (games/<game>/
skip_to_level.c): an unknown name makes the binary print every row as
"  <name>  (<number>)" and exit, the listing
tests/harness/soak_random_input.sh reads for --levels=all.
"""
import os
import re
import subprocess

from hostenv import sandbox_run_root

ROW = re.compile(r"^ +([a-z0-9_]+) +\(([0-9]+)\)$")
DISCS = {
    "spyro-1": "games/spyro-1/spyro-1/build/SCUS-94228.cue",
    "spyro-2": "games/spyro-2/spyro-2/build/SCUS-94425.cue",
    "spyro-3": "games/spyro-3/spyro-3/build/SCUS-94467.cue",
}


def levels(binary, game, disc=None):
    """Returns {name: number} in the binary's table order; raises RuntimeError on an empty listing."""
    env = dict(os.environ, OPENPETE_VIBRATION="0", OPENPETE_SANDBOX=sandbox_run_root())
    r = subprocess.run([binary, "--game", game, "--headless", "--no-config",
                        "--disc", disc or DISCS[game], "--skip-to-level", "level_table_listing",
                        "--frame-limit", "1"], env=env, stdin=subprocess.DEVNULL,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    rows = {m.group(1): int(m.group(2)) for m in map(ROW.match, r.stdout.splitlines()) if m}
    if not rows:
        raise RuntimeError(f"{binary} printed no level table for {game}")
    return rows


def resolve(table, arg):
    """Returns (name, number) for a level name or number in table; raises KeyError otherwise."""
    if arg in table:
        return arg, table[arg]
    if arg.isdigit():
        for name, number in table.items():
            if number == int(arg):
                return name, number
    raise KeyError(f"level {arg!r} is not in the table ({', '.join(table)})")

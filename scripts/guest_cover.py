#!/usr/bin/env python3
"""Union OPENPETE_GUEST_COVER run files and report reached and unreached guest functions.

Each run file (games/common/guest_cover.h) lists the (resident overlay,
guest address, entry count) keys one run entered. The function population
is read from the generated C of the game: games/<game>/generated/
PSX.EXE_full.c for the main executable and <name>/<name>.bin_full.c for each
overlay the generated overlay table names, one function per
`/* Address: 0x..., Size: N bytes` comment. A key whose address is a
main-executable function counts for the main executable whatever overlay
was resident; any other key counts for the overlay it names. A key that
matches no function of its unit is reported as unmatched: a tracker that
named the wrong overlay, or an entry the population lacks.

Names and source files come from games/<game>/manifest/symbols.toml (the
decomp link map); a function the decomp does not name keeps its address.

The recompiler decodes every word its control-flow walk reaches, so the
generated C also defines "functions" that are data: an overlay header, a
rodata or data section, and the tail of the last function of a unit, which
the walk extends past the end of the code into the data after it. The
decomp's linker map (games/<game>/<game>/build/psx.map) says which bytes are
code: the `.text` input sections of each unit's output section (`.<unit>`,
or `.<unit>_ovl`). A function whose entry lies outside every `.text` range
of its unit is excluded from the population and counted in the excluded
bin by the input section holding it (`.data`, `.rodata`, or `header/fill`
for bytes in no input section); a kept function's instructions are clipped
to the end of the contiguous `.text` run holding its entry, the clipped
tail counted in the excluded bin as `tail`. A reached excluded entry is
reported, since it means the map and the run disagree. A unit with no map
section is kept whole and named.

A function's instructions stop at its last word the generated C does not
record as 0x00000000, plus the word after it (the delay slot of a closing
`jr`); the zero words past that are alignment padding the walk decoded as
nops, and are counted in the excluded bin as `zero padding`. A zero word
before that point is a nop the code executes and counts.

Usage:
  guest_cover.py report --game spyro-2 [--top 20] [--repo .] RUN.cov...
  guest_cover.py report --game spyro-2 --runs-dir DIR      (every *.cov under DIR)

Exit 0 on a report; 3 when a run file holds no key (a vacuous run, named on
stderr); 2 on a malformed file or a missing generated tree.
"""
import argparse
import bisect
import collections
import glob
import os
import re
import sys

ADDR_RE = re.compile(r"/\* Address: 0x([0-9A-Fa-f]+), Size: (\d+) bytes")
ZERO_RE = re.compile(r"/\* 0x([0-9A-Fa-f]{8}): 0x00000000 \*/\s*$")
TABLE_RE = re.compile(r'\{\s*(\d+),\s*"([^"]+)",\s*psx_dispatch_')
MAIN = "main"
PSYQ_SRC = "asm/psyq.s"


def read_population(path):
    """Read one generated C file's functions and zero words.

    @return ({addr: size_bytes} for every function the file defines, the set
            of addresses whose word the file records as 0x00000000).
    """
    funcs, zeros = {}, set()
    with open(path, errors="replace") as f:
        for line in f:
            m = ADDR_RE.search(line)
            if m:
                funcs[int(m.group(1), 16)] = int(m.group(2))
                continue
            m = ZERO_RE.search(line)
            if m:
                zeros.add(int(m.group(1), 16))
    return funcs, zeros


def trim_zero_tail(addr, size, zeros):
    """Return size cut before the zero words that follow the function's last non-zero word and its delay slot."""
    end = addr + size
    while end - 8 >= addr and end - 4 in zeros and end - 8 in zeros:
        end -= 4
    return end - addr


def read_units(repo, game):
    """Return ({unit: {addr: size}}, {unit: zero-word addresses}) for the main executable and every overlay in the overlay table."""
    gen = os.path.join(repo, "games", game, "generated")
    main_c = os.path.join(gen, "PSX.EXE_full.c")
    if not os.path.isfile(main_c):
        sys.exit(f"guest_cover: no {main_c}")
    units, zeros = {}, {}
    units[MAIN], zeros[MAIN] = read_population(main_c)
    with open(os.path.join(gen, "spyro_overlay_table.c")) as f:
        names = [m.group(2) for m in TABLE_RE.finditer(f.read())]
    for name in names:
        p = os.path.join(gen, name, f"{name}.bin_full.c")
        if os.path.isfile(p):
            units[name], zeros[name] = read_population(p)
    return units, zeros


def read_text_map(repo, game):
    """Return {section: [(lo, hi, kind)]} for the input sections of each output section of the decomp's psx.map, or None without one."""
    path = os.path.join(repo, "games", game, game, "build", "psx.map")
    if not os.path.isfile(path):
        return None
    with open(path, errors="replace") as f:
        lines = f.read().split("\n")
    out = collections.defaultdict(list)
    cur = None
    i = 0
    while i < len(lines):
        line = lines[i]
        # ld wraps a long section name: the address and size follow on the next line.
        if re.match(r"^ ?\.[\w.]+\s*$", line) and i + 1 < len(lines) \
                and re.match(r"^\s+0x[0-9a-fA-F]+\s+0x", lines[i + 1]):
            line = line.rstrip() + " " + lines[i + 1].strip()
            i += 1
        i += 1
        m = re.match(r"^\.(\w+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)", line)
        if m:
            cur = m.group(1)
            continue
        m = re.match(r"^ (\.[\w.]+)\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+\S", line)
        if m and cur:
            lo, size = int(m.group(2), 16), int(m.group(3), 16)
            if size and lo:
                out[cur].append((lo, lo + size, m.group(1)))
    return out


def classify(units, sections, zeros):
    """Split each unit's population into code and excluded data by the map's `.text` ranges.

    Returns (code, excluded, unmapped): code is {unit: {addr: size clipped to
    its .text run, then cut before its zero padding}}; excluded is {unit:
    {kind: [funcs, insns]}} with kind the holding input section, `header/fill`,
    `tail` for clipped bytes, or `zero padding`; unmapped lists the units the
    map has no section for, kept whole apart from their zero padding.
    """
    code, excluded, unmapped = {}, collections.defaultdict(lambda: collections.defaultdict(lambda: [0, 0])), []
    for unit, pop in _classify_text(units, sections, excluded, unmapped).items():
        kept = {}
        for addr, size in pop.items():
            kept[addr] = trim_zero_tail(addr, size, zeros.get(unit, ()))
            excluded[unit]["zero padding"][1] += (size - kept[addr]) // 4
        code[unit] = kept
    return code, excluded, unmapped


def _classify_text(units, sections, excluded, unmapped):
    """Return {unit: {addr: size clipped to its .text run}}, adding data entries and clipped tails to excluded."""
    code = {}
    for unit, pop in units.items():
        ranges = None
        if sections is not None:
            for name in (unit, unit + "_ovl"):
                if name in sections:
                    ranges = sorted(sections[name])
                    break
        if ranges is None:
            code[unit] = dict(pop)
            unmapped.append(unit)
            continue
        runs = []
        for lo, hi, kind in ranges:
            if kind != ".text":
                continue
            if runs and lo <= runs[-1][1]:
                runs[-1][1] = max(runs[-1][1], hi)
            else:
                runs.append([lo, hi])
        starts = [r[0] for r in runs]
        kept = {}
        for addr, size in pop.items():
            j = bisect.bisect_right(starts, addr) - 1
            if j >= 0 and addr < runs[j][1]:
                clipped = min(size, runs[j][1] - addr)
                kept[addr] = clipped
                if clipped < size:
                    excluded[unit]["tail"][1] += (size - clipped) // 4
                continue
            kind = next((k for lo, hi, k in ranges if lo <= addr < hi), "header/fill")
            excluded[unit][kind][0] += 1
            excluded[unit][kind][1] += size // 4
        code[unit] = kept
    return code


def read_symbols(repo, game):
    """Return {(unit, addr): (name, source_file)} from the game's symbols.toml."""
    path = os.path.join(repo, "games", game, "manifest", "symbols.toml")
    out = {}
    if not os.path.isfile(path):
        return out
    rec = {}

    def flush():
        if "addr" not in rec:
            return
        src = rec.get("source_file", "")
        m = re.search(r"overlays/([^/]+)/", src)
        unit = m.group(1) if m else MAIN
        name = rec.get("name", "").replace(".NON_MATCHING", "")
        key = (unit, rec["addr"])
        prev = out.get(key)
        # A decomp name beats a func_<addr> placeholder.
        if prev is None or (prev[0].startswith("func_") and not name.startswith("func_")):
            out[key] = (name, src)

    with open(path, errors="replace") as f:
        for line in f:
            s = line.strip()
            if s == "[[function]]":
                flush()
                rec = {}
                continue
            m = re.match(r'(\w+)\s*=\s*(.*)$', s)
            if not m:
                continue
            k, v = m.group(1), m.group(2)
            if k == "addr":
                rec["addr"] = int(v, 16)
            elif v.startswith('"'):
                rec[k] = v.strip('"')
    flush()
    return out


def read_run(path):
    """Return (game, [(overlay_name, addr, count)]) from one run file."""
    game, rows = None, []
    with open(path) as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            if parts[0] == "game":
                game = parts[1]
            elif parts[0] in ("entries", "dropped", "keys"):
                if parts[0] == "dropped" and int(parts[1]) != 0:
                    print(f"guest_cover: {path}: {parts[1]} entries dropped", file=sys.stderr)
            elif len(parts) == 4:
                rows.append((parts[1], int(parts[2], 16), int(parts[3])))
            else:
                sys.exit(f"guest_cover: {path}: malformed line {line!r}")
    return game, rows


def report(args):
    """Print the per-unit reach table, the largest unreached functions and the unreached mass by source file."""
    paths = list(args.runs)
    if args.runs_dir:
        paths += sorted(glob.glob(os.path.join(args.runs_dir, "**", "*.cov"), recursive=True))
    if not paths:
        sys.exit("guest_cover: no run files")
    decoded, zeros = read_units(args.repo, args.game)
    syms = read_symbols(args.repo, args.game)
    units, excluded, unmapped = classify(decoded, read_text_map(args.repo, args.game), zeros)
    main_set = decoded[MAIN]
    reached = collections.defaultdict(dict)    # unit -> {addr: count}
    unmatched = collections.Counter()
    reached_excluded = collections.Counter()
    vacuous = []
    for p in paths:
        game, rows = read_run(p)
        if game != args.game:
            sys.exit(f"guest_cover: {p} is game {game}, not {args.game}")
        if not rows:
            vacuous.append(p)
        for ov, addr, n in rows:
            unit = MAIN if addr in main_set else ov
            if unit not in decoded or addr not in decoded[unit]:
                unmatched[(ov, addr)] += n
                continue
            if addr not in units[unit]:
                reached_excluded[(unit, addr)] += n
                continue
            reached[unit][addr] = reached[unit].get(addr, 0) + n

    by_unit = collections.defaultdict(list)
    for (u, a) in syms:
        by_unit[u].append(a)
    for u in by_unit:
        by_unit[u].sort()

    def name_of(unit, addr):
        """Name the function: its own symbol, else the symbol whose body contains it (+offset)."""
        n, src = syms.get((unit, addr), ("", ""))
        if n:
            return n, src or "?"
        starts = by_unit.get(unit, [])
        i = bisect.bisect_right(starts, addr) - 1
        if i >= 0 and addr - starts[i] < 0x2000:
            n, src = syms[(unit, starts[i])]
            return f"{n}+0x{addr - starts[i]:X}", src or "?"
        n = f"func_{addr:08X}" if unit == MAIN else f"func_{unit}_{addr:08X}"
        return n, "?"

    print(f"game {args.game}: {len(paths)} run(s)")
    print(f"{'unit':<28} {'funcs':>6} {'reached':>7} {'%':>6} {'insns':>7} {'reached':>7} {'%':>6}")
    tot = [0, 0, 0, 0]
    ovl = [0, 0, 0, 0]
    resident = set()
    for unit in [MAIN] + sorted(u for u in units if u != MAIN):
        pop = units[unit]
        r = reached.get(unit, {})
        nf, rf = len(pop), len(r)
        ni = sum(pop.values()) // 4
        ri = sum(pop[a] for a in r) // 4
        if rf:
            resident.add(unit)
        for acc in (tot, ovl if unit != MAIN else None):
            if acc is not None:
                acc[0] += nf; acc[1] += rf; acc[2] += ni; acc[3] += ri
        print(f"{unit:<28} {nf:>6} {rf:>7} {100.0*rf/max(nf,1):>5.1f}% {ni:>7} {ri:>7} {100.0*ri/max(ni,1):>5.1f}%")
    for label, acc in (("overlays (all)", ovl), ("TOTAL", tot)):
        print(f"{label:<28} {acc[0]:>6} {acc[1]:>7} {100.0*acc[1]/max(acc[0],1):>5.1f}% "
              f"{acc[2]:>7} {acc[3]:>7} {100.0*acc[3]/max(acc[2],1):>5.1f}%")
    print(f"excluded, data decoded as code: {'unit':<12} {'kind':<14} {'funcs':>6} {'insns':>7}")
    ex_tot = collections.defaultdict(lambda: [0, 0])
    for unit in sorted(excluded):
        for kind, (nf, ni) in sorted(excluded[unit].items()):
            ex_tot[kind][0] += nf
            ex_tot[kind][1] += ni
            if unit == MAIN or nf >= args.excluded_min:
                print(f"  {unit:<44} {kind:<14} {nf:>6} {ni:>7}")
    for kind, (nf, ni) in sorted(ex_tot.items()):
        print(f"  {'(all units)':<44} {kind:<14} {nf:>6} {ni:>7}")
    if unmapped:
        print(f"units without a map section, kept whole: {' '.join(sorted(unmapped))}")
    never = sorted(u for u in units if u != MAIN and u not in resident)
    print(f"overlays never entered ({len(never)}): {' '.join(never) if never else '-'}")
    # The main executable split by origin: the PSYQ library (asm/psyq.s),
    # whose calls the recompiled code routes to host thunks, and the rest.
    for label, want in (("main, game code", False), ("main, asm/psyq.s", True)):
        pop = {a: z for a, z in units[MAIN].items() if (name_of(MAIN, a)[1] == PSYQ_SRC) == want}
        r = [a for a in reached.get(MAIN, {}) if a in pop]
        ni, ri = sum(pop.values()) // 4, sum(pop[a] for a in r) // 4
        print(f"{label:<28} {len(pop):>6} {len(r):>7} {100.0*len(r)/max(len(pop),1):>5.1f}% "
              f"{ni:>7} {ri:>7} {100.0*ri/max(ni,1):>5.1f}%")

    unreached = []
    for unit, pop in units.items():
        r = reached.get(unit, {})
        for addr, size in pop.items():
            if addr not in r:
                n, src = name_of(unit, addr)
                unreached.append((size // 4, unit, addr, n, src))
    unreached.sort(key=lambda t: (-t[0], t[1], t[2]))

    def table(title, rows):
        print(f"\n{title}")
        print(f"  {'insns':>6}  {'unit':<24} {'addr':<10}  {'name':<40} source")
        for insns, unit, addr, n, src in rows[: args.top]:
            print(f"  {insns:>6}  {unit:<24} 0x{addr:08X}  {n:<40} {src}")

    table(f"largest unreached, main executable game code (top {args.top})",
          [t for t in unreached if t[1] == MAIN and t[4] != PSYQ_SRC])
    table(f"largest unreached, overlays entered at least once (top {args.top})",
          [t for t in unreached if t[1] != MAIN and t[1] in resident])
    table(f"largest unreached, all units (top {args.top})", unreached)

    by_src = collections.Counter()
    by_src_n = collections.Counter()
    for insns, unit, addr, n, src in unreached:
        key = src if unit == MAIN else f"[{unit}] {src}"
        if unit != MAIN and unit not in resident:
            key = f"[{unit}] (overlay never entered)"
        by_src[key] += insns
        by_src_n[key] += 1
    print(f"\nunreached instructions by source file (top {args.top_src})")
    for key, insns in by_src.most_common(args.top_src):
        print(f"  {insns:>7} insns {by_src_n[key]:>4} funcs  {key}")

    if reached_excluded:
        print(f"\nREACHED EXCLUDED entries ({len(reached_excluded)}): the map calls them data, a run entered them")
        for (unit, addr), n in sorted(reached_excluded.items())[:40]:
            print(f"  {unit:<24} 0x{addr:08X} {n}")
    if unmatched:
        print(f"\nunmatched keys ({len(unmatched)}): overlay/address pairs the population lacks")
        for (ov, addr), n in sorted(unmatched.items())[:40]:
            print(f"  {ov:<24} 0x{addr:08X} {n}")
    if vacuous:
        for p in vacuous:
            print(f"guest_cover: VACUOUS run (no key): {p}", file=sys.stderr)
        return 3
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("report")
    r.add_argument("--game", required=True)
    r.add_argument("--repo", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    r.add_argument("--top", type=int, default=20)
    r.add_argument("--top-src", type=int, default=30)
    r.add_argument("--excluded-min", type=int, default=1,
                   help="list a unit's excluded kind when it holds at least this many entries (main always)")
    r.add_argument("--runs-dir")
    r.add_argument("runs", nargs="*")
    args = ap.parse_args()
    sys.exit(report(args))


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Seeded random-input soak: movie generator and run classifier.

  soak_random_input.py gen --game G --level L --seed S --vbls N --out M.bk2
                            [--prefix load]
  soak_random_input.py classify --game G --log LOG --rc RC --bk2 M.bk2
                                [--stuck-vbls B] [--json OUT]
  soak_random_input.py watch --game G
  soak_random_input.py menu-exit --game G

gen writes a BizHawk .bk2 (the shape scripts/make_bk2.py writes, keyed one
row per VBL) and its .bk2.args sidecar (--skip-to-level L). The input is a
pure function of (game, level, seed): random.Random seeded with the string
"G:L:S" (string seeds hash through SHA-512, stable across Python versions
and processes). The movie is a sequence of segments biased toward play:
movement (held d-pad directions, and on Spyro 2/3 the left stick at a random
angle and magnitude) with overlaid jump, double-jump glide, charge, flame,
look and camera taps; idles; pause-menu visits (Start, cursor moves, an
occasional Cross into a sub-menu, Triangle three times to leave; Select
and its close). The first LEAD_IN VBLs are idle so the level load under
--skip-to-level runs without input.

--prefix load (Spyro 2 and 3) makes a title-load session: the movie opens
with the rows of the game's load movie (games/<game>/bk2/s<n>-load-save.bk2,
Cross held 6 of every 90 VBLs over LOAD_PREFIX's span, as VBL rows), which
loads the save on the slot 1 card the caller passes (--card1) and enters
its level, and the random rows start at LOAD_START, a VBL past the latest
VBL at which openpete's free run of the prefix made the level playable on
any level of the game. The .bk2.args sidecar then holds --no-card2 and no
--skip-to-level.

watch prints the OPENPETE_STATE_WATCH value for the game: the game-state
word, the level word and the attract-demo word (the words
tests/harness/check_levelwarp_all.sh reads), the player position
(Vector3D at offset 0 of the player struct: Spyro 1 g_Spyro.m_Position
0x80078A58, Spyro 2 g_Spyro.m_Position 0x80069FF0, Spyro 3 g_Spyro.position
0x80070328; the addresses games/<game>/features/freecam.c writes
--player-pose through), and the pad state the game decoded (Spyro 1
g_Pad.m_Held 0x80077380; Spyro 2/3 g_Pad.state.held at g_Pad+0x30 and its
stick bytes at +0x3C).

menu-exit prints the OPENPETE_SOAK_MENU_EXIT value for the game
(core/runtime/soak_menu_exit.h): the game-state word, and per menu or
game-over state the presses that leave it, which the session makes when
the state outlasts the engine's bound (600 yields). Pause and inventory
menus: Triangle, three times, which backs out of a sub-menu two levels deep
and resumes. Spyro 3 game state 4 is shared by the pause menu and the
Atlas: the pause menu closes on Triangle or Start (pressed & 0x810 at
0x80057350) and ignores Select; the Atlas closes on Select or Start from any
page, Triangle backs out one page (a level page to its homeworld page, a
homeworld page to the world page) and closes from the world page
(func_atlas_80078D0C, 0x80078D94), so at most three Triangles close it, and
every press is dropped during the page transitions. Triangle, repeated:
Select is not used, since a Select the recording places after the Atlas
has already closed on the replay reopens it; a stray Triangle in play
looks, hovers in a glide, or starts a nearby moby's prompt (func_80037BBC,
called by the overlays of levels 15, 20, 27 and 34), as the movie's own
Triangle presses do. Spyro 1 game over: Start. Spyro 2 and
Spyro 3 game over (9) are not listed: each leaves on a Cross or Start edge
once its timer passes (Spyro 2 func_titlescreen_and_loading_80073510, 192
ticks; Spyro 3 func_loading_80076FEC, 120 ticks; both test the pressed word
against 0x840), and the movie's jumps press Cross.

classify reads one run's log (the [state] lines, the watchdog, crash and
dispatch lines) and exit status and prints one JSON object:
  class      clean | hang | crash | dispatch | bus | stuck | menu |
             gameover | quit | vacuous
  tick       the VBL (feed key of the last [state] line) at the event; for
             stuck, the VBL the final still window began
  reason     one line
  edges      changes of the decoded pad word(s) the game read, counted from
             the first sample with a nonzero player position outside the
             attract demo (the level's arrival)
  positions  distinct player positions sampled from the arrival on
  final      last player position and level
  max_still  longest window, in VBLs, with position and level constant
  menu_exits closed-loop menu-exit presses the session made (menu-exit), and
             menu_exit_presses the first 16 as state:button
  cover_keys, cover_funcs  with --cover: the run file's (overlay, address)
             keys and distinct guest addresses entered
Precedence: setup (exit 64 or 66: the launch refused its arguments or the
sandbox refused a path, so the game never ran), hang (exit 2 with the
watchdog line), crash (crash banner or a signal exit), dispatch (a "stub miss" line), bus (a guest load or store
that reached no device: hardware raises a bus error there), vacuous (zero
edges or zero positions), then, when the player position and level stay unchanged over
the last --stuck-vbls VBLs of the run, by the game state in that window:
quit (the title screen, which the pause menu's quit row reaches), gameover
(the game-over screen), menu (a pause or inventory menu the open-loop input
left open), stuck (any other state: the soft-lock shape); else clean.
"""
import argparse
import json
import math
import random
import re
import sys
import zipfile

BUTTONS = ["Up", "Down", "Left", "Right", "Select", "Start", "Square", "Triangle",
           "Circle", "Cross", "L1", "R1", "L2", "R2", "L3", "R3", "MODE"]
B = {b: i for i, b in enumerate(BUTTONS)}

LOGKEY = ("LogKey:#Disc Select|Open|Close|Reset|#P1 LStick X|P1 LStick Y|"
          "P1 RStick X|P1 RStick Y|" + "|".join("P1 " + b for b in BUTTONS) + "|")

# Per game: the movie's LoadDelay header (replay requires the game's default
# level-load delay, game_get_load_delay_default), whether the game reads
# the analog sticks in play, and the counter its [state] lines' vbl= field
# carries (openpete_feed_key_now: openpete_frame on Spyro 1, the VBL on 2/3).
GAMES = {
    "spyro-1": {"delay": 0, "analog": False, "key": "frame"},
    "spyro-2": {"delay": 0, "analog": True, "key": "vbl"},
    "spyro-3": {"delay": 66, "analog": True, "key": "vbl"},
}

WATCH = {
    "spyro-1": "gs=800757D8,lvl=8007596C,demo=80075714,"
               "px=80078A58,py=80078A5C,pz=80078A60,held=80077380",
    "spyro-2": "gs=800681C8,lvl=80066F90,demo=80067024,"
               "px=80069FF0,py=80069FF4,pz=80069FF8,held=800683A0,stick=800683AC",
    "spyro-3": "gs=8006E344,lvl=8006C5BC,demo=8006C658,"
               "px=80070328,py=8007032C,pz=80070330,held=8006E538,stick=8006E544",
}

# Game-state values the trailing still window is sorted by. Title: Spyro 1
# GS_TitleScreen 13, Spyro 2/3 GAMESTATE_TITLE_SCREEN 11 (each game boots
# through it before the warp). Game over: Spyro 1 GS_GameOver 5, which
# leaves on Start; Spyro 3 GAMESTATE_GAME_OVER 9 (enum order in the decomp's
# common.h); Spyro 2 9, the value func_8001A6F8 stores, whose update
# func_8001A79C has the shape of Spyro 3's func_80054B64. Menu: Spyro 1
# GS_PauseMenu 2 and GS_InventoryMenu 3, Spyro 2/3 pause 4 (the value Start
# sets in play, measured).
TITLE_GS = {"spyro-1": 13, "spyro-2": 11, "spyro-3": 11}
GAMEOVER_GS = {"spyro-1": {5}, "spyro-2": {9}, "spyro-3": {9}}
MENU_GS = {"spyro-1": {2, 3}, "spyro-2": {4}, "spyro-3": {4}}

# The closed-loop menu exit's presses per state (menu-exit), in the
# engine's button names.
MENU_EXIT = {
    "spyro-1": {2: "tri/tri/tri", 3: "tri/tri/tri", 5: "start"},
    "spyro-2": {4: "tri/tri/tri"},
    "spyro-3": {4: "tri"},
}

LEAD_IN = 240          # idle VBLs at the start: the warp's level load

# The load movies' presses (the .bk2.args of games/spyro-2/bk2/s2-load-save.bk2
# and games/spyro-3/bk2/s3-load-save.bk2): Cross held LOAD_HOLD VBLs at every
# LOAD_EVERY-th VBL from the first to the last VBL of the span.
LOAD_PREFIX = {"spyro-2": (300, 1205), "spyro-3": (1763, 2308)}
LOAD_EVERY = 90
LOAD_HOLD = 6
# The first random row of a title-load session: openpete's latest
# level-playable VBL over every level of the game under the prefix
# (OPENPETE_SOAK_STOP's "live" line), plus a margin.
LOAD_START = {"spyro-2": 1500, "spyro-3": 2700}
DIRS = [("Up",), ("Down",), ("Left",), ("Right",),
        ("Up", "Left"), ("Up", "Right"), ("Down", "Left"), ("Down", "Right")]


class Movie:
    """Row buffer: per VBL a set of held buttons and four axis bytes."""

    def __init__(self, n):
        self.n = n
        self.btn = [set() for _ in range(n)]
        self.axes = [[128, 128, 128, 128] for _ in range(n)]

    def hold(self, start, length, *names):
        for f in range(max(0, start), min(self.n, start + length)):
            self.btn[f].update(names)

    def stick(self, start, length, lx, ly, rx=128, ry=128):
        for f in range(max(0, start), min(self.n, start + length)):
            self.axes[f] = [lx, ly, rx, ry]


def seg_move(m, r, t, analog):
    """A movement segment with overlaid actions; returns its length in VBLs."""
    length = r.randint(30, 300)
    if analog and r.random() < 0.5:
        ang = r.uniform(0, 2 * math.pi)
        mag = r.choice([1.0, 1.0, 0.7, 0.4])
        lx = max(0, min(255, int(round(128 + 127 * mag * math.cos(ang)))))
        ly = max(0, min(255, int(round(128 + 127 * mag * math.sin(ang)))))
        m.stick(t, length, lx, ly)
    else:
        m.hold(t, length, *r.choice(DIRS))
    u = t + r.randint(0, 20)
    while u < t + length:
        a = r.random()
        if a < 0.30:                                   # jump
            m.hold(u, r.randint(2, 8), "Cross")
            u += r.randint(20, 60)
        elif a < 0.45:                                 # jump, then glide
            m.hold(u, r.randint(2, 6), "Cross")
            g = u + r.randint(14, 28)
            m.hold(g, r.randint(20, 120), "Cross")
            if r.random() < 0.3:                        # drop / hover in the glide
                m.hold(g + r.randint(10, 40), r.randint(2, 10), "Triangle")
            u = g + r.randint(40, 140)
        elif a < 0.60:                                 # charge
            m.hold(u, r.randint(20, 180), "Square")
            u += r.randint(30, 200)
        elif a < 0.75:                                 # flame
            m.hold(u, r.randint(2, 10), "Circle")
            u += r.randint(8, 40)
        elif a < 0.85:                                 # camera
            m.hold(u, r.randint(2, 30), r.choice(["L1", "R1", "L2", "R2"]))
            u += r.randint(10, 50)
        else:
            u += r.randint(10, 60)
    return length


def close_menus(m, r, u):
    """Triangle three times, 45-60 VBLs apart; returns the VBL after the last.

    Triangle backs out of a pause sub-menu and resumes from the pause menu
    and the Spyro 1 inventory in all three games; in play it is the look or
    hover button. Three presses leave any menu two levels deep."""
    for _ in range(3):
        m.hold(u, 3, "Triangle")
        u += r.randint(45, 60)
    return u


def seg_pause(m, r, t):
    """A pause-menu visit: Start, cursor moves, maybe a sub-menu, then leave."""
    m.hold(t, 3, "Start")
    u = t + r.randint(20, 40)
    for _ in range(r.randint(0, 5)):
        m.hold(u, 3, r.choice(["Up", "Down", "Up", "Down", "Left", "Right"]))
        u += r.randint(8, 25)
    if r.random() < 0.25:                              # into a sub-menu
        # Back to the top item, then at most one down: the quit row sits
        # last, so a visit opens Continue or the next row, not the quit.
        for _ in range(6):
            m.hold(u, 3, "Up")
            u += 8
        for _ in range(r.randint(0, 1)):
            m.hold(u, 3, "Down")
            u += 10
        m.hold(u, 3, "Cross")
        u += r.randint(30, 90)
        for _ in range(r.randint(0, 3)):
            m.hold(u, 3, r.choice(["Up", "Down", "Left", "Right"]))
            u += r.randint(8, 25)
    # The menu ignores Triangle while it opens: the first press lands at
    # least 120 VBLs after Start (Triangle 150 VBLs after Start resumes in
    # all three games).
    return close_menus(m, r, max(u, t + 120)) - t


def seg_select(m, r, t, game):
    """Select, then leave what it opened: Spyro 3's Select menu closes on
    Select (Triangle leaves it open), Spyro 1's inventory on Triangle;
    Spyro 2's Select opens nothing."""
    m.hold(t, 3, "Select")
    if game == "spyro-3":
        # Select 66 VBLs after the opening Select leaves the menu open; 300
        # VBLs after it closes the menu, about 100 VBLs later.
        u = t + r.randint(250, 320)
        m.hold(u, 3, "Select")
        u += r.randint(110, 140)
    else:
        u = close_menus(m, r, t + r.randint(120, 200))
    return u - t


def load_prefix(m, game):
    """Writes the load movie's presses into m."""
    first, last = LOAD_PREFIX[game]
    for t in range(first, last + 1 - LOAD_HOLD + 1, LOAD_EVERY):
        m.hold(t, LOAD_HOLD, "Cross")


def generate(game, level, seed, vbls, start=LEAD_IN):
    """The movie for (game, level, seed): a Movie of vbls rows, random from VBL start."""
    r = random.Random("%s:%s:%d" % (game, level, seed))
    analog = GAMES[game]["analog"]
    m = Movie(vbls)
    t = start
    while t < vbls:
        a = r.random()
        if a < 0.80:
            t += seg_move(m, r, t, analog)
        elif a < 0.90:
            t += r.randint(5, 60)                      # idle
        elif a < 0.97:
            t += seg_pause(m, r, t)
        else:
            t += seg_select(m, r, t, game)
    if analog:                                         # occasional right stick (camera)
        t = start
        while t < vbls:
            t += r.randint(200, 900)
            ln = r.randint(10, 90)
            for f in range(t, min(vbls, t + ln)):
                m.axes[f][2] = r.choice([0, 255])
    return m


def inject(kind, vbls):
    """A calibration movie: no input (idle) or a pause menu held to the end (pause)."""
    m = Movie(vbls)
    if kind == "pause":
        p = vbls // 3                                  # after the level's arrival
        m.hold(p, 3, "Start")
        for t in range(p + 60, vbls - 3, 30):
            m.hold(t, 3, "Up" if (t // 30) % 2 else "Down")
    return m


def write_movie(m, game, level, path, prefix=None):
    lines = ["[Input]", LOGKEY]
    for f in range(m.n):
        tail = "".join("X" if b in m.btn[f] else "." for b in BUTTONS)
        a = m.axes[f]
        lines.append("|    1,...|%5d,%5d,%5d,%5d,%s|" % (a[0], a[1], a[2], a[3], tail))
    lines.append("[/Input]")
    header = ("MovieVersion BizHawk v2.0\nAuthor openpete\n"
              "emuVersion openpete-bk2-record\nPlatform PSX\nCore Octoshock\n"
              "rerecordCount 0\nLoadDelay %d\nOpenpeteFeedKey vbl\n" % GAMES[game]["delay"])
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("Header.txt", header)
        z.writestr("Input Log.txt", "\n".join(lines) + "\n")
    with open(path + ".args", "w") as f:
        if prefix:
            f.write("# soak_random_input.py gen --prefix %s: %s level %s, the level the slot 1 "
                    "card's save enters\n--no-card2\n" % (prefix, game, level))
        else:
            f.write("# soak_random_input.py gen: %s level %s\n--skip-to-level %s\n"
                    % (game, level, level))


def movie_edges(m):
    """Rows whose buttons or axes differ from the previous row."""
    n = 0
    for f in range(1, m.n):
        if m.btn[f] != m.btn[f - 1] or m.axes[f] != m.axes[f - 1]:
            n += 1
    return n


STATE = re.compile(r"\[state\] vbl=(\d+) frame=(\d+)((?: \w+=-?\d+)+)")
WATCHDOG = re.compile(r"hang detected:.*")
CRASH = re.compile(r"=== openpete crash: (\S+) ===")
EXIT = re.compile(r"exit: last openpete_frame=(\d+)")
BUS = re.compile(r"bus: guest (?:load|store) of \d+ bytes? at 0x[0-9A-F]{8} reached no device.*")
MISS = re.compile(r"stub miss 0x[0-9A-F]{8} \(#1\) ra=0x[0-9A-F]{8}.*")
MENU_EXIT_PRESS = re.compile(r"soak-menu-exit: frame=\d+ vbl=\d+ state=(-?\d+) press=(\w+)")


def menu_exit_value(game):
    """The OPENPETE_SOAK_MENU_EXIT value: the game-state word and MENU_EXIT[game]."""
    gs = WATCH[game].split(",")[0].split("=")[1]
    return gs + ":" + ",".join("%d=%s" % kv for kv in sorted(MENU_EXIT[game].items()))


def cover_summary(path):
    """(keys, distinct guest addresses) of one OPENPETE_GUEST_COVER run file; None when absent."""
    try:
        with open(path) as f:
            rows = [ln.rstrip("\n").split("\t") for ln in f if not ln.startswith("#")]
    except OSError:
        return None
    keys = [r for r in rows if len(r) == 4]
    return len(keys), len(set(r[2] for r in keys))


def classify(game, log_path, rc, stuck_vbls, limit, cover=None):
    states = []           # (feed key, {watch name: value})
    exits = []            # (state, press) of each closed-loop menu-exit press
    hang = crash = miss = bus = exit_frame = None
    crash_lines = []
    with open(log_path, errors="replace") as f:
        lines = f.read().splitlines()
    last_vbl = 0
    for i, ln in enumerate(lines):
        s = STATE.search(ln)
        if s:
            last_vbl = int(s.group(1))
            kv = dict((k, int(v)) for k, v in
                      (p.split("=") for p in s.group(3).split()))
            states.append((last_vbl, kv))
            continue
        if hang is None and WATCHDOG.search(ln):
            hang = (last_vbl, WATCHDOG.search(ln).group(0)[:200])
        c = CRASH.search(ln)
        if c and crash is None:
            crash = (last_vbl, c.group(1))
            crash_lines = lines[i:i + 8]
        e = EXIT.search(ln)
        if e:
            exit_frame = int(e.group(1))
        if bus is None and BUS.search(ln):
            bus = (last_vbl, BUS.search(ln).group(0)[:200])
        x = MENU_EXIT_PRESS.search(ln)
        if x:
            exits.append((int(x.group(1)), x.group(2)))
        if miss is None and MISS.search(ln):
            miss = (last_vbl, MISS.search(ln).group(0)[:200])

    edges = 0
    positions = set()
    prev_pad = None
    arrived = False
    for _, kv in states:
        pos = (kv.get("px"), kv.get("py"), kv.get("pz"))
        arrived = arrived or (pos != (0, 0, 0) and kv.get("demo", 0) == 0)
        if not arrived:
            continue
        pad = (kv.get("held"), kv.get("stick"))
        if prev_pad is not None and pad != prev_pad:
            edges += 1
        prev_pad = pad
        if kv.get("demo", 0) == 0:
            positions.add(pos)

    final = {}
    still_from = None
    # [state] lines print on a change only: the run's end, in the feed key the
    # lines carry, is the exit line's openpete_frame on a frame-keyed game
    # (Spyro 1) and the --frame-limit VBL count on a VBL-keyed one.
    end_vbl = states[-1][0] if states else 0
    if exit_frame is not None:
        end_vbl = max(end_vbl, exit_frame if GAMES[game]["key"] == "frame" else limit)
    if states:
        fk = states[-1][1]
        final = {"x": fk.get("px"), "y": fk.get("py"), "z": fk.get("pz"),
                 "lvl": fk.get("lvl"), "gs": fk.get("gs"), "vbl": end_vbl}
        key = (fk.get("px"), fk.get("py"), fk.get("pz"), fk.get("lvl"))
        still_from = end_vbl
        for vbl, kv in reversed(states):
            if (kv.get("px"), kv.get("py"), kv.get("pz"), kv.get("lvl")) != key:
                break
            still_from = vbl
    levels = sorted(set(kv.get("lvl") for _, kv in states))
    # Longest window anywhere after the arrival with position and level
    # constant: the evidence the stuck bound is priced against.
    max_still = 0
    run_key = run_from = None
    seen = False
    for vbl, kv in states:
        k = (kv.get("px"), kv.get("py"), kv.get("pz"), kv.get("lvl"))
        seen = seen or (k[:3] != (0, 0, 0) and kv.get("demo", 0) == 0)
        if not seen:
            continue
        if k != run_key:
            if run_key is not None:
                max_still = max(max_still, vbl - run_from)
            run_key, run_from = k, vbl
    if run_key is not None:
        max_still = max(max_still, end_vbl - run_from)

    out = {"class": "clean", "tick": None, "reason": "", "rc": rc,
           "edges": edges, "positions": len(positions), "final": final,
           "levels": levels, "end_vbl": end_vbl, "max_still": max_still,
           "menu_exits": len(exits)}
    if exits:
        out["menu_exit_presses"] = ["%d:%s" % e for e in exits[:16]]
    if cover:
        cs = cover_summary(cover)
        out["cover_keys"], out["cover_funcs"] = cs if cs else (None, None)
    if rc in (64, 66) and not crash:
        first = next((l.strip() for l in lines if "refus" in l or "usage" in l.lower()),
                     lines[-1].strip() if lines else "")
        out.update({"class": "setup", "tick": None,
                    "reason": ("exit %d %s" % (rc, first)).strip()[:200]})
    elif rc == 2 and hang:
        out.update({"class": "hang", "tick": hang[0], "reason": hang[1]})
    elif crash or rc not in (0, 124):
        why = crash[1] if crash else "exit %d" % rc
        detail = next((l.strip() for l in crash_lines if "pc" in l.lower() or "guest" in l.lower()), "")
        out.update({"class": "crash", "tick": crash[0] if crash else last_vbl,
                    "reason": (why + " " + detail).strip()[:200]})
    elif rc == 124:
        out.update({"class": "hang", "tick": last_vbl,
                    "reason": "wall-clock limit reached (timeout 124) without a watchdog trip"})
    elif miss:
        out.update({"class": "dispatch", "tick": miss[0], "reason": miss[1]})
    elif bus:
        out.update({"class": "bus", "tick": bus[0], "reason": bus[1]})
    elif edges == 0 or not positions:
        out.update({"class": "vacuous", "tick": None,
                    "reason": "edges=%d positions=%d" % (edges, len(positions))})
    elif still_from is not None and end_vbl - still_from >= stuck_vbls:
        span = end_vbl - still_from
        gs = final.get("gs")
        cls = ("quit" if gs == TITLE_GS[game] else
               "gameover" if gs in GAMEOVER_GS[game] else
               "menu" if gs in MENU_GS[game] else "stuck")
        out.update({"class": cls, "tick": still_from,
                    "reason": "position (%s,%s,%s) lvl %s gs %s unchanged for %d VBLs"
                    % (final["x"], final["y"], final["z"], final["lvl"], gs, span)})
    return out


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("gen")
    g.add_argument("--game", required=True, choices=sorted(GAMES))
    g.add_argument("--level", required=True)
    g.add_argument("--seed", type=int, required=True)
    g.add_argument("--vbls", type=int, required=True)
    g.add_argument("--out", required=True)
    g.add_argument("--prefix", choices=["load"],
                   help="title-load session: the load movie's rows, then random rows from "
                   "LOAD_START (Spyro 2 and 3)")
    g.add_argument("--inject", choices=["idle", "pause"],
                   help="calibration movies: idle holds no input after the lead-in "
                   "(expected vacuous); pause enters the pause menu and moves its "
                   "cursor to the end (input delivered, player still: expected stuck)")
    c = sub.add_parser("classify")
    c.add_argument("--game", required=True, choices=sorted(GAMES))
    c.add_argument("--log", required=True)
    c.add_argument("--rc", type=int, required=True)
    c.add_argument("--stuck-vbls", type=int, default=1800)
    c.add_argument("--vbls", type=int, required=True, help="the run's --frame-limit")
    c.add_argument("--cover", help="the run's OPENPETE_GUEST_COVER file: its key and "
                   "distinct-address counts join the result")
    w = sub.add_parser("watch")
    w.add_argument("--game", required=True, choices=sorted(GAMES))
    x = sub.add_parser("menu-exit")
    x.add_argument("--game", required=True, choices=sorted(GAMES))
    a = ap.parse_args()

    if a.cmd == "gen":
        if a.prefix and a.game not in LOAD_PREFIX:
            ap.error("--prefix load: no load movie for %s" % a.game)
        start = LOAD_START[a.game] if a.prefix else LEAD_IN
        if a.prefix and a.vbls <= start:
            ap.error("--prefix load: --vbls must exceed LOAD_START %d" % start)
        m = (inject(a.inject, a.vbls) if a.inject
             else generate(a.game, a.level, a.seed, a.vbls, start))
        if a.prefix:
            load_prefix(m, a.game)
        write_movie(m, a.game, a.level, a.out, a.prefix)
        print("movie_edges=%d start=%d" % (movie_edges(m), start))
    elif a.cmd == "classify":
        print(json.dumps(classify(a.game, a.log, a.rc, a.stuck_vbls, a.vbls, a.cover),
                         sort_keys=True))
    elif a.cmd == "menu-exit":
        print(menu_exit_value(a.game))
    else:
        print(WATCH[a.game])


if __name__ == "__main__":
    main()

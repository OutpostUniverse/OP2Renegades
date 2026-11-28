"""Runs a C++ mission and its Lua remake headless in OP2TestHarness's game copy and compares the two games.

  python -I compare.py MISSION [--difficulty 0-2 ...] [--ticks N] [--game DIR] [--out DIR] [--only lua|cpp]
                       [--script FILE] [--campaign N] [--no-install] [--telem-every N] [--core DLL]

MISSION is q01-q04. Both run from OPU\\maps\\RenegadesCpp\\ in the game copy (a test folder of its own): the repo's
Lua remake (../../lua/q0N/: q0NLua.dll, .lua, .placement.lua) beside the C++ DLL (../build/q0NCpp.dll), with
the maps and tech trees taken from the copy's RenegadesLua folder and the voice-line WAVs. Same seed, same difficulty,
same ticks. Both are campaign missions, as the originals are.

The comparison is every telemetry record (every 100 ticks by default): each player's values and every unit (id,
type, owner, tile, hp, command). It prints the first tick where they differ and what differs then, and writes
compare-<mission>-<difficulty>.txt in OUT.
"""
import argparse
import json
import msvcrt
import shutil
import time
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]             # renegades/ (this is renegades/github/cpp/test)
LUA = HERE.parents[1] / "lua"      # renegades/github/lua: the Lua missions
# The harness's runner: starts the game copy on one mission DLL, headless, and writes summary.json and telemetry.jsonl.
RUN_MISSION = ROOT / "tools" / "harness" / "run-mission.py"
# OP2TestHarness's game copy (--game).
DEFAULT_GAME = Path(r"C:\Users\Desktop\SVN\opu\op2testharness\game")
# The Lua remakes run on the copy's own OP2LuaCore: 0.8.14 since 2026-11-26 (SVN\opu\op2luasdk\bin, what Renegades
# 1.2.21 ships; its carry-over needs 0.8.13 or later). Kept beside it: .before-0.8.14 (0.8.12) and .before-0.8.12 (a
# 2026-11-18 build that held an order to a unit made that tick for ~35 ticks; 0.8.x sends it at once, as the C++ does).
# --core runs the Lua on another one for the run.
# The test folder under OPU\maps\ both DLLs run from, apart from the copy's RenegadesLua.
FOLDER = "RenegadesCpp"


def install(game: Path, mission: str) -> Path:
    """Puts the mission's Lua remake and C++ DLL in the copy's test folder; returns the folder.

    The maps, tech trees and WAVs come from RenegadesLua, copied only when missing. The Lua files and the C++ DLL
    are copied every time, so a run always has the repo's latest. Exits when the C++ DLL isn't built.
    """
    maps = game / "OPU" / "maps"
    dest = maps / FOLDER
    dest.mkdir(parents=True, exist_ok=True)
    src_lua = maps / "RenegadesLua"
    for f in src_lua.iterdir():
        if f.suffix.upper() in (".MAP", ".TEK") or f.suffix.lower() == ".wav":
            if not (dest / f.name).exists():
                shutil.copy2(f, dest / f.name)
    n = mission[1:]
    lua = LUA / mission
    for name in (f"{mission}Lua.dll", f"{mission}Lua.lua", f"{mission}Lua.placement.lua"):
        shutil.copy2(lua / name, dest / name)
    cpp = HERE.parent / "build" / f"{mission}Cpp.dll"
    if not cpp.exists():
        sys.exit(f"no {cpp}: python -I ../build.py {mission}")
    shutil.copy2(cpp, dest / cpp.name)
    return dest


def run(game: Path, dll: str, out: Path, difficulty: int, ticks: int, script, campaign: int, timeout: int,
        telem_every: int = 100) -> dict:
    """Runs one DLL in the harness into `out`; returns its summary.json, or the tail of its output when there's none.

    No mods, no screenshots. `script` is a harness input script, `campaign` a campaign start; 0 or None leaves
    them out.
    """
    cmd = [sys.executable, "-I", str(RUN_MISSION), str(game), f"{FOLDER}\\{dll}", str(out), "--ticks", str(ticks),
           "--difficulty", str(difficulty), "--no-mod", "--shot-every", "0", "--timeout", str(timeout),
           "--telem-every", str(telem_every)]
    if script:
        cmd += ["--script", str(script)]
    if campaign:
        cmd += ["--campaign", str(campaign)]
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    summary = out / "summary.json"
    s = json.loads(summary.read_text()) if summary.exists() else {"ok": False, "stdout": r.stdout[-2000:],
                                                                     "stderr": r.stderr[-2000:]}
    return s


def load(path: Path) -> dict:
    """The telemetry records of a run (one JSON object per line), by tick; {} without the file."""
    recs = {}
    if path.exists():
        for line in path.read_text(errors="replace").splitlines():
            if line.strip():
                r = json.loads(line)
                recs[r["tick"]] = r
    return recs


def player_view(p: dict) -> dict:
    """What is compared of a player: every value the record holds (a copy, the place to leave a value out)."""
    return {k: v for k, v in p.items()}


def unit_view(u: dict) -> tuple:
    """What is compared of a unit: id, type, owner, tile, hp and command, as a tuple so units go in a set."""
    return (u.get("id"), u.get("type"), u.get("owner"), u.get("x"), u.get("y"), u.get("hp"), u.get("cmd"))


def compare(a: dict, b: dict) -> list:
    """Lines describing the first difference, or [] when every common record is alike.

    `a` is the Lua run's records, `b` the C++ run's, by tick. Only the ticks both have are compared, so a run that
    ends earlier is compared up to its end. Units are compared as sets: the order they're listed in doesn't count.
    At most 60 lines of differences are given.
    """
    common = sorted(set(a) & set(b))
    for t in common:
        ra, rb = a[t], b[t]
        diffs = []
        if ra.get("end") != rb.get("end"):
            diffs.append(f"  end: lua {ra.get('end')} cpp {rb.get('end')}")
        pa = {p["id"]: player_view(p) for p in ra.get("players", [])}
        pb = {p["id"]: player_view(p) for p in rb.get("players", [])}
        for pid in sorted(set(pa) | set(pb)):
            x, y = pa.get(pid, {}), pb.get(pid, {})
            for k in sorted(set(x) | set(y)):
                if x.get(k) != y.get(k):
                    diffs.append(f"  player {pid} {k}: lua {x.get(k)} cpp {y.get(k)}")
        ua = {unit_view(u) for u in ra.get("units", [])}
        ub = {unit_view(u) for u in rb.get("units", [])}
        if ua != ub:
            for u in sorted(ua - ub, key=str):
                diffs.append(f"  only lua: {u}")
            for u in sorted(ub - ua, key=str):
                diffs.append(f"  only cpp: {u}")
        if diffs:
            return [f"first difference at tick {t} ({len(common)} common records, from {common[0]} to {common[-1]})"] \
                   + diffs[:60] + ([f"  ... {len(diffs) - 60} more"] if len(diffs) > 60 else [])
    if not common:
        return ["no common records"]
    return []


def main() -> int:
    """Parses the arguments, takes the game copy's lock, and compares; returns 1 when any difficulty differs."""
    ap =argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("mission", choices=["q01", "q02", "q03", "q04"])
    ap.add_argument("--difficulty", type=int, nargs="+", default=[0, 1, 2])
    ap.add_argument("--ticks", type=int, default=30000)
    ap.add_argument("--game", type=Path, default=DEFAULT_GAME)
    ap.add_argument("--out", type=Path, default=HERE / "runs")
    ap.add_argument("--only", choices=["lua", "cpp"])
    ap.add_argument("--script", type=Path)
    ap.add_argument("--campaign", type=int, default=0)
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("--no-install", action="store_true")
    ap.add_argument("--telem-every", type=int, default=100)
    ap.add_argument("--core", type=Path,
                    help="another OP2LuaCore.dll for the Lua runs: swapped in for them, the copy's own put back after")
    ap.add_argument("--carry", type=Path,
                    help="a .carry file both runs start from, put in place as the previous mission's (q02 reads "
                         "q01.carry ...) and removed after each run")
    a = ap.parse_args()

    # One game at a time in the copy (several ports may be tested at once): wait for the lock. It's a one-byte lock
    # at the file's position, polled every 2 seconds. "a+" makes the file without truncating it and puts the position
    # at its end, which is byte 0, as nothing is ever written to it. Windows drops the lock when the process ends, so
    # a killed run doesn't leave the copy locked; the file itself stays.
    lock = open(a.game / "OPU" / "cpp-compare.lock", "a+")
    print(f"waiting for {lock.name} ...", flush=True)
    while True:
        try:
            msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            break
        except OSError:
            time.sleep(2)
    try:
        return compare_all(a)
    finally:
        # Back to byte 0 first: the unlock has to name the same byte range the lock took.
        lock.seek(0)
        msvcrt.locking(lock.fileno(), msvcrt.LK_UNLCK, 1)
        lock.close()


def compare_all(a) -> int:
    """For each difficulty: the Lua run, then the C++ run, then the comparison, printed and written to OUT.

    Each run goes to OUT/<mission>-<difficulty>/lua or /cpp. Returns 1 when any difficulty differs, else 0.
    """
    if not a.no_install:
        install(a.game, a.mission)
    worst = 0
    for d in a.difficulty:
        base = a.out / f"{a.mission}-{d}"
        results = {}
        for kind, dll in (("lua", f"{a.mission}Lua.dll"), ("cpp", f"{a.mission}Cpp.dll")):
            if a.only and a.only != kind:
                continue
            out = base / kind
            core = a.game / "OPU" / "OP2LuaCore.dll"
            kept = core.with_name("OP2LuaCore.dll.before-cpp-compare")
            # --core: the copy's own OP2LuaCore.dll is kept aside and the given one copied over it for the Lua run
            # only; the finally puts the copy's own back even when the run fails. The C++ runs don't use the core.
            swap = kind == "lua" and a.core is not None
            if swap:
                shutil.copy2(core, kept)
                shutil.copy2(a.core, core)
            # The carry files: --carry's put in place as the previous mission's; the one this mission writes on a
            # win (q0N.carry) cleared first and collected after, as OUT/<mission>-<d>/<kind>.carry. Neither is left
            # in the folder, where it would change the next run (of this or another mission).
            folder = a.game / "OPU" / "maps" / FOLDER
            n = int(a.mission[1:])
            given = folder / f"q{n - 1:02d}.carry"
            written = folder / f"{a.mission}.carry"
            written.unlink(missing_ok=True)
            if a.carry and n > 1:
                shutil.copy2(a.carry, given)
            try:
                s = run(a.game, dll, out, d, a.ticks, a.script, a.campaign, a.timeout, a.telem_every)
            finally:
                if swap:
                    shutil.copy2(kept, core)
                    kept.unlink()
                if a.carry and n > 1:
                    given.unlink(missing_ok=True)
                (base / f"{kind}.carry").unlink(missing_ok=True)
                if written.exists():
                    shutil.move(str(written), str(base / f"{kind}.carry"))
            results[kind] = s
            print(f"{a.mission} difficulty {d} {kind}: ok={s.get('ok')} end={s.get('game_term_reason')} "
                  f"({s.get('quit')}) crash={bool(s.get('crash'))}")
        # With --only there's one run and nothing to compare.
        if a.only:
            continue
        lines = compare(load(base / "lua" / "telemetry.jsonl"), load(base / "cpp" / "telemetry.jsonl"))
        # The carry files the two wrote (on a win): the same bytes, or the run differs.
        ca, cb = base / "lua.carry", base / "cpp.carry"
        if ca.exists() or cb.exists():
            if ca.exists() and cb.exists() and ca.read_bytes() == cb.read_bytes():
                print(f"{a.mission}.carry: both wrote the same {ca.stat().st_size} bytes")
            else:
                lines.append(f"{a.mission}.carry: lua {ca.stat().st_size if ca.exists() else 'none'} bytes, "
                             f"cpp {cb.stat().st_size if cb.exists() else 'none'} bytes, not the same")
        text = "\n".join(lines) if lines else "identical: every common telemetry record alike"
        (a.out / f"compare-{a.mission}-{d}.txt").write_text(text + "\n")
        print(text)
        if lines:
            worst = 1
    return worst


if __name__ == "__main__":
    sys.exit(main())

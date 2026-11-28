"""Runs every Renegades mission three ways in OPU 1.3.6 and compares them: the original DLL, the Lua remake and the
C++ remake, at each difficulty, headless, nobody playing, seed 1.

  python -I compare136.py OUT_DIR [--ticks 200000] [--difficulty 0 1 2] [--only q01 q03fed ...]

Three OP2TestHarness game copies of the same OPU 1.3.6 install (each made with OP2TestHarness's `run_win.py setup`,
then `tools/harness/install-renegades.py`):
- ORIG (C:\\Users\\Desktop\\Tools\\op2-136-orig): Renegades as installed, the original q0N.dll in modren\\.
- LUA (op2-136-lua): modren\\q0N.dll is github\\lua\\q0N\\q0NLua.dll, with q0N.lua and q0N.placement.lua beside it (OP2Lua
  takes the script's name from the DLL's), and OP2LuaCore.dll (0.8.14) beside Outpost2.exe.
- CPP (op2-136-cpp): modren\\q0N.dll is github\\cpp\\build\\q0NCpp.dll.

The remakes go under the originals' names because a campaign start loads the DLL the mission number names (Q%02d.DLL)
and ignores the name it's given (findings/HARNESS-RUNS.md, "The remakes against the originals on OPU 1.3.6").

How each mission starts (as tools/harness/compare-all.ps1 did for 1.2.20):
- q01: a plain start, all three; and as q01hit with q01-tokamak-hit.txt, which damages Eden's Tokamak at tick 5,200
  (the repair ConVec).
- q02-q04, the original: from the campaign chain (run-campaign.py: q01 and q02 ended as won at tick 2,900, q03 run to
  5,000 for q04), as a campaign mission.
- q02-q04, the remakes: a campaign mission (--campaign N-1) with an empty carry-over and no .carry file, so from their
  built-in stand-in start.
- q03 twice: as it is, and fed by q03-feed.txt (food set to 3,000 every 500 ticks).
- q04 twice: as it is, and as q04vf with q04-vf-kill.txt, which destroys player 2's first Vehicle Factory at tick
  10,000 (the loss, the unit parts' wreck and the wrecked Panther).
- q04 on Hard, the original: the chain's q03 ends with no Lynx for the player, and q04.dll can't start without one
  (findings/CRASH-LEADS.md 10). So q04 is run again on its own, from the chain's Q03.mis with twelve Microwave Lynx
  added (lynx_mis): q04.dll counts twelve and makes eight Microwave Lynx on its eight slots, the start the remakes
  make on Hard without a carry-over.

Each pair (original/Lua, original/C++, Lua/C++) is compared with tools/lua/compare-runs.py. Writes OUT_DIR\\results.json
and the run folders.
"""
import argparse
import json
import shutil
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]   # renegades/ (this is renegades/github/cpp/test)
HARNESS = ROOT / "tools" / "harness"
COMPARE = ROOT / "tools" / "lua" / "compare-runs.py"
TOOLS = Path(r"C:\Users\Desktop\Tools")
COPIES = {"orig": TOOLS / "op2-136-orig", "lua": TOOLS / "op2-136-lua", "cpp": TOOLS / "op2-136-cpp"}
FEED = HERE / "q03-feed.txt"
RUNS = ["q01", "q01hit", "q02", "q03", "q03fed", "q04", "q04vf"]
# The runs with a tick script: the name's mission played with it.
SCRIPTS = {"q01hit": HERE / "q01-tokamak-hit.txt", "q03fed": FEED, "q04vf": HERE / "q04-vf-kill.txt"}


def lynx_mis(src: Path, dst: Path) -> None:
    """Copies a Q03.mis with twelve Microwave Lynx (type 0x05, weapon 0x3E) for player 0 added as unit records.

    q04.dll's count (0x11004fbb) then gives m = 12, s = 0, and its split (0x11004348) a = 8, b = 0: eight Microwave
    Lynx on its eight start slots (findings/decompile/q04.md, "The carry-over from Q03.mis"). Where the records stand
    doesn't matter, as q04 only counts them. The file's unit count is left as it is: q04 reads up to count - 1
    records and stops at the end of the file, and the chain's count is well above the records it holds.
    """
    recs = b"".join(struct.pack("<6i", 0x05, 0x3E, 0x3E, 0x9C + i % 4, 0x7C + i // 4, 0) for i in range(12))
    dst.write_bytes(src.read_bytes() + recs)


def clean(game: Path) -> None:
    """Removes the carry files a run may leave (remakes' .carry; the originals' .mis are run-campaign's own)."""
    for f in (game / "modren").glob("*.carry"):
        f.unlink()


def quit_line(folder: Path) -> str:
    log = folder / "harness.log"
    if not log.exists():
        return "no harness.log"
    lines = [l for l in log.read_text(errors="replace").splitlines() if l.startswith("quit at")]
    return lines[-1] if lines else "no quit line"


def compare(a: Path, b: Path) -> str:
    ta, tb = a / "telemetry.jsonl", b / "telemetry.jsonl"
    if not ta.exists() or not tb.exists():
        return "no telemetry"
    r = subprocess.run([sys.executable, "-I", str(COMPARE), str(ta), str(tb)], capture_output=True, text=True,
                       errors="replace")
    return "\n".join(r.stdout.strip().splitlines()[:14])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out", type=Path)
    ap.add_argument("--ticks", type=int, default=200000)
    ap.add_argument("--difficulty", type=int, nargs="+", default=[0, 1, 2])
    ap.add_argument("--only", nargs="+", choices=RUNS)
    a = ap.parse_args()
    a.out.mkdir(parents=True, exist_ok=True)
    results_path = a.out / "results.json"
    results = json.loads(results_path.read_text()) if results_path.exists() else {}
    for run in a.only or RUNS:
        mission = run[:3]
        n = int(mission[2])
        script = SCRIPTS.get(run)
        for d in a.difficulty:
            tag = f"{run}-d{d}"
            folders = {}
            # The original.
            if n == 1:
                out = a.out / tag / "orig"
                cmd = [sys.executable, "-I", str(HARNESS / "run-mission.py"), str(COPIES["orig"]), "q01.dll", str(out),
                       "--ticks", str(a.ticks), "--difficulty", str(d), "--shot-every", "0", "--timeout", "1800"]
            else:
                chain = a.out / tag / "orig-chain"
                out = chain / mission
                cmd = [sys.executable, "-I", str(HARNESS / "run-campaign.py"), str(COPIES["orig"]), str(chain),
                       "--last", str(n), "--ticks", str(a.ticks), "--difficulty", str(d), "--shot-every", "0",
                       "--timeout", "120"]
                if n == 2:
                    cmd += ["--play", "2"]
                if n == 4:
                    cmd += ["--carry-ticks", "5000"]
            if script:
                cmd += ["--script", str(script)]
            print(f"{tag} orig ...", flush=True)
            subprocess.run(cmd, capture_output=True, text=True, errors="replace")
            if n == 4 and d == 2:
                # The chain's q04 couldn't start (no Lynx): run it again on its own with the Lynx added.
                game = COPIES["orig"]
                for m in ("q01", "q02"):
                    shutil.copyfile(chain / f"{m}.mis", game / f"{m}.mis")
                lynx_mis(chain / "q03.mis", chain / "q03-lynx.mis")
                shutil.copyfile(chain / "q03-lynx.mis", game / "q03.mis")
                shutil.rmtree(out, ignore_errors=True)
                cmd = [sys.executable, "-I", str(HARNESS / "run-mission.py"), str(game), "q04.dll", str(out),
                       "--ticks", str(a.ticks), "--difficulty", str(d), "--shot-every", "0", "--timeout", "1800",
                       "--campaign", "3"]
                if script:
                    cmd += ["--script", str(script)]
                print(f"{tag} orig (q03-lynx.mis) ...", flush=True)
                subprocess.run(cmd, capture_output=True, text=True, errors="replace")
            for png in (a.out / tag).rglob("*.png"):
                png.unlink()
            folders["orig"] = out
            # The remakes.
            for kind in ("lua", "cpp"):
                game = COPIES[kind]
                out = a.out / tag / kind
                cmd = [sys.executable, "-I", str(HARNESS / "run-mission.py"), str(game), f"{mission}.dll", str(out),
                       "--ticks", str(a.ticks), "--difficulty", str(d), "--shot-every", "0", "--timeout", "1800"]
                if n > 1:
                    cmd += ["--campaign", str(n - 1)]
                if script:
                    cmd += ["--script", str(script)]
                clean(game)
                print(f"{tag} {kind} ...", flush=True)
                subprocess.run(cmd, capture_output=True, text=True, errors="replace")
                clean(game)
                # The remake's own log, kept with the run (each run overwrites it in the copy).
                for log in list((game / "modren").glob("*.log")) + list((game / "logs").glob(f"OP2Lua-{mission}*.log")):
                    log.replace(out / log.name)
                folders[kind] = out
            entry = {k: {"quit": quit_line(v)} for k, v in folders.items()}
            entry["orig-lua"] = compare(folders["orig"], folders["lua"])
            entry["orig-cpp"] = compare(folders["orig"], folders["cpp"])
            entry["lua-cpp"] = compare(folders["lua"], folders["cpp"])
            results[tag] = entry
            results_path.write_text(json.dumps(results, indent=1))
            print(json.dumps({tag: entry}, indent=1), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())

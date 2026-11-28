"""Builds the C++ Renegades missions (q01Cpp.dll-q04Cpp.dll) with MSVC, 32-bit, on TethysAPI.

  python -I build.py [MISSION ...] [--tethys DIR] [--rev REV] [--out DIR] [--debug]

TethysAPI is taken from its git checkout (default C:\\Users\\Desktop\\GITHUB\\TethysAPI, at HEAD) with `git archive`
into build/include/Tethys/, so the checkout itself is never touched; the headers must sit in a folder named Tethys.
At f6691d7 (2026-11-02) Game/ScBase.h declares ScStubFactory::pfnCreateStub_ twice, which MSVC refuses: the copy has
the second one taken out. Nothing else is changed.

Each mission is one .cpp in its folder (q01/q01.cpp ...) and makes build/q0NCpp.dll: campaign missions 1-4, with the
original DLLs' players, tech levels and q04's unit-mission flag (the DescBlock is in each .cpp).
"""
import argparse
import os
import shutil
import subprocess
import sys
import tarfile
import io
from pathlib import Path

# c/, this script's folder: the missions' folders, common/ and build/ are in it.
HERE = Path(__file__).resolve().parent
# What a bare `python build.py` builds.
MISSIONS = ["q01", "q02", "q03", "q04"]
# The MSVC environment scripts tried in turn, the first found used. 32-bit: the game and its mission DLLs are x86.
VCVARS = [
    r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat",
    r"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat",
    r"C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvars32.bat",
]


def export_tethys(src: Path, rev: str, dest: Path) -> str:
    """git archive REV of the TethysAPI checkout into dest (replaced), with ScBase.h's duplicate member taken out.

    Returns REV's short commit. The commit is stamped in dest/.commit, and a copy already at that commit is left as
    it is, so a rebuild doesn't rewrite the headers (and MSVC doesn't recompile for nothing).
    """
    commit = subprocess.run(["git", "-C", str(src), "rev-parse", "--short", rev], check=True, capture_output=True,
                            text=True).stdout.strip()
    stamp = dest / ".commit"
    if stamp.exists() and stamp.read_text().strip() == commit:
        return commit
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    # The tar goes through memory. filter="data" refuses absolute paths, links out of dest and the like.
    tar = subprocess.run(["git", "-C", str(src), "archive", "--format=tar", rev], check=True, capture_output=True).stdout
    with tarfile.open(fileobj=io.BytesIO(tar)) as t:
        t.extractall(dest, filter="data")
    # Only the second FASTCALL pfnCreateStub_ line goes; every other line is written back as it was.
    scbase = dest / "Game" / "ScBase.h"
    lines = scbase.read_text().splitlines(keepends=True)
    seen = 0
    out = []
    for line in lines:
        if "pfnCreateStub_" in line and "FASTCALL" in line:
            seen += 1
            if seen == 2:
                continue   # the duplicate (f6691d7): the first declaration keeps its place in the layout
        out.append(line)
    scbase.write_text("".join(out))
    stamp.write_text(commit + "\n")
    return commit


def vswhere_vcvars():
    """vcvars32.bat of the newest Visual Studio with the C++ x86 tools, as vswhere finds it (any edition, e.g. a CI
    runner's Enterprise), or None."""
    vswhere = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe")
    if not vswhere.exists():
        return None
    r = subprocess.run([str(vswhere), "-latest", "-products", "*", "-requires",
                        "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                       capture_output=True, text=True)
    bat = Path(r.stdout.strip() or ".") / "VC" / "Auxiliary" / "Build" / "vcvars32.bat"
    return str(bat) if r.stdout.strip() and bat.exists() else None


def main() -> int:
    """Builds each mission named (all four by default); returns 1 when any failed, else 0."""
    ap =argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("missions", nargs="*", default=MISSIONS)
    ap.add_argument("--tethys", type=Path, default=Path(r"C:\Users\Desktop\GITHUB\TethysAPI"))
    ap.add_argument("--rev", default="HEAD")
    ap.add_argument("--out", type=Path)
    ap.add_argument("--debug", action="store_true")
    a = ap.parse_args()

    # cl and link need the vcvars environment, so each build runs in a cmd that calls vcvars32.bat first.
    vcvars = next((v for v in VCVARS if Path(v).exists()), None) or vswhere_vcvars()
    if vcvars is None:
        print("No MSVC vcvars32.bat found", file=sys.stderr)
        return 1
    include = HERE / "build" / "include"
    commit = export_tethys(a.tethys, a.rev, include / "Tethys")
    print(f"TethysAPI {commit} from {a.tethys}")
    out = a.out or (HERE / "build")
    obj = HERE / "build" / "obj"
    out.mkdir(parents=True, exist_ok=True)

    failed = []
    for m in a.missions:
        src = HERE / m / f"{m}.cpp"
        if not src.exists():
            print(f"{m}: no {src}")
            failed.append(m)
            continue
        (obj / m).mkdir(parents=True, exist_ok=True)
        dll = out / f"{m}Cpp.dll"
        # /MT: the CRT linked in, so the DLL needs no runtime beside the game. /DYNAMICBASE:NO: a fixed load
        # address. /Zi and /DEBUG: a PDB in a release build too. /LD: a DLL. Renegades.h comes from common/, Tethys/ from
        # build/include.
        opt = ["/Od", "/Zi"] if a.debug else ["/O2", "/Zi"]
        # The version resource (common/mission.rc, the version from common/Version.h), compiled for this mission's
        # number and linked in with the object.
        res = obj / m / f"{m}Cpp.res"
        rc = ["rc", "/nologo", f"/dREN_MISSION_NUM={int(m[1:])}", f"/i{HERE / 'common'}", f"/fo{res}",
              str(HERE / "common" / "mission.rc")]
        cl = ["cl", "/nologo", "/std:c++17", "/EHsc", "/W3", "/MT", "/LD", "/utf-8", "/permissive-",
              "/D_CRT_SECURE_NO_WARNINGS", *opt,
              f"/I{include}", f"/I{HERE / 'common'}",
              f"/Fo{obj / m}\\", f"/Fd{obj / m}\\", f"/Fe{dll}", str(src), str(res),
              "/link", "/NOLOGO", "/DEBUG", "/DYNAMICBASE:NO", f"/PDB:{out / (m + 'Cpp.pdb')}",
              f"/IMPLIB:{obj / m / (m + 'Cpp.lib')}"]
        # A .cmd per mission (left in build/obj/<mission> to rerun by hand): vcvars, the rc line, then the cl line.
        script = obj / m / "build.cmd"
        script.write_text(f'@echo off\r\ncall "{vcvars}" >nul\r\n{subprocess.list2cmdline(rc)} || exit /b 1\r\n'
                          f'{subprocess.list2cmdline(cl)}\r\n')
        r = subprocess.run(["cmd", "/d", "/c", str(script)], capture_output=True, text=True, errors="replace")
        # The output without its noise: vcvars' vswhere lines, cl echoing the source's name, link's import-lib note.
        text = "\n".join(l for l in (r.stdout + r.stderr).splitlines()
                         if l.strip() and "vswhere" not in l and "operable program" not in l
                         and not l.strip().endswith(".cpp") and "Creating library" not in l)
        if r.returncode != 0 or not dll.exists():
            print(f"{m}: FAILED\n{text}")
            failed.append(m)
        else:
            print(f"{m}: {dll}" + (f"\n{text}" if text else ""))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

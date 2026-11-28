# Renegades missions in C++

Eddy-B's Outpost 2 campaign Renegades (2004-2006), its four missions remade in C++ on
[TethysAPI](https://github.com/OutpostUniverse/TethysAPI). Each remake plays the original mission (`q01.dll`-`q04.dll`) as
its DLL does: the same units, groups, events and random draws, in the same order, measured against the original in
the game with OP2TestHarness.

The same missions also exist as OP2Lua missions (`../lua/`), kept in step with these. In Renegades 1.2.25 the two play
the same game: every C++ mission matches its Lua one 100% in the harness, every unit and player value at every record,
at every difficulty, to 200,000 ticks, on OPU 1.4.1 and 1.3.6.

| Path | What |
|---|---|
| `common/Renegades.h` | The shared layer: coordinates, units and orders, queries, groups, map, messages and WAVs, triggers and objectives, the scheduler, the DLLs' event runner, and the small helpers more than one mission uses. |
| `common/Carry.h` | The carry-over file, `q0N.carry` (JSON beside the DLL): reading it (`LoadCarry`, `Json`), writing it (`SaveCarry`, `JsonWriter`) and the writer q01-q03 share (`SaveCarryOver`). Each mission's reader stays in the mission. The format: `../../tools/carry/FORMAT.md`. |
| `common/Version.h` | `REN_VERSION` (1.2.25): the one place the version is set. |
| `common/mission.rc` | Each DLL's version resource, compiled per mission (`REN_MISSION_NUM`): version and mission title. |
| `q0N/q0N.cpp` | One mission each, one translation unit: the placement, the setup (`OnInit`), then `AIProc` each tick. Each file's header says how it's laid out. |
| `build.py` | Builds them with MSVC (x86, C++17): `build/q0NCpp.dll`, campaign missions 1-4. |
| `test/` | The harness comparisons (`compare.py` against the Lua missions, `compare136.py` against the original DLLs), their scripts and carry files, and the reports. |

## The missions

| DLL | Mission | Map, tech tree | Players | Reads | Writes |
|---|---|---|---|---|---|
| `q01Cpp.dll` | Outpost : Renegades - Relocation (C++ Remake) | `Q01.MAP`, `Q01.tek` | 2 | - | `q01.carry` |
| `q02Cpp.dll` | Outpost : Renegades - Onslaught (C++ Remake) | `Q02.map`, `Q02.tek` | 3 | `q01.carry` | `q02.carry` |
| `q03Cpp.dll` | Outpost : Renegades - Consequences (C++ Remake) | `Q03.map`, `Q03.tek` | 3 | `q02.carry` | `q03.carry` |
| `q04Cpp.dll` | Outpost : Renegades - Raid (C++ Remake) | `Q04.map`, `Q03.tek` | 4 | `q03.carry` | `q04.carry` (the win only) |

What each mission does, with the original DLL's addresses, is in `../findings/decompile/q0N.md` and the `.cpp`'s
comments; where a mission differs from its DLL, on purpose or for want of an exact match, its `.cpp` says so. Without
the previous mission's `.carry` a mission makes a stand-in start.

## Building

```bash
python -I build.py
```

- **TethysAPI.** `git archive` of a TethysAPI checkout's HEAD into `build/include/Tethys/` (the headers must sit in a
  folder named `Tethys`); the checkout itself isn't touched. `--tethys` names the checkout and `--rev` another commit.
  At `f6691d7` `Game/ScBase.h` declares `ScStubFactory::pfnCreateStub_` twice, which MSVC refuses: the copy drops the
  second one.
- **The type.** Campaign missions 1-4, as the originals are, with their DescBlocks (q01: 2 players, tech 3; q02: 3,
  3; q03: 3, 5; q04: 4 players, tech 5, a unit mission). No Colony builds: no menu lists them, so they're started as
  the campaign starts them, not from the Colony Games list.
- **The version.** `common/Version.h` (`REN_VERSION`, the Renegades release they go with) is the one place it's set:
  each mission's log starts `q01 (C++ Remake) v1.2.25: ...`, and each DLL's version resource (`common/mission.rc`,
  compiled per mission) shows it in the file's Properties. The in-game names have no version, and a mission's saved
  games don't depend on it.
- **CI.** GitHub Actions builds all four on every push that changes `cpp/` (`.github/workflows/build.yml`: Windows,
  MSVC through `vswhere`, TethysAPI at `f6691d7`) and keeps the DLLs as the run's artifact.
- `build/` is the build's own (svn:ignore'd).

## Installing and playing

- **The files.** `q0NCpp.dll` in a folder under `OPU\maps\` (the Renegades release uses `OPU\maps\Renegades\`), with
  the maps and tech trees from `ren.vol` (`Q01.MAP`-`Q04.MAP`, `Q01.TEK`-`Q03.TEK`; `../../tools/volextract.py`) and, for
  q04's voice lines, `ren228.wav`-`ren234.wav` (without them it plays the stock sounds). The `.carry` files appear in
  the same folder. The missions need only OPU.
- **Starting them.** They're campaign missions 1-4, which no menu lists. The Renegades loader starts them, one after
  another as a campaign; the harness starts one by its path.
- **OPU.** Built for OPU 1.4.x (`OnEndMission` is 1.4.0's); tested on OPU 1.4.1, and against the originals on 1.3.6.

## The logs

Each mission writes `OPU\logs\q0NCpp.log` beside the game (or beside the DLL without that folder), new for each game.
The first line names it and its version (`q01 (C++ Remake) v1.2.25: ...`); then lines stamped `[tick N, mark M]`:
the difficulty, each objective met and failure fired, every in-game message and WAV, the carry files loaded and saved
and what was given back, the game's end reason, and warnings (an unknown tech id, a bad morale field).

## Writing mission code

The missions play the original's game tick for tick, so a change keeps to these rules:

- the game calls in the original DLL's order; random draws (`GetRand`, `RandPoint`, time events, random beacons) in
  the same order, since every later draw follows from them;
- `P(x, y)` the DLL's own (internal) tile, `S(x, y)` / `SR(...)` status-bar tiles; players 0-based, bays 0-based;
- everything kept between ticks in the mission's one `State` struct (ids, fixed arrays, ints), callbacks as enum
  numbers dispatched by a `switch` (see Saved games);
- `Renegades.h`'s helpers for the calls listed below, never the TethysAPI members; `WeaponFor` for a Guard Post's
  weapon; `NoTrigger` for a trigger without a callback, an exported function for one with.

Then check it (Testing, below): every run must say "identical". A change to a mission's game goes into its Lua mission
too, so the two stay alike.

## TethysAPI members the missions don't call

`Renegades.h` sends these as the game's own interface does, and the missions never call the members directly:

- `Unit::DoMove`, `DoDock`, `DoDumpCargo`, `DoTransferCargo` call the raw `MapObject::Cmd*` thunks, which crash the
  pathfinder or corrupt state; `Ren::Move`, `Dock`, `DumpCargo` and `TransferCargo` send command packets.
- `Unit::DoMiningRoute`'s packet puts the unit id in `numUnits`; `Ren::MiningRoute` doesn't.
- `CreateSetTrigger` passes the `Trigger` objects through the varargs; `Ren::SetTrigger` passes their ids.
- `Game::CreateWreckage` makes nothing outside tech 8000-12095; `Ren::CreateWreckRaw` calls the game's `CreateWreck`,
  as q04.dll does with tech 0.

## Saved games

The game saves a mission through `GetSaveRegions` (`REN_SAVE_REGIONS`) as raw bytes, so each mission keeps everything
in one plain `State` struct: units, groups and triggers as ids, fixed arrays, the scheduler and the event list, with
callbacks as numbers dispatched by a `switch` (function pointers would move with the DLL's load address). Not tried
in the game yet.

## Testing

```bash
cd test
MSYS_NO_PATHCONV=1 python -I compare.py q01 --ticks 30000
```

- **Against the Lua missions** (`compare.py`): a C++ mission and its Lua one headless in OP2TestHarness's game copy,
  from a test folder of their own (`OPU\maps\RenegadesCpp\`), same seed and difficulty. `--difficulty`, `--ticks`,
  `--carry FILE` (both start from one carry file) and `--script` (a harness script, e.g. `q01-win.txt`, which wins
  q01 on Normal).
- **Against the original DLLs** (`compare136.py`): the original, the Lua and the C++ mission on OPU 1.3.6, through
  the campaign chain.
- **What's compared.** Every telemetry record (every 100 ticks; `--telem-every 4` to find the tick): each player's
  values and every unit's id, type, owner, tile, hp and command. It prints the first difference. A difference that
  comes and goes between two records isn't seen.
- **One at a time.** Runs take a lock in the game copy, so several can be started at once.

## Results

Seed 1, nobody playing, TethysAPI `f6691d7`. The runs and reports are in `test/` (`HARNESS-RUN-2026-11-26.md` for
OPU 1.4.1, `HARNESS-RUN-136-2026-11-26.md` for 1.3.6 against the originals).

**C++ against Lua:** identical in every run, at every difficulty, to 200,000 ticks or the mission's end, on OPU 1.4.1
and 1.3.6. Also identical: q01 won by script on Normal (both write the same `q01.carry`, byte for byte), q02-q04
started from real and hand-made carry files, and q03 fed (food every 1,000 ticks) through the defection and escort.

**Against the original DLLs** (OPU 1.3.6):

| Mission | Matches the original |
|---|---|
| q01 | to its end at every difficulty; with Eden's Tokamak damaged (`test/q01-tokamak-hit.txt`), the same but the repair ConVec's cargo, which the original makes RPG and nothing reads |
| q02 | to the remake's own loss (ticks 110,036 / 29,952 / 31,652 on Easy / Normal / Hard), where they part |
| q03 | to its end at every difficulty; fed, too (200,000 / 73,480 / 65,544) |
| q04 | to 200,000 on Easy and Normal; on Hard, where the original can't start from the chain's carry-over (no Lynx), started with twelve Microwave Lynx added, to 200,000; and with player 2's Vehicle Factory destroyed (`test/q04-vf-kill.txt`), to the loss |

Not tried yet: playing them by hand to a win (q02-q04), and saving and loading.

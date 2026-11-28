# Lua remakes

OP2Lua remakes of the four missions. Each starts as a draft converted by `op2dll lua` (2026-11-12): the mission's
start and the objectives op2dll knows. The rest is written by hand from the decompile.

| Mission | State |
|---|---|
| q01 | **Remade** (2026-11-15). The objectives, Eden's groups, base and mining, the scouts and waves, Plymouth's reinforcements and the disasters, from `../findings/decompile/q01.md`. Run in the game against the original at every difficulty: they end at the same tick on Easy and Hard (Normal: 17,272 against 17,164). Needs a current OP2LuaCore, not the 0.7.0 release. |
| q02 | **Remade** (2026-11-17). The objective chain, Eden's groups, bases, mining and raids, the AI repairs, Plymouth's convoy, reinforcements and pickup team, and the disasters, from `../findings/decompile/q02.md`, with the DLL's own event runner. Run in the game against the original at every difficulty: every unit matches at tick 1 and Plymouth's events come on the same ticks; Eden's AI drifts from tick 100-500. Starts from `q01.carry` (q01's remake writes it on a win), else the stand-in carry-over. Lost with no Command Center and no ConVec (2026-11-18), which the original lacks (`../TODO.md`). |
| q03 | **Remade** (2026-11-17). The objectives and research objectives, the defectors and their escort, the computer players' 31 groups, Eden's base, mining, attack waves, scout raids and salvage, player 3's arrivals and five-part base, the repair AI, the volcano and the disasters, from `../findings/decompile/q03.md`. Run in the game against the original at every difficulty: unfed, every unit matches to the end and it's lost on the same tick; fed for 90,000 ticks (`--script`), it ends on the same tick, with Eden's AI drifting after Plymouth arrives. |
| q04 | **Remade** (2026-11-17). The raid's objectives and loot, the decoys and the losses by building, the parts and the wrecked Panther, player 2's groups, mining, dozing, reinforcements and rebuild, Eden's assaults, escorts and scouts, the repair AI, from `../findings/decompile/q04.md`. Its Lynx come from `q03.carry`, else the stand-in carry-over; with no Lynx at all (Hard's stand-in) it starts with eight Microwave Lynx, where the original can't start. Run in the game against the original on Easy and Normal: everything matches up to tick 5,000, when Eden's escort Scouts start a tile off. |

| q05 | **Sound test** (2026-11-18), not a campaign mission: plays Renegades' seven voice lines from `extra.vol` (sound ids 178-184, replacing the stock "Alliance formed with player N" lines), one every 2 marks with a message, and logs each to `OPU\logs\OP2Lua-q05Lua.log`. Its DLL is q01Lua's Colony-typed stub with the name changed. It first showed that the game doesn't load a `.vol` (or loose WAVs) from the missions' folder; it now plays `ren228`-`ren234.wav` through OP2Lua 0.8.1's `game.play_wav`, falling back to the stock ids. A test only: not in the release. |

| Folder | Files |
|---|---|
| `q0N/` | `q0NLua.placement.lua` (what the setup makes at every difficulty), `q0NLua.lua` (what changes with the difficulty, the rolled beacons, `on_init` with the converted win), `q0NLua.dll` (OP2Lua's stub with the mission's descriptor) |

**The version isn't in the scripts.** `Renegades.dll` posts `Renegades v<release>` in the message log at a mission's
start, without a sound, from its own version resource (`module/Renegades.rc`), so a player's screenshot shows which
release they play. The scripts carry no version, in their header or code: OP2Lua 0.8.8 resumes a saved game's script
only with the same `.lua` it was saved with (it checks a hash of the whole file), so a version inside them would stop
every player's saves at each release. Change a mission's `.lua` only when the mission itself changes, and say in the
changelog that its older saves then load with the script stopped.

## How they were made

1. **op2dll** built against the patched op2-missionhost (`../op2-missionhost/`). That host lets a mission read files
   from its own folder.
2. **The carry-over.** The missions were run from a folder holding the `q0N.mis` files the real game wrote, one set
   per difficulty, named for it: `q01.easy.mis`, `q01.normal.mis`, `q01.hard.mis` and so on, from
   `../runs/harness-1.3.6`, `harness-1.3.6-Normal` and `harness-1.3.6-Hard`. The patched host gives each difficulty's
   run its own file. Without them q02-q04 make an empty start; with one set for all, every difficulty but its own
   shows "You're cheating!" (q02, q04) or turns into it (q03).
3. **Campaign missions.** op2missionreader's `lua` now sends campaign missions through its colony converter. Each
   setup ran 151 times per difficulty.

```bash
OP2_DIR=<stand-in game folder> op2dll lua --stub <OP2LuaSDK>/bin/LuaMission.dll --game-dir <stand-in game folder> <folder with q0N.dll, op2extra.dll, q0N.<easy|normal|hard>.mis>/q02.dll OUT
```

## What's in them

- **Placement:** the map and tech tree, the players and their colours, every unit and structure with its tile, the
  walls and tubes, the beacons, where lava may flow, and each difficulty's colonists, stores and research.
- **The carry-over was baked in.** q02-q04's player bases came from the stand-in carry-over, one campaign per
  difficulty: q01 and q02 ended as won at tick 2900. Since 2026-11-19 the remakes read a real one (below) and keep
  the stand-in only as the fallback.
- **Wins** where op2dll knows the trigger, e.g. q02's "Build a Standard Lab".

## What the drafts lacked, written by hand

op2dll's drafts held each mission's start and the objectives it could convert. The rest is written by hand in each
`q0NLua.lua`, below its converted part:
- **The objectives op2dll couldn't convert:** q02's evacuations, q03's kit and evac triggers, q04's special targets.
- **The computer players' groups** the setups make.
- **`AIProc`:** each mission's own event list (`../findings/decompile/mission-framework.md`), run by a copy of the
  DLL's event runner from `on_tick`.

## How q01 was remade (the method for q02-q04)

1. **The spec.** Write everything from `../findings/decompile/q0N.md`, with the DLL's numbers. Keep a helper that
   turns its internal tiles into status-bar ones: x − 31, y + 1 on maps narrower than 512. That way each line can be
   checked against the address it came from.
   - Draw random numbers in the order the DLL makes its events.
   - A time event is due `min + GetRand(max − min)` ticks after it's made.
   - The event maker's second flag set means one-shot, clear means repeating.
2. **Build on the draft.** Keep op2dll's placement and `DIFFICULTIES`, and replace `on_init`'s converted part and the
   "Not converted" notes. The placement already holds units the setup makes last (q01: Eden's mine): don't make them
   twice.
3. **A dry run without the game.**
   - **The interpreter.** A Lua 5.4 `lua.exe` built from OP2Lua's own source (`../../tools/lua/README.md`).
   - **The run.** `lua.exe ../tools/lua/stub.lua q0N/q0NLua.lua Normal 40000` at each difficulty.
   - **What it catches:** API typos, and calls the stub or the core lacks.
4. **In the game, against the original.**
   - **The original:** OPU 1.3.6, `C:\Users\Desktop\Tools\op2-136-check`.
     - q01 runs alone: `../../tools/harness/run-mission.py <copy> q01.dll OUT --ticks 30000 --difficulty D`.
     - q02-q04 need the campaign start and the previous `Q0N.mis`, so use `run-campaign.py <copy> OUT --difficulty D
       --ticks 30000`. It plays the chain with stand-in wins for q01 and q02. For q02 itself add `--play 2 --last 2`:
       q02 then runs to `--ticks`, and the chain stops there.
     - **A run nobody plays** starves and ends early. `--script FILE` (both runners) adds an OP2TestHarness tick
       script to the last mission, e.g. `T player 0 food 3000` every 1,000 ticks, so the later events run too.
     - **q04** needs q03 to run its 5,000 ticks first, as the drafts' carry-over did: `--last 4 --carry-ticks 5000`.
     - With seed 1 each run is the same, so the carry-over is the one op2dll's drafts were made from
       (`../runs/harness-1.3.6*`).
   - **The remake:** OPU 1.4.1, the OP2TestHarness copy `C:\Users\Desktop\SVN\opu\op2testharness\game`. OP2Lua needs
     1.4.x and a current core.
     - Its `OPU\OP2LuaCore.dll` is 0.8.19 since 2026-11-27 (built from `SVN\opu\op2lua`): q03's groups are worked as
       q03.dll works them (`group:walk`, `group:remove_unit_guarded`: a take is `take_unit` alone, the mover walks the
       live list) and its exit calls `unit:do_death` after the poof; on an older core q03 works its groups as 1.2.22
       did. 0.8.18 is kept as `.before-0.8.19`. Since 0.8.18 q03's RoboMiner and
       Tokamak build orders are sent as q03.dll sends them (`unit:build_raw`), and a unit is taken out of a group
       only when the game has it there (`unit.group_id`); on an older core q03 uses the old `deploy`/`build` and its
       own record of each unit's group. 0.8.17 is kept as `.before-0.8.18`. Since 0.8.17 q02's rectangles are
       raw (`{ x1, y1, x2, y2, raw = true }`, unconverted and unwrapped, as q02.dll passes them; on an older core
       they're converted, and the south raid's area, past the map's bottom edge, wraps and never fires); 0.8.16 is
       kept as `.before-0.8.17`. q02-q04's repair AI uses
       0.8.16's `game.units_closest` distances and `game.units_at` to pick a repairer as the DLLs do, and falls back to
       the old 8-tile pick on an older core; 0.8.15 is kept as `.before-0.8.16`. q02's four beacons with
       variant 3 need 0.8.15's `game.create_beacon_raw`, and fall back to "Random" (q02 then differs from q02.dll from tick
       44) on an older core. Before 0.8.15, 0.8.14 from `SVN\opu\op2luasdk\bin`, now `.before-0.8.15`, what Renegades 1.2.21
       ships (the carry-over's morale record and topics need 0.8.13 or later). Before that 0.8.12 from
       `GITHUB\OP2LuaSDK\bin`,
       now `.before-0.8.14`; before that one built from OP2Lua's source after 0.7.9 (2026-11-18, still saying 0.7.9 in
       the log), now `.before-0.8.12`: it held an order to a unit made that tick for about 35 ticks, where 0.8.x sends it at once, so
       runs made with it differ from 0.8.12's from q01's first reinforcements (tick 7,500). The one before that is
       `.before-renegades`. q03 and q04 use `unit.lights`, `unit:set_offensive` and `unit:set_emp` (op2extra's
       `GetLights`, `SetOffensive`, `SetEMPticks`), which 0.7.9 lacks; the 0.7.0 core also lacks `set_patrol` and
       `set_cell_type`.
     - The mission files go in `OPU\maps\Renegades\`: `q0NLua.dll`, `.lua`, `.placement.lua`, plus the map and
       tech tree from `ren.vol` (`../../tools/volextract.py`). Those stay in the game copy, never in this project.
     - q04's placement names `Q03.tek`.
     - Run with `run-mission.py <copy> "Renegades\q0NLua.dll" OUT --no-mod --ticks 30000 --difficulty D`. OP2Lua's
       log is `OPU\logs\OP2Lua-q0NLua.log`: check it for Lua errors.
   - **Compare.** `../../tools/lua/compare-eden.py` and `first-difference.py` on the two `telemetry.jsonl`. Fix the first
     difference, then look again.
5. **Write it up.** Put the result at the end of the mission's spec. List what still differs in the Lua's closing
   notes, with each deliberate deviation.

**The event runner.** q02-q04's remakes run the DLL's events as its runner does (`mission-framework.md`): newest event
first, an event made during a pass waiting for the next. OP2Lua calls `on_tick` every 4 ticks, so the runner works in
4-tick steps. Same-tick events then run in the original's order, which matters when two spawn units on the same tile.
q01's `at`/`when` version predates it.

**Units and groups** (`../findings/CRASH-LEADS.md` 11, 12):
- **One group per unit.** The game's `TakeUnit` leaves a unit in its old group's list too, so q03 and q04 take a unit
  out of the group that last took it before another takes it.
- **Reused ids.** The game gives a dead unit's id to a new one, so a kept unit is checked for its type before it's
  given orders.

**Decided for q02-q04 (2026-11-17):** faithful first.
- **The starts** are the stand-in carry-over the drafts baked in.
- **The originals' faults stay in:** q02's unguarded repeat spawns, q04's Lynx
  overflow.
- **Hard q04** starts with eight Microwave Lynx: the original can't start there.

The changes for later are in `../TODO.md`.

## The carry-over (2026-11-19)

As in the originals, a won mission leaves a file the next one starts from: `q01.carry`-`q03.carry`, written with
OP2Lua's campaign store (`campaign.save`/`campaign.load`, OP2Lua 0.8.3) beside the mission DLL.
- **The writer** (`../../tools/carry/writer.lua`, pasted the same into q01-q03, as OP2Lua has no `require`) keeps what
  the original's `Q0N.mis` holds: the cells above type 0xF (the tile for dozed and rubble), player 1's colony values
  and difficulty, every unit with its weapon, kit, truck cargo and factory bays; and what the game itself carries
  between campaign missions (`LoadCampaignState`, `0x4899C0`): player 1's whole morale record
  (`player:morale_state()`) and its researched topics (`player:techs()`, OP2Lua 0.8.13). It writes once every victory
  condition still standing has fired (a game started by op2launcher never runs `on_end`), and in `on_end` on a win.
- **The readers** do what each original's InitMap does: q02 rebuilds q01's cells, both players' structures and
  player 1's vehicles (those far from the base brought to it); q03 takes player 1's vehicles, each kind up to its
  limit, in a row from (126, 125); q04 splits player 1's Lynx into the eight slots, overflow included. Each checks
  the difficulty ("You're cheating !") and falls back to the stand-in start without a file or a core without the
  store. Before its own setup, each gives player 1 the file's colony values, morale record and topics back
  (`../../tools/carry/restore.lua`, pasted the same into q02-q04), where the game gives a campaign mission its own
  carry-over, so the mission's setup then changes what the original's InitProc changes. Checked in the harness (OPU
  1.3.6, 2026-11-26): q01's file holds morale 0 / level 4 and 18 topics; a file edited to morale 61, level 1, event
  200 and one more topic (3405) started q02 at morale 66, event 179, with 3405, where the game's own empty carry-over
  gives 0; q04 kept a file's food 4,321 and morale 77; q03's setup sets its food, workers and Easy's morale over them,
  as the original's does.
- **The loader** deletes the files when a new campaign starts (Difficulty's OK, Restart Campaign).
- **The win's proof.** The loader takes a `q0N.carry` written since it launched the mission as a win (Outpost 2's own
  end reason can come and go between its reads). q04 carries nothing over, so it writes a `q04.carry` holding only
  `{ won = true }`, at the same moment the others write theirs.
- **Checked in the harness** (OP2TestHarness's game copy, a core with the store), at Easy, Normal and Hard:
  - each remake's file, written at the tick the stand-in's runs ended, against the original's `Q0N.mis` from the same
    runs (`../../tools/carry/compare.py`): q01's and q03's identical (but one Eden Scout a tile off on Hard q01, and q03's
    food 1 off on Normal and Hard); q02's cells identical, its units where the AI drifts;
  - q02, q03 and q04 started from those files against the same missions from the stand-in: every unit and colony
    value alike to tick 1,000 (q02's one moved truck and q04's overflow included);
  - a real win of q01 (the harness's script met its conditions): the file written at tick 1,007, the game ended as
    won, and q02 started with the four ConVecs and their kits.
- **Not checked yet:** a played win of q02 and q03 (their wins need the evacuation and the defectors), and the
  loader's part in the game.

## Not tried yet

- **Starting them in the game.** Their type is the campaign mission number (`type = "1"` for q01), which no menu
  lists. The Renegades loader starts them by name through OPU's `op2launcher`, and `Renegades.dll` makes each a
  campaign start; after the game's own end dialog (Success, SAVE, Continue) it closes the game and the loader goes on
  (`../module/README.md`). Until 1.2.20 the installed copies were typed as Colony games instead. Checked 2026-11-26
  (1.2.21, OPU 1.4.1): all four missions in turn through the loader, each won by setting the end reason from outside,
  each starting from the last one's `q0N.results`.
- **Playing q01 by hand.** The comparison was headless with nobody playing: the colony starves. A played game to a win
  is still to do.

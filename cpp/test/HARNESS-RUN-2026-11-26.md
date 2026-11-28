# Harness run, 2026-11-26: C++ remakes against the Lua remakes, to 200,000 ticks, every difficulty

Thirty headless runs in OP2TestHarness, at each of Easy, Normal and Hard:
- the four missions unfed, once as the Lua remake and once as the C++ remake;
- q03 fed, once in each.

Each run went to tick 200,000 or the mission's end.

## Setup

- **The game:** OP2TestHarness's copy (`SVN\opu\op2testharness\game`, OPU 1.4.1), folder `OPU\maps\RenegadesCpp`.
- **The builds:** the Lua remakes are the repo's `lua/q0N` (1.2.21) on OP2LuaCore 0.8.14. The C++ remakes are
  `c/build/q0NCpp.dll` (v1.2.21), rebuilt from r1099 just before the runs.
- **The game settings:** Easy (0), Normal (1) and Hard (2); seed 1; campaign start; no mods. No carry file, so q02-q04
  start from their stand-ins.
- **The comparison:** `c/test/compare.py`, with telemetry every 100 ticks. Each record holds each player's values
  plus every unit's id, type, owner, tile, hp and command.
- **The feed:** [`q03-feed.txt`](q03-feed.txt) memory-edits player 0's food to 3,000 every 5 marks (500 ticks), from
  tick 500 to 200,000.

```bash
python -I compare.py q0N --difficulty 0 1 2 --ticks 200000 --timeout 5400 --out runs-200k/plain
python -I compare.py q03 --difficulty 0 1 2 --ticks 200000 --timeout 5400 --script q03-feed.txt --out runs-200k/fed
```

The run folders are in `c/test/runs-200k/` (not in SVN). Normal ran first, then Easy and Hard.

## Results

All 30 runs finished with no crash, and **all 15 pairs are identical**: each pair matched in every record and ended at
the same tick for the same reason.

| Run | Difficulty | Ends (Lua and C++ alike) | Records compared |
|-----|------------|--------------------------|------------------|
| q01 | Easy | lost at tick 25,096 | 252 |
| q01 | Normal | lost at tick 17,164 | 173 |
| q01 | Hard | lost at tick 11,016 | 112 |
| q02 | Easy | lost at tick 61,804 | 620 |
| q02 | Normal | lost at tick 45,796 | 459 |
| q02 | Hard | lost at tick 29,880 | 300 |
| q03 | Easy | lost at tick 10,504 | 107 |
| q03 | Normal | lost at tick 9,992 | 101 |
| q03 | Hard | lost at tick 9,480 | 96 |
| q04 | Easy | still running at 200,000 | 2,001 |
| q04 | Normal | still running at 200,000 | 2,001 |
| q04 | Hard | still running at 200,000 | 2,001 |
| q03 fed | Easy | **still running at 200,000** | 2,001 |
| q03 fed | Normal | lost at tick 73,480 | 736 |
| q03 fed | Hard | lost at tick 65,544 | 657 |

### Why each one ended

The failure messages quoted are from the C++ logs (`OPU\logs\q0NCpp.log`). Each run overwrites its mission's log, so
the logs kept the Hard runs, and the Normal ones were read after their run. The Easy ends are read from the final
telemetry record.

- **q01:** nobody plays, so the colony starves and falls below the colonist goals.
  - **Normal, mark 171:** "fewer than 16 colonists". At the end there are 15 colonists, food is 279 and net food -19.
  - **Hard, mark 110:** "fewer than 3 scientists". It ends with 16 workers and 2 scientists.
  - **Easy, mark 250:** food is 0 and 12 colonists are left.
- **q02:** "no Command Center and no ConVec". Eden's base (36-52 structures) wears the unplayed base down to 2 or 3
  structures with no colonists. Hard is lost at mark 298, Normal at mark 457, Easy at mark 618.
- **q03:** "fewer than 10 colonists". The colony starves almost at once: food 0, with 9 workers left on Easy, 8 on
  Normal and 7 on Hard.
- **q04:** still running at 200,000 at every difficulty. It's a unit mission and the Spider prototype survives;
  nothing ends it unplayed.
- **q03 fed:** the feed keeps food near 3,000, so the colony doesn't starve.
  - **Easy:** still running at 200,000. It has no structures, but 15 colonists (11 workers, 4 scientists) stay above
    the 10 needed.
  - **Normal, mark 734:** "fewer than 10 colonists". The defectors come at mark 725 ("A group of colonists wants to
    defect", then "Escort defectors to safety"), and the colonists then fall to 9.
  - **Hard, mark 655:** "fewer than 10 colonists". The defectors come at mark 565, and the colonists fall to 9.
  - Normal and Hard end at the same ticks as the earlier runs fed every 1,000 ticks. Feeding twice as often doesn't
    change them: they aren't lost to starving.

## Speed

Turbo, in-game seconds (Lua / C++):

| Mission | Easy | Normal | Hard |
|---------|------|--------|------|
| q01 | 0.41 / 0.16 | 0.33 / 0.14 | 0.20 / 0.07 |
| q02 | 1.64 / 1.17 | 1.61 / 0.85 | 0.90 / 0.59 |
| q03 | 0.19 / 0.09 | 0.18 / 0.09 | 0.18 / 0.08 |
| q04 | 4.19 / 1.84 | 4.60 / 2.37 | 4.27 / 1.92 |
| q03 fed | 10.49 / 5.88 | 2.52 / 1.31 | 2.47 / 1.24 |

The C++ runs about twice as fast as the Lua.

## Conclusion

At every difficulty, to 200,000 ticks or to each mission's end, fed or unfed, the C++ remakes play the same game as the
Lua remakes. Fed q03 on Easy is the longest identical run yet: 200,000 ticks, 2,001 records.

## Rerun with q02's beacons fixed (OP2Lua 0.8.15), same day

q02's four beacons with variant 3 are now made with the DLL's raw numbers (`game.create_beacon_raw` in the Lua,
`Ren::CreateBeaconRaw` in the C++; the cause is in `HARNESS-RUN-136-2026-11-26.md`, "Rerun"). The copy's core is
0.8.15. All 15 runs again (`runs-200k-v2`): **all 15 pairs identical**. q02's ends moved with its random numbers: Easy
lost at 77,880 (was 61,804), Normal 29,836 (was 45,796), Hard 45,712 (was 29,880). Every other run ends as above.

## Second rerun with the repair AI's reach and dock test fixed (OP2Lua 0.8.16), same day

q02, q03 and q04 now pick a repairer as their DLLs do: out to the enumerator's `0x80000` (about 22.6 tiles, not 8),
skipping a ConVec on a Structure Factory's dock by the first unit on that tile (`game.units_closest`'s distances and
`game.units_at` in the Lua, TethysAPI's enumerators in the C++; the cause is in `HARNESS-RUN-136-2026-11-26.md`,
"Second rerun"). The copy's core is 0.8.16. All 15 runs again (`runs-200k-v3`): **all 15 pairs identical**. q02's
ends moved: Easy lost at 77,916 (was 77,880), Normal 29,952 (was 29,836), Hard 32,768 (was 45,712). Every other run
ends as above.

## Third rerun with q02's south raid area unwrapped (OP2Lua 0.8.17), same day

q02's rectangles now go to the game as the DLL gives them (`{ x1, y1, x2, y2, raw = true }` in the Lua, a plain
`MapRect` in the C++). Before, the south raid area, which runs past the bottom of q02's 64-row map, was wrapped into a
three-row strip and never fired. The cause is in `HARNESS-RUN-136-2026-11-26.md`, "Third rerun". The copy's core is
0.8.17. All 15 runs again (`runs-200k-v4`): **all 15 pairs identical**. q02's ends moved: Easy lost at 110,036 (was
77,916), Normal 29,952 (unchanged), Hard 31,652 (was 32,768). Every other run ends as above.

## Fourth rerun with fed q03's attack wave, build orders, tile check and group removal fixed (OP2Lua 0.8.18), 2026-11-27

q03's wave size starts at 5, as the DLL's static initializer sets it. The RoboMiner's and Tokamak's build orders go
as op2extra's `IUnit::Build` sends them (Lua `unit:build_raw`, C++ `Ren::BuildRaw`). The tile event finds units with
the game's `LocationEnumerator`. A unit is taken out of a group only when the game has it there (Lua `unit.group_id`,
C++ `scGroupIndex_`). The causes are in `HARNESS-RUN-136-2026-11-26.md`, "Fourth rerun". The copy's core is 0.8.18
(`.before-0.8.18` is 0.8.17). All 15 runs again (`runs-200k-v6`): **all 15 pairs identical**. Every run ends as in
the third rerun; fed q03 Easy runs to 200,000, Normal is lost at 73,480, Hard at 65,544.

## Fifth rerun with fed q03's groups, kit ConVecs and exit as q03.dll's (OP2Lua 0.8.19), 2026-11-27

A take is the game's `TakeUnit` alone and the group mover walks the live list with guarded removals, as q03.dll's do
(Lua `group:walk`, `group:remove_unit_guarded`; C++ `__try`); Plymouth's kit ConVecs are made with their kits; the
exit calls `DoDeath` after the poof (Lua `unit:do_death`). The causes are in `HARNESS-RUN-136-2026-11-26.md`, "Fifth
rerun". The copy's core is 0.8.19 (`.before-0.8.19` is 0.8.18). All 15 runs again (`runs-200k-v7`): **all 15 pairs
identical**, no crash. Every run ends as before.

## Sixth rerun with q04 traced from 5,000, 2026-11-27

q04's escort Scouts are made unlit, the leg's tile check uses `LocationEnumerator`, the kept Scouts are checked with
`IsLive` alone and cleared when found dead (as the game's `Unit::IsLive` does), q04's rectangles are raw (OP2Lua
0.8.17's `{ ..., raw = true }`, a plain `MapRect` in the C++), and a take is `TakeUnit` alone. The causes are in
`HARNESS-RUN-136-2026-11-26.md`, "Sixth rerun". q04 again (`runs-200k-v8`): **all three identical**, no crash; it
runs to 200,000 at every difficulty, as before.

## Seventh rerun with every kept unit checked as the DLLs check it, 2026-11-27

Each kept unit the DLLs check with the game's `Unit::IsLive` is checked with it alone and forgotten once found dead, as
`IsLive` clears the DLL's `Unit` (q01's repair ConVec; q03's kit ConVecs, salvage truck, GORF and Evac; q04's
Garages, codes building and RPG lab). The causes are in `HARNESS-RUN-136-2026-11-26.md`, "Seventh rerun". All 15 runs
again (`runs-200k-v9`): **all 15 pairs identical**, no crash. Every run ends as before.

## Eighth rerun with Mining 3 set up as q03.dll sets it up, 2026-11-27

q03's third mining group is set up with the first unit on its mine's and smelter's tiles, kept while the tile is empty,
and its trucks counted by class, as q03.dll does (only the smelter's type is still checked). The cause is in
`HARNESS-RUN-136-2026-11-26.md`, "Eighth rerun". All 15 runs again (`runs-200k-v10`): **all 15 pairs identical**, no
crash. Every run ends as before.

## Tenth rerun with q04's unit parts made as q04.dll makes them, 2026-11-27

q04's unit parts are left as a wreck with tech 0 through the game's own `CreateWreck` (C++ `Ren::CreateWreckRaw`, Lua
OP2Lua 0.8.20's `game.create_wreckage_raw`); TethysAPI's `Game::CreateWreckage` made none. The cause is in
`HARNESS-RUN-136-2026-11-26.md`, "Tenth rerun". The copy's OP2LuaCore is 0.8.20 (0.8.19 kept as
`.before-0.8.20`). All 15 runs again (`runs-200k-v11`): **all 15 pairs identical**, no crash. Every run ends as before
(none of them destroys the factory).

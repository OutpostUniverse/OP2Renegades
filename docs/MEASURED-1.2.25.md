# Renegades 1.2.25: measured against the originals

How closely the remade missions play Eddy-B's originals, and how closely the C++ and Lua missions play each other,
measured in the real game. The detailed run logs are in [`cpp/test/`](../cpp/test/) (`HARNESS-RUN-*.md`).

## How it was measured

[OP2TestHarness](https://github.com/TethysGame/OP2TestHarness) runs Outpost 2 headless and records telemetry. Every
100 ticks it writes down every unit (id, owner, type, tile, hit points, command, cargo) and every player's stores,
colonists, morale, power and research. Two games are the same when every one of those records matches.

- **Nobody playing,** at Easy, Normal and Hard, with the same random seed (1), to tick 200,000 or the mission's end.
- **Against the originals:** on OPU 1.3.6, the version Renegades was made for, with Eddy-B's own `q01.dll`-`q04.dll`.
  Missions 2-4 of the original start from the campaign chain (the mission before ended as won); the remakes start from
  their built-in stand-in for a missing carry-over.
- **C++ against Lua:** on OPU 1.4.1 (and on 1.3.6 alongside the originals).
- **Consequences fed:** also run with the colony's food topped up every 500 ticks
  ([`cpp/test/q03-feed.txt`](../cpp/test/q03-feed.txt)), as unfed it starves within 10,000 ticks and most of the
  mission never happens.
- **Scripted events,** to reach code an unplayed game never does:
  - Raid with player 2's Vehicle Factory destroyed at tick 10,000 ([`q04-vf-kill.txt`](../cpp/test/q04-vf-kill.txt)):
    the unit parts' wreck, the wrecked Panther, the loss.
  - Relocation with Eden's Tokamak damaged at tick 5,200 ([`q01-tokamak-hit.txt`](../cpp/test/q01-tokamak-hit.txt)):
    Eden's repair ConVec.
  - Relocation won by script on Normal ([`q01-win.txt`](../cpp/test/q01-win.txt)), and Missions 2-4 started from real
    and hand-made carry-over files ([`cpp/test/carry/`](../cpp/test/carry/)).

## The C++ and the Lua missions

**Identical in every run.** At every difficulty, to 200,000 ticks or the mission's end, on OPU 1.4.1 and 1.3.6: every
record the same, the same end on the same tick. Also identical: from the carry-over files, fed Consequences through
the defection and escort, the scripted events above, and Relocation won by script, where both write the same
`q01.carry`, byte for byte.

## Against the originals

| Mission | Easy | Normal | Hard |
|---|---|---|---|
| Relocation (q01) | identical to its end (25,096) | identical to its end (17,164) | identical to its end (11,016) |
| Onslaught (q02) | identical until the remake loses (110,036) | identical until the remake loses (29,952) | identical until the remake loses (31,652) |
| Consequences (q03) | identical to its end (10,504) | identical to its end (9,992) | identical to its end (9,480) |
| Consequences, fed | identical to 200,000 | identical to its end (73,480) | identical to its end (65,544) |
| Raid (q04) | identical to 200,000 | identical to 200,000 | identical to 200,000 \* |

Ends are ticks; nobody plays, so most missions end lost. \* The original Raid can't start on Hard from the chain (its
Consequences ends with no Lynx for the player, and `q04.dll` fails without one), so it was given the same start the
remakes make: eight Microwave Lynx.

With the scripted events: Raid with the Vehicle Factory destroyed is identical to the loss on every difficulty
(10,076 / 10,076 / 10,080). Relocation with the Tokamak hit plays the same game and ends on the same tick; the one
difference is a value nothing reads: the original gives Eden's repair ConVec an RPG as its cargo, the remakes none.

Onslaught is the one mission that still parts from its original: it plays the same until the remake loses to its own
failure condition, where the original goes on.

## Compared with the first runs

The first of these runs, on the remakes as they stood on 2026-11-26 (1.2.21, never published here):

| Mission | Matched the original until |
|---|---|
| Relocation | its end (unchanged) |
| Onslaught | tick 100 |
| Consequences | its end (unchanged) |
| Consequences, fed | 12,900 / 14,400 / 14,500 |
| Raid | 5,000 (Hard not compared) |

What closed the gaps, all things the originals do that the remakes did differently: Onslaught's mining beacons made
as the original makes them (so the game's random numbers stay in step), the repair AI's reach and its skipping of a
ConVec at a Structure Factory, rectangles given to the game unwrapped, Eden's attack wave size and build orders in
Consequences, groups kept as the original keeps them, Raid's Scouts with their lights off, units the missions watch
forgotten when the original forgets them, and Raid's unit parts made with the game's own call. The changelog has the
list: [CHANGELOG.md](../CHANGELOG.md).

## Speed

In-game seconds for the whole run, Normal (original / Lua / C++): the C++ missions run at about the originals' speed,
the Lua ones at about half.

| Relocation | Onslaught | Consequences | Consequences, fed | Raid |
|---|---|---|---|---|
| 0.12 / 0.32 / 0.11 | 4.15 / 1.29 / 0.83 | 0.08 / 0.21 / 0.10 | 1.20 / 2.82 / 1.80 | 1.74 / 4.47 / 1.92 |

(Onslaught's original takes longer only because it runs to 200,000, where the remakes lose earlier.)

## What this doesn't show

- **A played game.** Nobody plays in these runs: orders, building and fights the player starts aren't covered.
- **Saved games**, loaded and played on.
- **Anything between two records:** a difference that comes and goes within 100 ticks isn't seen.

## Running it yourself

You need OP2TestHarness's game copy with Renegades installed, and the missions built (`cpp/build.py`):

```
cd cpp/test
python -I compare.py q01 --difficulty 0 1 2 --ticks 200000
python -I compare136.py OUT --ticks 200000
```

`compare.py` runs a C++ mission and its Lua one and compares them; `compare136.py` runs the original, the Lua and the
C++ on OPU 1.3.6 and compares each pair. See [`cpp/README.md`](../cpp/README.md).

# Findings

What Renegades' original DLLs do, worked out by reverse engineering and written in our own words: what each part
does, the data it keeps, and the addresses it lives at. The missions were remade from these pages, not from decompiled
code. The raw Ghidra output they were read from is in [`../decompile/`](../decompile/).

## The missions

Start here: one page per mission, each a full spec of what the original does at every difficulty, with the
addresses.

| Page | What |
|---|---|
| [`decompile/q01.md`](decompile/q01.md) | Relocation |
| [`decompile/q02.md`](decompile/q02.md) | Onslaught |
| [`decompile/q03.md`](decompile/q03.md) | Consequences |
| [`decompile/q04.md`](decompile/q04.md) | Raid |
| [`decompile/mission-framework.md`](decompile/mission-framework.md) | The framework all four are built on: the event system, triggers, groups and the carry-over |
| [`MISSIONS.md`](MISSIONS.md) | An overview of the four, from the DLLs' first runs |

## The rest of Renegades

| Page | What |
|---|---|
| [`decompile/renshell.md`](decompile/renshell.md) | `renshell.dll`, Renegades' own menu shell |
| [`decompile/op2mod-renshell.md`](decompile/op2mod-renshell.md) | `op2mod.dll`, the mod loader that set up the game for Renegades |
| [`decompile/op2extra.md`](decompile/op2extra.md) | `op2extra.dll`, the helper DLL the missions used for what the 1997 mission SDK can't do |
| [`DLLS.md`](DLLS.md) | What the DLLs do, found by running them outside the game |
| [`REN2RES.md`](REN2RES.md) | `ren2res.dll`, Renegades' in-game art, against the game's own `out2res.dll` |
| [`MUSIC.md`](MUSIC.md) | Renegades' music, and why the remakes don't bring it back |
| [`CRASH-LEADS.md`](CRASH-LEADS.md) | Places in the original DLLs that can crash the game, and what the remakes do about each |
| [`decompile/README.md`](decompile/README.md) | How the decompile was made |

How the remakes compare with the originals, measured in the game: [`../docs/MEASURED-1.2.25.md`](../docs/MEASURED-1.2.25.md).

Some pages are dated working notes and point at paths in the project's own tree (`../tools/`, `../runs/`, the Lua
remakes by their old names) that aren't in this repository.

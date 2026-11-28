# Outpost 2: Renegades

[![Build](https://github.com/OutpostUniverse/OP2Renegades/actions/workflows/build.yml/badge.svg)](https://github.com/OutpostUniverse/OP2Renegades/actions/workflows/build.yml)

![Renegades](https://renegades.outpostuniverse.org/img/logo.png)

**Outpost 2: Renegades** is a four-mission Plymouth campaign for Outpost 2, made by Eddy-B and the Renegades team in
2004-2006: *Relocation*, *Onslaught*, *Consequences* and *Raid*. Its source code was lost, and some of its missions
crashed. This repository holds the campaign remade for Outpost 2 with the Outpost Universe update (OPU 1.4.1), twice:
as C++ missions (the loader's default) and as [OP2Lua](https://github.com/leviathan400/OP2Lua) missions, which play
the same game.

- **Website and download:** https://renegades.outpostuniverse.org
- **Forum:** the Renegades board, https://forum.outpost2.net/index.php/board,33.0.html

## What's here

Release 1.2.25, file for file as its zip installs it (the zip's SHA-256 and every file's are in
[docs/FILES-1.2.25.md](docs/FILES-1.2.25.md); what changed in each release is in [CHANGELOG.md](CHANGELOG.md), how closely the missions play the originals in
[docs/MEASURED-1.2.25.md](docs/MEASURED-1.2.25.md), and the
earlier releases' files and hashes in [docs/FILES-1.2.19.md](docs/FILES-1.2.19.md), [docs/FILES-1.2.15.md](docs/FILES-1.2.15.md), [docs/FILES-1.2.11.md](docs/FILES-1.2.11.md), [docs/FILES-1.2.10.md](docs/FILES-1.2.10.md),
[docs/FILES-1.2.8.md](docs/FILES-1.2.8.md) and [docs/FILES-1.2.0.md](docs/FILES-1.2.0.md)). Every release's zip is in
[files/](files):

| Files | What |
|---|---|
| `OPU/Renegades.exe` | The Renegades loader: the campaign's menus in Renegades' own look. It starts each mission and follows the game. |
| `OPU/Renegades.dll`, `OPU/ren2res.dll` | The module that gives a Renegades game its own look (the "OP: RENEGADES" title, the R in the command pane), and Renegades' in-game art it uses. |
| `OPU/OP2LuaCore.dll` | The [OP2Lua](https://github.com/leviathan400/OP2Lua) runtime (0.8.20) the Lua missions need; saved games keep their scripts. |
| `OPU/op2launcher.exe`, `OPU/Launcher.dll` | Start a mission, or a saved game, straight from the loader (0.9.8). |
| `OPU/renegades/` | Renegades' menu art and texts (`renshres.dll`, `ren.vol`), the R (`renegmbl.raw`), the loader's background (`background03.png`), its texts in English, German, Spanish, French and Portuguese (`lang.en.ini`, `lang.de.ini`, `lang.es.ini`, `lang.fr.ini`, `lang.pt.ini`) and the install notes with the credits (`README.txt`). |
| `OPU/maps/Renegades/q01Cpp.dll` ... `q04Cpp.dll` | The four missions as C++ missions: Relocation, Onslaught, Consequences and Raid. The loader starts these unless its Preferences say Lua. |
| `OPU/maps/Renegades/q01Lua` ... `q04Lua` (`.dll`, `.lua`, `.placement.lua`) | The same four missions as OP2Lua missions. Each `.dll` is OP2Lua's mission DLL, the `.lua` its script (objectives, events, the computer player's AI) and the `.placement.lua` the units and structures it places at the start. |
| `OPU/maps/Renegades/Q01.MAP` ... `Q04.MAP`, `Q01.TEK` ... `Q03.TEK` | Renegades' own maps and tech trees, from the original campaign. |
| `OPU/maps/Renegades/ren228.wav` ... `ren234.wav` | Renegades' voice lines, played by the missions. |
| `module/` | Not in the zip: the source of `Renegades.dll` and how to build it ([module/README.md](module/README.md)). |
| `cpp/` | Not in the zip: the C++ missions' source, on [TethysAPI](https://github.com/OutpostUniverse/TethysAPI), how to build them and how they're tested against the originals and the Lua missions ([cpp/README.md](cpp/README.md)). |
| `lua/` | Not in the zip: the Lua missions as they ship (DLL, script, placement), Renegades' voice lines, and how the missions were remade ([lua/README.md](lua/README.md)). |

The release has no `outpost2.ini`, so the game's own settings stay as they are, and no `Renegades.ini`: the loader
writes its settings on its first start, so unzipping a newer release over an older one keeps your campaign. The Lua
missions' scripts are plain Lua: open a `.lua` file to see how a mission is set up and what it does.

## Playing

1. You need Outpost 2 with OPU 1.4.1.
2. Download the release zip from the [website](https://renegades.outpostuniverse.org) and unzip it into your
   Outpost 2 folder (the one holding `Outpost2.exe` and the `OPU` folder), keeping the folders. Copying this
   repository's `OPU` folder there does the same, with an empty `OPU\logs` folder added (Git keeps no empty folders),
   where the missions write their logs.
3. Start `OPU\Renegades.exe`.

The first start registers the module with OPU (two lines in `OPU\outpost2.ini`); it only acts on a game the loader
starts. The loader shows Renegades' own menus, prologue, briefings, objectives and story. It starts each mission at
the difficulty you picked, follows the game, records the result and moves the campaign on after a win; each mission
after the first starts from what you won the one before with. `Renegades.exe /select` picks any one mission.

The loader speaks English, German, Spanish, French and Portuguese: your Windows language on the first start if it has it,
else English; change it in its Preferences. To translate it, copy `OPU\renegades\lang.en.ini` to
`lang.<code>.ini` and translate the quoted texts.

The loader opens with its new background, sized to fit your screen. For the original look, Renegades' own picture in
a smaller window, set `ClassicBackground=1` in `OPU\renegades\Renegades.ini`.

The loader starts the C++ missions. To play the Lua ones, pick them in its Preferences ("Missions"); both kinds read
and write the same carry-over files, so a campaign can switch from one mission to the next.

To update, unzip the new release over the old one.

## The remakes

Each mission was remade from what the original does, measured by running both in the real game, not from its lost
source:

- Run side by side with the originals in Outpost 2 1.3.6, nobody playing, every unit and colony value is the same
  every 100 ticks, at every difficulty: to the end of **Relocation** (q01) and **Consequences** (q03), to tick 200,000
  in **Raid** (q04), and in **Onslaught** (q02) until the remake loses on its own.
- The C++ and the Lua missions play the same game, tick for tick, at every difficulty.

Renegades' own in-game menu shell doesn't run on OPU 1.4.1; the loader takes its place.

## Credits

Outpost 2: Renegades was made by **Eddy-B** (copyright 2004-2006), with, from its own credits:

- mission programming: Eddy-B; additional coding: Hooman, Hacker and Cynex;
- map designs: TH300;
- additional graphics: MoogleKupoHax, Shuffles and Freeza-CII;
- novella: Gwyned;
- beta-testing: Mez, Leviathan, TH300, Baikon, PlayingOP, Invictus, op2Hacker, ZigZagJoe, Gwyned and wizisi.

The C++ and Lua remakes are by Leviathan, written with AI assistance under Leviathan's direction; so are the loader,
the module, the tools and these docs. Outpost 2: Divided Destiny is by Dynamix and Sierra; the Outpost Universe update (OPU) is by the
Outpost Universe community.

Questions, bug reports and play-test notes are welcome on the
[Renegades forum board](https://forum.outpost2.net/index.php/board,33.0.html).

## Helping

Renegades is a community effort. [TODO.md](TODO.md) lists what's planned and where help is welcome: play testing,
the open questions about the missions, new art, translations and the loader. Say what you think, or what you'd like to
take on, on the forum board.

![Renegades](https://renegades.outpostuniverse.org/img/space.png)


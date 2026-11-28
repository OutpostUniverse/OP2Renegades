# Raw decompiler output

This folder is the raw output of a Ghidra pass over the original mission DLLs (`q01.dll`-`q04.dll`, in
[`original/`](../original/)), as the tool wrote it, unedited:

| File | What |
|---|---|
| `decompiled.c` | Ghidra's pseudo-C of every function |
| `disassembly.txt` | the disassembly |
| `functions.tsv`, `exports.tsv`, `imports.tsv`, `strings.tsv` | the DLL's functions, exports, imports and strings |

It's here for reference: machine output with Ghidra's names, not readable source, and not what the remakes were
written from.

**What each mission does, worked out from it and measured in the game, is in [`findings/`](../findings/)**: one page
per mission in [`findings/decompile/`](../findings/decompile/) (`q01.md`-`q04.md`, with the addresses), the event
system they share in [`mission-framework.md`](../findings/decompile/mission-framework.md), and how the remakes compare
with the originals in [`docs/MEASURED-1.2.25.md`](../docs/MEASURED-1.2.25.md).

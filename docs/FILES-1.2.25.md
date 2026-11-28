# Renegades 1.2.25: files and hashes

Every file in the release zip, `Outpost2-Renegades-1.2.25.zip`, with its size and SHA-256, so a copy can be checked
against the release.

| Zip | Size | SHA-256 |
|---|---:|---|
| `Outpost2-Renegades-1.2.25.zip` | 14,113,073 | `bab40851ecb65cb357e6bebe26506cbecf9defc948a2139aaf448b360bbc4e7d` |

The zip holds 47 files (32,426,637 bytes) and one empty folder, `OPU/logs/`, where the missions write their
logs. It unzips into the Outpost 2 folder. It has **no `outpost2.ini`** and **no `Renegades.ini`**: the game's own
settings file is left as it is, and the loader writes its `Renegades.ini` on its first start, so unzipping it over
an older release keeps the campaign. The loader adds its lines to `OPU\outpost2.ini` when it runs (the module's
registration, and before each mission IntroAVI=0, CheckForUpdates=0 and ShowUnitHPBars=0).

`Renegades.exe` and `Renegades.dll` carry version 1.2.25.0; `OP2LuaCore.dll` is OP2Lua 0.8.20; `op2launcher.exe` and
`Launcher.dll` are 0.9.8. Compared with 1.2.19, these files changed: `OPU/Launcher.dll`, `OPU/maps/Renegades/q01Cpp.dll`, `OPU/maps/Renegades/q01Lua.dll`, `OPU/maps/Renegades/q01Lua.lua`, `OPU/maps/Renegades/q01Lua.placement.lua`, `OPU/maps/Renegades/q02Cpp.dll`, `OPU/maps/Renegades/q02Lua.dll`, `OPU/maps/Renegades/q02Lua.lua`, `OPU/maps/Renegades/q02Lua.placement.lua`, `OPU/maps/Renegades/q03Cpp.dll`, `OPU/maps/Renegades/q03Lua.dll`, `OPU/maps/Renegades/q03Lua.lua`, `OPU/maps/Renegades/q03Lua.placement.lua`, `OPU/maps/Renegades/q04Cpp.dll`, `OPU/maps/Renegades/q04Lua.dll`, `OPU/maps/Renegades/q04Lua.lua`, `OPU/maps/Renegades/q04Lua.placement.lua`, `OPU/maps/Renegades/README.txt`, `OPU/op2launcher.exe`, `OPU/OP2LuaCore.dll`, `OPU/Renegades.dll`, `OPU/Renegades.exe`, `OPU/renegades/lang.de.ini`, `OPU/renegades/lang.en.ini`, `OPU/renegades/lang.es.ini`, `OPU/renegades/lang.fr.ini`, `OPU/renegades/lang.pt.ini`, `OPU/renegades/README.txt`.
`.gitattributes` keeps Git from changing any file's line endings, so a copy from this repository hashes the same.

## `OPU/`: the loader, the module and what they use

| File | Size | SHA-256 |
|---|---:|---|
| `Launcher.dll` | 181,760 | `c21c56cb8a1a0ed6b9ac9a0206326cfb0c5625a1992ed6fd971ab64c0158e9bc` |
| `op2launcher.exe` | 146,432 | `6db2258d0105efb17bd3c97661c9ba8fef93a18940afb5d3d2b65f55547b2fca` |
| `OP2LuaCore.dll` | 3,293,696 | `da18ddd8dd7664954f49feeffccb77ea8c361433396ed0675f0a098c139e00ab` |
| `ren2res.dll` | 526,848 | `9cc5c63a9867ec97659b1ba4fb5ebd9e758fc71d61fdf15e2a7c1729054bc2ba` |
| `Renegades.dll` | 165,376 | `3ebeefb4e972b94477377cb729761433499af11b2de96bd580984dad8f514e2a` |
| `Renegades.exe` | 17,068,544 | `849efb3a7de9651ec68d0de9b8367616533b125f8ad16689a6c23495919b8b49` |

## `OPU/renegades/`: Renegades' menu art and texts, the loader's background and its texts in five languages

| File | Size | SHA-256 |
|---|---:|---|
| `background03.png` | 2,358,376 | `aa0a643cfe733345a995de68bc070791ccb9a6e7c1c62e7ca805fa4b96fdf49c` |
| `lang.de.ini` | 6,215 | `7d2a7f5d900c0d864bc4f332943b5ea3908fa81fb53985a894a8c0f6fc8e0b3a` |
| `lang.en.ini` | 6,028 | `78ab4d595790a9d4d1e581d0150f8cad6a65de070d48c12d6ee688b2f7e8387f` |
| `lang.es.ini` | 6,261 | `0049a811cb13c06c3878d8f12e72b474d247ea417d6eca8f615169819a70584a` |
| `lang.fr.ini` | 6,525 | `e40b3038927cccb23e8ca4345925406e33eee311e5d1f00d592db407424508ee` |
| `lang.pt.ini` | 6,233 | `82203356925d1229cf077620efedced6a518f9b65fdfc89b8e9939f95231c77f` |
| `README.txt` | 4,327 | `1328597084ce31c385772f3d774667dd25c421a46c1ce4f4aa39fd8d6e46a524` |
| `ren.vol` | 68,974 | `78f48d149a536b003adce4093f9c3826ff063d4dbe131403833a7d2bd4769068` |
| `renegmbl.raw` | 29,484 | `0be5fd7015c85e80e15271e6649083bef33782302586cf260f228a9e7c90f2ee` |
| `renshres.dll` | 3,080,192 | `05834c8be1d6d9af02102de4a482bcf55d022eed6757c84dad5e19fae7dcd01b` |

## `OPU/maps/Renegades/`: the four missions (in C++ and in Lua), their maps, tech trees and voice lines

| File | Size | SHA-256 |
|---|---:|---|
| `Q01.MAP` | 64,725 | `dcb45b27f905468c5f1d337863aed44e133560ad6585183a864b253b4112aedd` |
| `Q01.TEK` | 16,998 | `5f806715820163a899ea255778768c39b8b8df9612e3a3c6e3ac00d08aee5ff0` |
| `q01Cpp.dll` | 880,128 | `e9fb591f6edaea4014499124769f2cb8b3cc95d9d4b7f5ceb9ab15a6c2f5ac64` |
| `q01Lua.dll` | 109,056 | `28db29f0c36d23dd61924795d9934ccb81463212bae4a4c9c192c7561dbf52d2` |
| `q01Lua.lua` | 33,051 | `aae62b7be19ba9fd437620986efd89c6ae725ea14b5d095e5d3db5ef91c9fa7e` |
| `q01Lua.placement.lua` | 3,225 | `da831c89ee972225aa20b8328c6f9268c628dd4a51190a5738192771194a93cf` |
| `Q02.MAP` | 97,493 | `936692e0e94695203e50a1afc7b1810cd581237d0e3ca2b8ea14396fabe91953` |
| `Q02.TEK` | 22,365 | `7743759ef62aee756b1dba3794e46b7be2c1ee63752d6de1181c062291ad4a3b` |
| `q02Cpp.dll` | 1,044,992 | `417c0a77c1a66595f3cd5b5d1f4f96d224e34a845275f76222c9aa1c040ad14f` |
| `q02Lua.dll` | 109,056 | `3244f50a6107cb5e6e98e79cdf514982f50d39d809961eb9bcbdfd8c4f455538` |
| `q02Lua.lua` | 110,718 | `0d85bd057a9f3734674606e9cc852342cc543c1cc10facf4ee3ab9888cd4448a` |
| `q02Lua.placement.lua` | 759 | `19e34df1c84e5165f7ecec8f2e7603d3b3c829a60e1fc72003c301b481b5cac2` |
| `Q03.MAP` | 97,493 | `53756fb22a1f42a437a4d2bd11f4a5a6b90a69130ad3b170b7a2567e790bf019` |
| `Q03.TEK` | 32,999 | `f574c27419d7918a90fe5a6a4be0199f80cabad6be3fdcb6bce48d99fbd5ac85` |
| `q03Cpp.dll` | 1,089,024 | `292d4c5f597bfd8ecf0bcd8bc65ca909b8ca4d6bd446e0e340946799a7f57669` |
| `q03Lua.dll` | 109,056 | `ef5d19177e13a27ece47a4db57b11b03b999057647019a997557023c1f943c69` |
| `q03Lua.lua` | 109,756 | `f0a5d32be8a92316aa4cb0b777f0db91c4d0d9752aa7e6f8006c96740185e3e6` |
| `q03Lua.placement.lua` | 4,106 | `1bbb20e6a53a27165835190b4f751fd7399aa71936fa4e028da487ca1100a958` |
| `Q04.MAP` | 128,599 | `7752c27c6e7ba41c5ab5468037ca7cedb1c57cfe2b5f68fe952ae890f350cb21` |
| `q04Cpp.dll` | 978,944 | `cce382b3b3255361c1be49ad06ccc0a3b55d09eb52573e622115f1c0f6d588b6` |
| `q04Lua.dll` | 109,056 | `73f6ebce1739e39c652e225a20e85feb6bf7f99553579d4ae9f978438cf0c40c` |
| `q04Lua.lua` | 71,400 | `42c4089331043d9ce8b54aa9975ab01f82cab1954eae6bf0f96feecf26f32b08` |
| `q04Lua.placement.lua` | 5,044 | `71a965b615f64139fe6d78c4310e9bb1c9119ec623e60af21f112ef660213fdf` |
| `README.txt` | 895 | `449e26505d546c4aed55bc8da2cd5200fac80bbdbb4a00354e818224256e16bb` |
| `ren228.wav` | 34,488 | `7217576d1b51d34bf5a529abcdcdcb81e3459ad72073875d5001be8709eee1b9` |
| `ren229.wav` | 55,890 | `b6aaee49006407c8c4453263b0b5ac463d86d1c59c34510271c22bde1cbc13dc` |
| `ren230.wav` | 38,014 | `618209cb150dafa8c7e96395e34f1a64898040aad4c4ff0b322a1a9b5b1beff1` |
| `ren231.wav` | 26,172 | `ed785090a9bdacfd78bb529eaa2d6191d6c20537568d7db6811b31b40ffde064` |
| `ren232.wav` | 43,950 | `8c6fdae55161a6f2728bd7384981eed8a15eff8b4f8ac1fb89d2802ebf558657` |
| `ren233.wav` | 20,098 | `a52d4651b8a0a3a56bf658a553a03a8f2147ddf200cc96e25c94fde7436d37eb` |
| `ren234.wav` | 23,816 | `ae8539f249ed82b5bce90e868790abe8a8adc8596995e542b80f6abfefc6b4c8` |

## Checking a copy

[`SHA256SUMS-1.2.25.txt`](SHA256SUMS-1.2.25.txt) lists the same hashes in the form `sha256sum` reads, with paths from the
Outpost 2 folder. From this repository's root, while it holds 1.2.25:

```
sha256sum -c docs/SHA256SUMS-1.2.25.txt
```

From an Outpost 2 folder, give the list's own path: `sha256sum -c path/to/SHA256SUMS-1.2.25.txt`.

In PowerShell, one file at a time:

```
Get-FileHash OPU\Renegades.exe -Algorithm SHA256
```

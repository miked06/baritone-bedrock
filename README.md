<h1 align="center">Baritone Bedrock</h1>

<p align="center">
  <b>The <a href="https://github.com/cabaletta/baritone">Baritone</a> pathfinding bot, ported to Minecraft Bedrock Edition for Windows.</b><br>
  Walk, mine, build, farm, explore and fly with an elytra — automatically, from chat commands.
</p>

<p align="center">
  <a href="https://miked06.github.io/baritone-bedrock-website/"><b>Website</b></a> ·
  <a href="https://github.com/miked06/baritone-bedrock/releases/latest"><b>Download</b></a> ·
  <a href="docs/COMMANDS.md"><b>Commands</b></a> ·
  <a href="docs/SETTINGS.md"><b>Settings</b></a>
</p>

<p align="center">
  <a href="https://github.com/miked06/baritone-bedrock/actions/workflows/build.yml"><img alt="Build" src="https://github.com/miked06/baritone-bedrock/actions/workflows/build.yml/badge.svg"></a>
  <a href="COPYING.LESSER"><img alt="License: LGPL-3.0" src="https://img.shields.io/badge/license-LGPL--3.0-blue.svg"></a>
  <img alt="Minecraft Bedrock 26.71" src="https://img.shields.io/badge/Minecraft%20Bedrock-26.71-green.svg">
  <img alt="Platform: Windows x64" src="https://img.shields.io/badge/platform-Windows%20x64-lightgrey.svg">
  <img alt="C++23" src="https://img.shields.io/badge/C%2B%2B-23-orange.svg">
</p>

---

Baritone Bedrock runs in Minecraft Bedrock for Windows. Use chat commands to navigate and automate in-game tasks. The optional Windows control panel shows the bot's status and a map of the area around the player.

> [!IMPORTANT]
> **Supported game version: Minecraft Bedrock 26.71 for Windows** (package `1.26.7101.0`).
> The DLL checks the package version before installing hooks and refuses unsupported builds. Other versions need updated signatures, offsets and calling conventions (see [Updating to a new game version](docs/DEVELOPMENT.md#updating-to-a-new-game-version)).

> [!WARNING]
> Using a bot on a multiplayer server may be against its rules and can get you banned. This project is meant for singleplayer worlds and servers that allow it.

## Features

| | |
|---|---|
| 🧭 **Pathfinding** | A* over the real world with Baritone's movements: walk, sprint, ascend, descend, fall, diagonal, pillar, parkour, including experimental offset jumps, low ceilings and narrow landings, ladders, swimming, breaking and placing blocks on the way. Long trips are planned in segments, through chunks remembered in a long-distance cache. |
| ⛏️ **Mining** | `#mine diamond` finds ores (loaded chunks + cache), mines them and picks up the drops. When no target is known, it branch-mines for underground blocks and searches at the surface for blocks such as logs and sand. `#mine wood` matches natural logs, wood blocks and Nether stems. |
| 🏗️ **Building** | `#build` loads `.mcstructure`, `.schem` (Sponge), `.litematic` and `.schematic` files, converts Java block names to Bedrock and reproduces block orientation (stairs, logs, slabs, furnaces, chests...). `#sel` builds boxes, walls, spheres and cylinders. |
| 🌾 **Farming & animals** | `#farm` harvests ripe crops, replants, uses bone meal and picks everything up; `#breed`/`#animals` breed and harvest animals while keeping a minimum population, `#trees` fells and replants, `#harvest` works sugar cane, bamboo, cactus, pumpkin and melon, and `#fish` fishes from nearby water without moving. |
| 🏭 **Production** | `#gather` mines every material of the loaded schematic and deposits it at registered chests; `#craft auto`/`#produce` recursively craft items through the game's own recipe book (tabs selected automatically), `#smelt`/`#workshop` run furnaces, and `#repair` fixes tools at an anvil/grindstone or by mending. Enchanting-table and villager-trade automation is partially supported on 26.71 (see [Commands](docs/COMMANDS.md)). |
| ⛏️ **Excavations** | `#quarry` clears a selected area top-down while preserving an access ramp; `#mining plan/start vein\|tunnel\|branch` surveys and excavates bounded mining layouts, with clean preflight refusals. |
| 🪂 **Elytra** | `#elytra` plans a 3D flight path, steers by simulating the elytra physics, fires rockets when needed, swaps a worn elytra and lands safely. |
| 💧 **Water bucket clutch** | Falls of up to 20 blocks are planned with a water bucket: the bot places the water just before landing and picks it back up. |
| 👣 **Follow, explore, more** | `#follow`, `#explore`, `#tunnel`, `#surface`, `#axis`, `#click`, `#come`, waypoints (`#wp`, automatic `death` and `bed` waypoints), `#find`... |
| 🎨 **Rendering** | The path, the goal, the blocks to break or place and the selections are drawn in the world with the game's own renderer. `#highlight` outlines chosen block types through walls, and entity boxes only appear for the active process's targets. |
| 🤖 **Automation** | Registered storage (`#storage`, `#restock`, `#loadout`), persistent tasks and workflows (`#task`, `#workflow`), a survival assistant (`#survival`: eat, retreat, resupply), tool maintenance (`#maintenance`) and anti-AFK hopping (`#afk`). `#history undo` restores blocks the bot changed. |
| ⚙️ **Settings** | Java user-setting names, platform-specific defaults where needed, named profiles and persistence. See [docs/SETTINGS.md](docs/SETTINGS.md). |
| 🧱 **Schematic preview** | Built-in Bedrock alternative to an open Schematica/Litematica placement: load, preview, move, rotate, mirror, select layers, count materials and build. See [docs/SCHEMATICS.md](docs/SCHEMATICS.md). |

## Getting started

### Requirements

- Windows 10 or 11, x64.
- Minecraft Bedrock **26.71** (package `1.26.7101.0`, the Microsoft Store / Xbox app version).
- A compatible DLL injector.

### Install

1. Download `BaritoneBedrock.dll` from the [latest release](https://github.com/miked06/baritone-bedrock/releases/latest), or [build it yourself](docs/BUILDING.md).
2. Start Minecraft and open a world.
3. In Minecraft's settings, turn off **"Pause game when focus is lost"**. Otherwise the world (and the bot) stops whenever you switch windows.
4. Inject `BaritoneBedrock.dll` into `Minecraft.Windows.exe` with your injector.
5. A console window titled *Baritone Bedrock* opens, and the chat shows `[Baritone] Loaded. Type #help for a list of commands.` once the bot is ready.

For a desktop view of the bot's status and map, run `BaritoneControlPanel.exe` from the same release after the DLL has loaded.

Type commands in the chat, starting with `#`. They are handled locally and never sent to the server. `#unload` stops the bot cleanly and leaves the game running (soft unload — restart Minecraft to load a different build).

> [!NOTE]
> All built-in messages, command help, notifications and diagnostics are in English.

### First commands

```text
#goto 100 64 -300          walk to a position (~ for relative: #goto ~10 ~ ~)
#goto crafting_table       walk to the closest crafting table
#mine 32 diamond           mine 32 diamonds and pick them up
#follow player Steve       follow a player
#breed cow 3               breed cows until 3 babies are born
#fish                      fish from the nearest water
#build house.mcstructure   build a schematic from the schematics folder
#elytra 2000 -500          fly there with an elytra and fireworks
#stop                      stop everything
#help                      list every command
```

See the full list in **[docs/COMMANDS.md](docs/COMMANDS.md)**.

### Files

Everything the bot writes is in `%LOCALAPPDATA%\BaritoneBedrock\`:

| Path | Content |
|---|---|
| `log.txt` | The log of the last session (attach it to bug reports) |
| `settings.txt` | The settings you changed, loaded on every injection |
| `profiles\` | Named settings profiles (`#profile save/load`) |
| `waypoints\<world>.txt` | Waypoints of each world |
| `schematics\` | Files for `#build` |
| `cache\<world>\dim<n>\` | The long-distance cache (2 bits per block) |

## Documentation

| | |
|---|---|
| [Commands](docs/COMMANDS.md) | Every command with its arguments and examples |
| [Settings](docs/SETTINGS.md) | All settings, their defaults and meaning |
| [Automation modules](docs/MODULES.md) | Storage, workflows, farming, portals and related tools |
| [Windows automation](docs/WINDOWS_NEXT.md) | Production, the control panel, rail routes and validation |
| [Schematics](docs/SCHEMATICS.md) | Loading, previewing and building structures |
| [Differences with Baritone Java](docs/PARITY.md) | What works the same, what differs on Bedrock and why |
| [Feature ideas](docs/FEATURE_IDEAS.md) | Prioritized list of features that could be added next |
| [Troubleshooting](docs/TROUBLESHOOTING.md) | Common problems and how to fix them |
| [Building](docs/BUILDING.md) | Compiling the DLL and running the tests |
| [Architecture](docs/ARCHITECTURE.md) | How the bot is organized and how it talks to the game |
| [Development](docs/DEVELOPMENT.md) | Dev tools, reverse engineering notes, updating to a new game version |
| [Changelog](CHANGELOG.md) | What changed in each version |
| [Contributing](CONTRIBUTING.md) | How to report bugs and send changes |
| [Documentation archive](docs/archive/README.md) | Historical audits, comparisons and validation notes |

## How it works, in short

The DLL hooks a few functions of the game (tick, input, camera, chat, rendering) with [MinHook](https://github.com/TsudaKageyu/minhook), found by byte signatures with [libhat](https://github.com/BasedInc/libhat). Every tick it copies the chunks around the player into a snapshot that the pathfinder reads on its own thread. The bot then plays like a player would: it presses keys, turns the camera, clicks, and uses the game's own functions to break and place blocks — so the server sees normal player actions.

The pathfinding core (`src/baritone/`) does not depend on the game at all and is covered by offline tests on simulated worlds. More in [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Credits

- [**Baritone**](https://github.com/cabaletta/baritone) by cabaletta and contributors — the original bot this project ports. Its design, algorithms, costs and settings are reproduced here.
- [**Latite Client**](https://github.com/LatiteClient/Latite) — reference for many of the game signatures and SDK layouts.
- [**MinHook**](https://github.com/TsudaKageyu/minhook), [**libhat**](https://github.com/BasedInc/libhat), [**EnTT**](https://github.com/skypjack/entt) — hooking, signature scanning and the game's ECS layout.

## License

Baritone Bedrock is free software under the **GNU Lesser General Public License v3.0**, like Baritone itself. See [COPYING.LESSER](COPYING.LESSER) and [COPYING](COPYING).

This project is not affiliated with, endorsed by or associated with Mojang Studios or Microsoft. "Minecraft" is a trademark of Mojang Synergies AB.

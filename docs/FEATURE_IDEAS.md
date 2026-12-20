# Feature ideas

Prioritized list of features that could be added to Baritone Bedrock next.
Effort is a rough size estimate (S/M/L/XL); items marked **blocked** need a
native function relocated in the current game dump first (see
[NATIVE_MODULE_NOTES.md](NATIVE_MODULE_NOTES.md)).

## P0 — finish what is already started

| Feature | Why / notes | Effort |
|---|---|---|
| Enchanting execution (`#enchant`) | Item/lapis deposits are server-confirmed, but the option list only fills through the screen's packet path (cereal dispatch, packet id 146) and is cleared by the next recalculation. Locating that handler would let the bot pick and confirm an option (`enchantResult` is already profiled). | M (RE) |
| Villager trade execution (`#trade`) | Discovery, offer deposits and restore work; execution needs offer selection plus the native trade action of the Trade2 controller, not yet located. Unblocks emerald/discount loops. | M (RE) |
| Villager cure loop | Depends on trade execution: buy weakness/splash potions, cure a zombie villager, then trade at the discounted rates automatically. | M |

## P1 — high-value gameplay

| Feature | Why / notes | Effort |
|---|---|---|
| Auto-totem / offhand management | Automatically keep a totem (or shield/food) in the offhand and swap a spare in before the current one pops. Bedrock-priority survival feature. | S |
| Shield block assist | Raise/lower the shield based on incoming projectiles/melee charge, respecting `manualAutoTool`-style user override. | S |
| Ender-pearl movement | Optional movement for `#goto`/parkour: throw a pearl across gaps or up ledges when the normal route fails, with damage-aware landing checks. | M |
| Death recovery | On respawn, offer (or auto-start) walking back to the `death` waypoint along the recorded return path, empty-handed if needed. | S |
| `#follow entity` filters by name/baby | Entity identifiers are reliable again on 26.71; extend follow/breed/farm targeting with custom-name and baby/adult filters. | S |
| Ice-boat highways | Boat movement on ice/water corridors as a pathfinding movement (`#vehicle` exists; add planned routes and dismount points). | M |
| Riptide/trident boost | Use charged tridents for water/elevator shortcuts during travel, when carrying one. | M |

## P1 — automation depth

| Feature | Why / notes | Effort |
|---|---|---|
| Chained production queues | `#produce` chains already; a visible queue editor (panel) for multi-step workshop orders across stations and sessions. | M |
| Storage category sorting | `#storage sort` exists; add named category maps (ores, food, wood...) per storage system with auto-label expectations. | S |
| Breeder-pen upkeep | `#breed` + `#animals harvest` exist; add a looping pen manager (feed refill from storage, baby grow-out wait, harvest, deposit). | M |
| Gentle/server-safe mode preset | One setting bundle (delays, no protected-zone edits, respect `protect`) for multiplayer servers that allow bots. | S |

## P2 — quality of life and parity gaps (see [PARITY.md](PARITY.md))

| Feature | Why / notes | Effort |
|---|---|---|
| Native chat Tab completion | Java inserts completions into the chat box; here `#complete` is a command. Needs the Bedrock chat-screen hook. | M |
| Cached-chunk ghost rendering | Translucent render of long-distance cache surfaces (`renderCachedChunks`/`cachedChunksOpacity` in Java) on a worker-built mesh. | L |
| Flight diagnostics overlay | Draw steering/raycast checks and swept gliding hitboxes like Java; helps tune `#elytra`. | M |
| Per-world settings profiles | Auto-load a named `#profile` per world/dimension instead of one global `settings.txt`. | S |
| Control-panel command palette | Fuzzy search, history and argument hints in the panel (extends `#complete`). | M |
| Path preview on the panel map | Show the planned route on the panel minimap before walking. | M |

## P2 — pathfinding expansion

| Feature | Why / notes | Effort |
|---|---|---|
| Minecart movement | Plan trips along registered `#rail` networks (board, ride, brake, dismount) as a first-class movement. | L |
| Crawling/swim squeezes | Enter 1-block-high gaps (crawl) and tight water passages where Java Baritone gives up. | M |
| Elevator planning | Bubble columns, scaffolding towers and trapdoor ladders as planned vertical shortcuts. | M |

## P3 — larger projects

| Feature | Why / notes | Effort |
|---|---|---|
| Bedrock terrain prediction for elytra | Java's `elytraNetherSeed`/`elytraPredictTerrain` need a Bedrock generator; the solver currently replans from observed chunks. | XL |
| Scriptable tasks | A small sandboxed scripting layer (Lua/Wren) exposing bot primitives, beyond the fixed `#task`/`#workflow` graphs. | XL |
| Multi-bot coordination | Several game instances sharing goals/storage through the pipe protocol. | XL |
| Structure training data | Learn per-server block costs (lag, protection denials) from `why` failure reasons to re-weight movements. | L |

## Not planned

- Blatant multiplayer cheating (kill-aura, aim assist for PvP, packet abuse):
  the bot deliberately plays through normal player inputs and server-confirmed
  actions only.
- Loading Java mod binaries (`#litematica`/`#schematica` are bridges to the
  built-in placement system, not the mods themselves).

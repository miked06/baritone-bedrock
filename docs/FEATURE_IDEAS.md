# Feature ideas

Prioritized list of features that could be added to Baritone Bedrock next,
taking into account what already exists (auto-eat, manual auto-tool, `#fish`,
`#gather`, `#produce`, partial `#trade`/`#enchant`, elytra flight, schematic
workspace, storage logistics, tasks/workflows...).
Effort is a rough size estimate (S/M/L/XL); items marked **blocked** need a
native function relocated in the current game dump first (see
[NATIVE_MODULE_NOTES.md](NATIVE_MODULE_NOTES.md)).

## P0 — finish what is blocked

| Feature | Why / notes | Effort |
|---|---|---|
| ~~Finalize `#enchant`~~ **Done (2026-12-20)** | Screen-path tap deposits (`handlePlaceAll` vt11) make the server send its option list; a guarded `recalculateOptions` detour preserves it until `enchantResult`. Options 1-3 verified live. See [NATIVE_MODULE_NOTES.md](NATIVE_MODULE_NOTES.md). | M (RE) |
| ~~Finalize `#trade`~~ **Done (2026-12-21)** | Offer selection (flat index at model+0x1A8 + `_createResult`), screen-path tap deposits and `performAutoTrade(tier,index)` verified live end to end (emerald -> empty_map). Single-ingredient offers only for now. See [NATIVE_MODULE_NOTES.md](NATIVE_MODULE_NOTES.md). | M (RE) |
| Villager cure loop | **Core implemented (2026-12-21), fully bot-driven conversion live-verified (2026-12-28)**: `#cure` finds the nearest zombie villager, splash-throws weakness (hold-release throw with continuous per-tick aim + hold renewal, released only when aligned within 3 degrees, aimed at the ground in front of it), feeds a golden apple at close range and waits for the type flip to `villager_v2` (conversion respawns the entity with a new runtime id — the process accepts that as success). The complete loop (find -> splash -> feed -> conversion -> `villager_v2` present) was verified in game with a freshly summoned zombie villager (weakness splash brewed by `#brew` in two stages). Buying potions automatically remains future work. Depends on trade execution (done). | M |

## P1 — survival & gameplay (big gain, reasonable effort)

| Feature | Why / notes | Effort |
|---|---|---|
| ~~Auto-totem / offhand management~~ **Done (2026-12-21)** | `#autototem`/`autoTotem` setting keeps a totem in the offhand (screen-path transfer to network slot 1, verified live), refilling after a pop. Shield/food offhand policies remain future work. | S |
| ~~Full death recovery~~ **Done (2026-12-22)** | `#deathrecovery`/`deathRecovery` setting: on respawn the bot walks back to the death waypoint, picks up the drops and equips the active loadout. Verified live end to end. | S |
| ~~Effect management~~ **Done (2026-12-22)** | `#autoeffects`/`autoEffects` setting: drinks milk to clear negative effects (unless a managed buff is up), fire resistance in the Nether, water breathing in water and night vision underground/outside the Overworld. Verified live for milk, water breathing (submerged, game focused) and night vision. MobEffects stride corrected to 0xA8 on 26.71. | S |
| ~~Auto-equipment~~ **Done (2026-12-22)** | `#autoequip`/`autoEquip` setting: wears the best armor by defense, then mending, then remaining durability (pieces are brought from the main inventory when needed and right-click equipped; a worn chest elytra is left alone). Verified live: full set equip, material upgrades, and main-inventory swap-in. | S |
| ~~Shield block assist~~ **Done (2026-12-22)** | `#shieldassist`/`shieldAssist` setting: raises the offhand shield (Bedrock shields only block from the offhand — verified live, main-hand never raises) against hostiles within 4.5 blocks and projectiles tracked incoming over consecutive ticks; moving the shield back to the main hand overrides until the threat clears, and auto-totem keeps offhand priority. Raise verified live in game (screenshot + logs); projectile-velocity raise implemented. | S |
| ~~Emergency escape~~ **Done (2026-12-22)** | `#emergencyescape`/`emergencyEscape` setting, a reflex layer above pathfinding: hops forward out of lava, swims to the surface when submerged too long, breaks cobwebs/powder snow while aiming at the trapping block, and places a block under a fast void fall. All five hazards verified live. | M |
| ~~Ender-pearl movement~~ **Done (2026-12-22, v1)** | `#pearl x y z` throws a pearl with a simulated ballistic aim (pitch scan, gravity/drag constants verified live: landed 1 block from target at 8 blocks, ~3 at 9-16), refuses lava/fire landings, and the teleport inherently resets fall distance. Pathfinder-integrated gap/cliff movements remain future work. | M |
| ~~Riptide / trident~~ **Done (2026-12-23, v1)** | `#riptide x y z` charges a trident like a bow (hold + release, as Bedrock requires) from water and launches the player with a simulated ballistic pitch scan; verified live (10-block boost landing ~2 blocks from target, early abort when no boost). Enchantment detection falls back to "any trident + real boost check" because 1.26 component enchantments are not visible in the legacy ench tag. Pathfinder-integrated water shortcuts remain future work. | M |
| Sleep & day cycle | Place/use a bed at night, manage respawn anchors in the Nether, and optionally wait for day instead of fighting the night. | S |
| ~~Advanced entity filters~~ **Done (2026-12-23)** | `#follow` accepts trailing `baby`/`adult`, `name:<text>` (custom name-tag name, best-effort component probe in `EntityInfo.customName`) and `dist:<n>` (per-command max distance) filters on every mode; `#breed`/`#animals` accept `name:<text>` to restrict feeding/harvest targets to named animals (`#animals list` shows custom names). Verified live in a flat world: adult-sheep follow approaches the target, the baby filter finds no target and stops, and `dist:` overrides are applied (the custom-name probe itself was not exercised with a named animal). | S |

## P1/P2 — automation & production

| Feature | Why / notes | Effort |
|---|---|---|
| ~~Rules / triggers engine (`#rule`)~~ **Done (2026-12-23)** | `#rule add <trigger> <action...>`: edge-triggered bindings evaluated every tick (10 s cooldown) — triggers `health<N`, `hunger<N`, `invfull`, `hostile[:dist]`, `item:`/`noitem:`; actions `eat` (forced eat cycle), `flee`, `stop`, `goto`, `deposit`. Verified live in a flat world (`invfull -> goto` walked the player to the target). Rules are per-session; the hunger trigger could not be exercised in Peaceful (hunger locked), and sleep was removed per user request so no night trigger exists. | M |
| ~~Craft from the storage network~~ **Done (2026-12-23)** | `#craft auto <station> <item> <count> supply <location>` routes through SupplyProductionProcess: missing ingredients are withdrawn from the registered storage location (trips included) before recursive crafting. Verified live in a flat world (oak logs withdrawn from a chest, 16 sticks crafted and confirmed). | M |
| Complete stations | `#brew` (brewing stand), `#smith` (smithing table: netherite upgrades + armor trims), `#stonecut`, `#loom`, `#cartography` — same registered-station + confirmed-action pattern as `#smelt`/`#repair`. **#smith completed and live-verified (2026-12-28)**: tap deposits through the smithing controller (vt 0x105F7FC0, vt11 0x65C6200, model slot 0 destinations), shared-UI receipt slots 51/52/53; result preview at controller+0xF0, native handleTakeAll take — diamond sword + netherite ingot + template -> netherite_sword confirmed end to end. **#stonecut implemented (2026-12-24), selection resolved (2026-12-26)**: stonecutter controller vt 0x105F80E0 / vt11 0x7E97F40, input tap receipt slot 3 reconciled live; recipe selection goes through the model vtable slot 11 (`0x7EB3D40`, stores the index at model+0x1A0) trialled over indices until the preview at controller+0x100 matches, take via handleTakeAll slot 10 — verified live (stone -> stone_bricks at trial index 6). **#loom completed and live-verified (2026-12-28)**: loom controller vt 0x105F5A30 / vt11 0x7E2FE30; banner + dye tap deposits server-confirmed (receipt slots 9/10); pattern selection via the controller's non-virtual `setSelectedPattern` (RVA 0x7E31F70, GUI/filtered index), preview at controller+0x110, native CraftLoom take via handleTakeAll — single and 2-repeat runs verified end to end. **#brew implemented and live-verified (2026-12-26)**: brewing-stand controller vt 0x105F5010 (base handlePlaceAll taps work), fuel/ingredient/bottle deposits server-confirmed (receipt offsets fuel network 11 +4, ingredient network 9 +0, bottles network 10 +1), brew wait on potionData, potion takes by raw transfer; 1- and 3-bottle batches verified end to end. **#cartography implemented and live-verified (2026-12-26)**: cartography controller vt 0x105F5130 (vt11 override taps), input/additional deposits server-confirmed (receipt offsets network 55 +12, 56 +13), preview at controller+0x1A8, native handleTakeAll take; clone verified end to end (filled_map + empty_map -> filled_map x2). All five stations complete. | M |
| Farm loop | **Implemented (2026-12-27), orchestration live-verified:** `#farmloop <chest> [radius] [waitSeconds]` repeats FarmProcess cycles (harvest + replant + pickup), deposits crop drops at a registered chest keeping a 64-item replant reserve of seeds/carrot/potato, then returns to the field (waiting for growth after empty cycles). Bone-meal/harvest clicks fixed and live-verified (2026-12-28): synthetic click releases now fire at the crosshair centre (they used the stale MouseDevice coordinates over the hotbar), and block-interact aims skip the random-look jitter — `#farm` bone-meals age-0 and aged wheat (game HitResult == crop at press time), harvests it, and replants. Note creative mode never consumes bone meal/seeds, so success is judged by growth/harvest, not stack counts. | M |
| Missing crops & farm actions | Nether wart, cocoa already in `#farm`. **Sweet berries + honey implemented (2026-12-29):** classifier gained sweet_berry_bush growth (mature 3) and bee_nest/beehive honey_level (mature 5); `#farm` now harvests ripe bushes (break), replants berries on open grass/dirt, and harvests full hives with shears/glass bottle when a campfire below calms the bees (per-hive attempt cooldown). Live-verified: bush harvest breaks the bush (creative drops nothing, so berry pickup/replant could not be confirmed in creative staging); the honey click fires on-target with shears but honeycomb production was not confirmed against a command-placed (bee-less) hive in creative. Also fixed in passing: `#farm` completion now waits a 3 s grace after the last action so snapshot/drops settle before pickup/replant. **Shearing/milking done (2026-12-29):** `#shear`/`#milk` AnimalProcess modes (shears/bucket auto-selected, per-animal cooldowns; verified live — wool collected, bucket filled). **Composter done (2026-12-29):** `#composter <loc>` clicks compostables into a registered composter (seeds first) and tracks production by bone-meal delta (the fill_level snapshot read is unreliable on this build; clicking a full composter with an item still harvests in Bedrock) until no compostables remain — verified live (bone meal produced and counted). **Kelp/mushrooms/chorus added (2026-12-30):** chorus columns are bottom-broken and replanted on end stone (verified live); small mushrooms are harvested and replanted on earthy supports; kelp harvests the top segment (reachable only when positioned over the column — from the shore the column itself blocks the ray to lower segments, so kelp stands may stall farm completion until reached by pathing). Egg collection works via `#collect`. | M |
| Breeding-pen management | **Implemented and live-verified (2026-12-29):** `#pen <species> <depositLoc> [babies] [keep] [radius] [growSeconds]` loops breed (newborn-counted) -> grow-wait (all babies grown, or timeout) -> harvest down to the kept adults -> deposit animal products (meat/leather/wool/eggs) at the registered chest. Verified live with cows: babies bred, adults harvested to the kept minimum, leather deposited, cycles repeating. Needs feed in the hotbar or `allowInventory` enabled for main-inventory feed. | M |
| Visible production queue | **Production steps implemented and live-verified (2026-12-29):** the persistent `#task` queue (per-world checkpoint, resume/pause/retry/configure) gained executable `smelt`, `fish` (catch-target session), `farm` and `collect` (picked-target) kinds plus add-validation for the existing produce/harvest/gather kinds, and the status feed now carries `task_text` (current kind + arguments) for the control panel. Verified live: goto -> fish 3 catches -> smelt 2 cod -> workflow complete. **Graphical queue editor added (2027-01-01):** the panel Automation page now lists the whole queue from the `task_queue` status field (index/status/task/attempts/reason), with kind/args add (goto/mine/wait/build shortcuts reuse the Dashboard fields), pending-task configure (timeout/retries) and remove (`#task remove <index>`, paused + pending only). Verified live: add/configure/remove via pipe, panel renders the queue rows, and resume runs goto -> wait -> workflow complete. The offline test target also links `src/core/Log.cpp` now (FishingProcess logger dependency). | M |
| Storage sorting by category | **Implemented and live-verified (2026-12-29):** `#storage sort <location> [category...]` orders groups by the given category sequence (ores, wood, food, blocks, tools, redstone, nature; first matching category wins per item, alphabetical within a group, uncategorized items last), on top of the existing merge/selection-sort moves; `#storage categories` lists them. Verified live: a mixed chest sorted to diamond, redstone (ores), bread (food), oak_log, stick (wood), iron_pickaxe (tools), dirt (blocks), wheat_seeds (uncategorized). | S |
| Farm collection loop | **Implemented and live-verified (2026-12-29):** `#collect [radius] [items...]` walks to matching drops within the radius of the start point, returns to the centre when the zone is empty and keeps scanning (new drops included) until `#collect stop`; unreachable drops are blacklisted for three minutes after a path failure. Verified live with Q-dropped items (targeting, radius exclusion and pickup counting confirmed). Note creative-mode item magnet pulls nearby drops straight back into the inventory, so staging drops for tests needs them thrown beyond magnet range. | S |
| Improved fishing | **Implemented and live-verified (2026-12-29):** `#fish [deposit <chest>] [cook <furnace> [threshold]] [trashjunk]` runs a Bot-driven session around FishingProcess: catches are counted by inventory delta (fish/junk/treasure, enchanted catches included), raw cod/salmon are cooked at the registered furnace via the smelt pool once the threshold is reached (fuel auto-selected), and the catch (plus junk with trashjunk) is deposited at the registered chest whenever the inventory fills up — then the player walks back to the fishing spot and resumes. Plain `#fish` keeps working (accounting only). Verified live: catches counted, two cook cycles (cooked_cod/salmon in inventory, coal consumed), deposit cycles with junk (leather/stick) and treasure (saddle), return-to-spot and resume. | S |

## P2 — movement & pathfinding

| Feature | Why / notes | Effort |
|---|---|---|
| Planned elevators | Bubble columns, scaffolding towers and trapdoor ladders as planned vertical shortcuts. | M |
| Crawl / narrow water passages | Passages 1 block high and tight aquatic corridors. | M |
| Ice boats | Dedicated boat movement along ice/water corridors with dismount points. | M |
| Integrated minecarts | Use registered `#rail` networks as a first-class pathfinding movement (board, ride, brake, dismount). | L |
| Mounts in the pathfinder | Ride horses/camels and striders in the Nether as planned movements. | L |
| Multi-transport travel | One `#goto` that picks walk / boat / rail / portal / elytra per leg. | L |
| Portal construction | Place and light a Nether portal at computed coordinates, with an obsidian/flint-and-steel kit. (Portal routing exists; building does not.) | M |
| Elytra refuel & multi-stage flights | **Elytra refuel implemented (2027-01-01, build + unit tests pass; live end-to-end flight test pending):** settings `elytraRefuelAtStorage` (default off), `elytraRefuelMaxStops` (3), `elytraRefuelAmount` (64). When fireworks hit `elytraMinFireworksBeforeLanding` in flight, the process picks the nearest registered storage location with an observed firework stack, lands on it, withdraws rockets via StorageProcess, and resumes the original flight; worn-elytra triggers keep the existing emergency-landing behavior. Live staging reached takeoff-ready state (elytra worn, chest scanned/deposited) but the synthetic jump keys never reached the game window in this automation session, so the flight leg itself was not observed. | S/M |
| Bedrock terrain prediction for elytra | Generate Bedrock terrain to plan flights instead of replanning in flight (Java: `elytraNetherSeed`/`elytraPredictTerrain`). | XL |
| Server/disconnect fallback | **Implemented and live-verified (2027-01-01):** setting `autoResumeTasks` (default off); when a paused checkpoint is recovered on world entry and its current task is neither Blocked nor Failed, the queue resumes automatically after ~5 s (100 ticks so the world/player can settle). Verified live: with the setting on, a recovered `goto -> wait 30` queue auto-resumed after bot unload/reinject, reached the destination and completed; setting restored off afterwards. Blocked/failed checkpoints stay paused for `#task retry`. | M/L |

## P2 — schematics & building

| Feature | Why / notes | Effort |
|---|---|---|
| Full textured ghost blocks | Real block models instead of flat PNG textures in the preview (`#ghostpack` is the current step). | L |
| Multi-schematic projects | A queue/library of constructions, not just one active placement. | M |
| Auto-supply during build | **Implemented and live-verified (2027-01-02):** `#restock auto on [source]` pauses-and-resumes the builder through LogisticsProcess (registered chests, observed stock, return to build origin). New setting `buildAutoSupplyMaxTrips` (default 16; -1 = unlimited) bounds trips per builder session: at the ceiling the builder stays paused and restocking disables with an explicit message. Verified live: with zero stone_bricks carried, `#sel fill` paused on missing materials, fetched 9 bricks from the registered `chest`, resumed and reached `Build complete`; unit test covers the trip ceiling at 0. | M |
| Earthworks commands | **Implemented (2026-12-30):** `#flatten <x1> <z1> <x2> <z2> <y> [fillBlock]` (builder CompositeSchematic: air cut above y plus optional refill below, ≤4096 blocks), `#staircase <dir> <length> [block]` (ascending full-block steps), `#bridge <dir> <length> [width] [block]` (flat floor strip), `#tower <height> [block]` (pillar via goto validation). `#flatten` live-verified (a 5x5 dirt mound leveled to grade); `#bridge` live-verified (Build complete, player walked the strip); `#tower` live-verified (pillar movement; a chosen block temporarily replaces `acceptableThrowawayItems` so the pillar places it, restored on `#stop`/`#cancel`); staircase places its first steps then stalls on a later placement from atop the stairs (builder placement limitation, observed twice). `#drain` not implemented. | S/M |
| Persistent history & rollback | `#history undo` saved between sessions, with a snapshot before large jobs. | M |

## P2/P3 — interface, exploration, tooling

| Feature | Why / notes | Effort |
|---|---|---|
| Native chat autocompletion | Tab completion inside the chat box instead of the `#complete` command only. | M |
| Command palette in the panel | Fuzzy search, history and argument hints in the control panel. | M |
| Path preview on the panel map | See the planned route before walking. | M |
| Richer persistent map | Relief/heights, entity and structure markers, waypoint editing, click-to-go (extends `#mapgoto`). | M/L |
| Per-world/dimension profiles | **Implemented and live-verified (2026-12-30):** `#worldprofile on|off|status` creates a per-world settings file (in the world data dir) seeded from current settings; on entering a world the bot resets to defaults, applies the global settings.txt, then the per-world override when present, and later saves route to the active profile. Verified: activation creates the file (the settings saver now creates missing parent directories), a setting changed while active lands in the per-world file, and `off` removes it and reloads the global values. | S |
| Localization (i18n) | All bot messages are currently English; add French first. | S/M |
| Macros & user aliases | Record and replay command sequences; user-defined command aliases. | S |
| Flight diagnostic overlays | Swept elytra hitboxes and steering raycasts drawn in-world, like Java. | M |
| Local API (WebSocket/CLI) | Drive the bot from external scripts, not only the panel. The internal pipe protocol exists; an external surface does not. | M |
| Sandboxed scripting (Lua) | Beyond fixed `#task`/`#workflow` graphs: expose bot primitives to scripts. | XL |
| Coordinated multi-bots | Several game instances sharing goals and storage through the pipe protocol. | XL |
| Signature auto-update tooling | Semi-automatic profile regeneration helpers for each new Bedrock version (`profilecheck.py` is the manual base). | L |

## Quick wins (start small)

1. Auto-totem / offhand management
2. Full death recovery
3. Rules/triggers (`#rule`)
4. Sleep & day cycle
5. `#brew` and `#smith` stations
6. Craft from registered chests
7. Earthworks commands (`#flatten`, `#drain`, `#staircase`)
8. Per-world profiles + French localization
9. Farm loop with deposits
10. Finalize `#enchant` / `#trade` (if the RE is feasible)

## Not planned

- Blatant multiplayer cheating (kill-aura, aim assist for PvP, packet abuse):
  the bot deliberately plays through normal player inputs and server-confirmed
  actions only.
- Loading Java mod binaries (`#litematica`/`#schematica` are bridges to the
  built-in placement system, not the mods themselves).
- A “gentle mode” is not in the quick wins because `#protect` zones plus
  per-server discipline already cover server-safe play; it can be revisited
  as a preset bundle (delays, no edits in protected zones).

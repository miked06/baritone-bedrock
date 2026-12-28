# Changelog

All notable changes to Baritone Bedrock. Versions follow [semantic versioning](https://semver.org/).

## Unreleased

- Breaking now holds the real left mouse button (through the game's mouse queue: pressed at the crosshair center, renewed every tick, released cleanly — including on unload), so the game itself breaks the block under the crosshair with its crack stages and swing animation. Previously the bot called the GameMode destroy functions directly every tick: blocks broke, but the swing animation restarted instead of playing through (the "packet mine" look), and any tick where the aim wobbled called stop+start and wiped the block's damage, leaving the bot stuck against blocks that never broke. Block-interact aims are now precise (no per-tick random look offsets while breaking/placing), the breaking target is ray-traced from the steady target rotation instead of the lagging player rotation, a brief aim miss no longer drops the block, and the held face is latched in the player context. With `blockFreeLook` (camera stays free) or an unfocused game window the crosshair is not the bot's, so breaking falls back to the direct destroy calls. Verified in game: held deepslate breaks in 16 ticks against 17 theoretical, `#mine` tunnel runs complete, and `#mine diamond` breaks blocks with the game's own animation while the game window has focus.

## 1.16.0

Windows x64 release for **Minecraft Bedrock 26.71**, package `1.26.7101.0`. Survival automation batch, mostly verified live in game on 1.26.7101.0:

- `#autototem` (setting `autoTotem`): keeps a totem in the offhand (`offhand_items` network slot 1) and refills it after a pop.
- Automatic effects: milk against negative effects, fire resistance in the Nether, water breathing underwater, night vision underground/outside the Overworld (MobEffectInstance stride 0xA8, amplifier int32 at +0x20 on 26.71).
- Auto-equip best armor from the main inventory (elytra never replaced), shield assist raising an offhand shield against incoming melee/projectiles, emergency escape from lava/drowning/cobweb/powder snow and empty-air clutch.
- Death recovery: on respawn the bot returns to the death waypoint, picks up the drops, then re-equips the active loadout. `#cure` (zombie-villager cure cycle with splash weakness + golden apple) is implemented; full in-game cure confirmation is still pending.
- `#pearl <x> <y> <z>`: simulated ender-pearl throw with lava/fire landing refusal. `#riptide <target>`: held-charge trident launch from water with real-boost confirmation.
- Advanced entity filters: `#follow` accepts `baby|adult`, `name:<text>`, `dist:<n>`; `#breed`/`#animals` accept `name:<text>`.
- `#rule <trigger> <action>`: session rules (`health<N`, `hunger<N`, `invfull`, `hostile[:dist]`, `item:`/`noitem:` -> `eat|flee|stop|goto|deposit`), evaluated on rising edges with a cooldown.
- `#craft auto ... supply <place>`: missing ingredients are fetched from a registered storage container first (`SupplyProductionProcess`), verified live (logs -> planks -> sticks).
- Station processes `#smith`, `#stonecut`, `#loom`: registered-station opening and screen-path tap deposits confirmed by server receipts (smithing slots 51/52/53, stonecutter input slot 3, loom banner/dye slots 9/10; loom controller vtable 0x105F5A30). Known limitations: smithing result take, stonecutter recipe selection and loom pattern selection/CraftLoom take are implemented as clean-stop stubs pending native mapping (see `docs/NATIVE_MODULE_NOTES.md`).

## 1.15.0

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7101.0`. Breeding, enchanting-table inputs and villager trading screens verified in game on 1.26.7101.0:

- `#breed [animal] [count]`: breeds nearby animals of a species (`#animals list` / numeric type ids on 26.71, where actor type strings mostly read empty). Feeding is confirmed by the appearance of newborns (`baby` metadata never seen before), not by the in-love flag (which flips for whole herds after one feeding), and the process stops cleanly at the requested count.
- `#enchant <table> <itemSlot> <lapisSlot> <option>`: inputs now land at the correct network slots (item 14, lapis 15 — the shared-UI numbering used by anvil 1/2 and grindstone 16/17), confirmed by server receipts in Survival. The native option handler (`enchantResult`) and option refresh are wired and profile-checked (native profile now passes 14/14 checks), but choosing the option from the bot is still unreliable when the items were placed by raw transfer: the model's option list only fills through the screen's slot-tap path (manual insertion in the UI shows options and enchants normally). The process fails cleanly at that step and the items are returned.
- `#trade <giveSlot> <count> [maxTrades]`: the trade2 screen now opens through entity interaction and is adopted as a bot-owned container (previously the auto-close navigation closed it unused); villagers are found by type string or the measured numeric type id, trying candidates nearest-first. Ingredient deposits are accepted at the trade2 network slots (4/5) and restored cleanly when no offer matches. Executing a trade still needs the native offer selection (`performAutoTrade`) and is not yet completed by the bot.
- Tier-3 smoke tests verified in game: schematic list/load/info/materials/verify/clear, technical audit, selection export to `.mcstructure`, ghostpack textured preview (load/status/off), quarry/mining/construction plan validations, and selection undo.

Known limitations on 1.26.7101.0: main-inventory swaps through the creative scene (`#swap`) and opening an anvil via `#storage open` still fail for the reasons recorded in 1.14.0; actor type names mostly read empty (numeric type ids are used instead where needed).

## 1.14.2

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7101.0`. Fishing and entity-rendering fixes, verified in game on 1.26.7101.0:

- `#fish` actually casts now: the cast and reel clicks go through the mouse queue directly, because the ClickRight input path requires a solid targeted block and liquids are not targetable, so the rod never launched. The bobber is tracked by appearance after the cast (entity type strings are unreliable on 26.71), the bite is its plunge below the resting float level after the landing settle (with repeated reel clicks until the bobber is gone), and after reeling the catch flies straight into the inventory, so Baritone stays in place for the whole session — no walking to pick anything up.
- Entity outlines are off by default (`renderEntities`): boxes now only appear for the active process targets (the `#animals` species, `#follow` targets by entity id, and the fishing bobber while `#fish` runs). Enable `renderEntities` for the previous all-entities behavior.
- `Actor::identifier()` gained a strictly validated fallback to `fullName`/`canonicalName` for builds where the separate namespace/identifier strings read empty. (Most actor types still read empty on 26.71; a dedicated layout investigation is still needed there. Fishing no longer depends on it.)

## 1.14.1

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7101.0`. Fix on top of 1.14.0, confirmed in game:

- The looking-at/HUD overlay stayed 1×1 and invisible: `redraw()` deselected the DIB section before `UpdateLayeredWindow`, so the layered window copied the DC's default 1×1 bitmap. The DIB now stays selected during the call. Verified in game injected on 1.26.7101.0: the overlay window resizes to the text and the block name and HUD widgets (position, FPS, dimension, health/food) render above the game's coordinates.

## 1.14.0

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7101.0`. New automation and rendering features, chosen from a gap analysis against Baritone (Java), other Bedrock clients and Bedrock bot frameworks. Built and unit-tested (189 offline tests + importer/command-list checks); the fishing bite detection and the enchant/trade container layouts are not yet confirmed in game (both fail with a slot listing if the layout is unrecognized).

**Quick wins**
- `farmWaitForGrowth` (off by default, the last Java Baritone setting that was missing): `#farm` stays active while scanned crops are still growing instead of finishing, and harvests them when the periodic rescan sees them ripe.
- `#afk on|off|status`: a hop every ~10 seconds while nothing else runs, so AFK sessions are not kicked for idling (pauses automatically while a bot process is in control).
- `#profile save|load <name>` and `#profile list`: named settings profiles under `profiles/`, on top of the per-world settings file.

**Fishing + AFK**
- `#fish`: finds nearby water in your facing direction, casts a rod from the hotbar (swapping one in from the main inventory if needed, enchanted rods first), reels in when the bobber dips underwater (or after ~35 s), walks over the drops and recasts. `#fish stop` / `#fish status`.

**Rendering / HUD (inspired by Bedrock utility clients)**
- `renderEntities` (on by default, `entitiesRenderRadius` 48): outlines nearby entities through walls — items yellow, players cyan, hostiles red, everything else green, with per-type sizes (enderman, spider, ghast…).
- `renderChunkBorders`: chunk boundary curtains around the player within ~48 blocks.
- `renderSpawnableBlocks` (`spawnableBlocksRadius` 24, off by default): outlines underground air-over-solid cells roofed from the sky where mobs can spawn (sky-exposure approximation; true light levels are not in the snapshot).
- HUD widgets above the game's coordinates, one setting each (off by default): `hudShowPosition`, `hudShowFps`, `hudShowDimension`, `hudShowHealthFood`, stacked under the looking-at block name in the existing click-through overlay.

**Enchanting + trading**
- `#enchant <station> <itemSlot> <lapisSlot> <option 1-3>`: enchants an item at a registered enchanting table with the same confirmed-transfer flow as `#repair`, then returns to where it started.
- `#trade <giveSlot> <count> [maxTrades]`: walks to the nearest adult villager, trades from an inventory slot until the stack or the offer runs out (unspent inputs are taken back), then returns.

**Structures + Nether**
- `structureFinder` (on by default): while exploring, signature blocks in loaded chunks are counted per chunk column (end portal frames, trial spawners/vaults, end gateways, prismarine bricks, nether bricks, polished blackstone bricks); a detected structure announces itself once per area and saves a `structure` waypoint you can `#wp goto`.
- `#findbiome <biome>`: block-presence heuristic search over the same scans (snowy, desert, jungle, savanna, badlands, mushroom, deep_dark, taiga, mangrove, cherry, pale_garden); announces when matching terrain is detected nearby. Travel or `#explore` to search.
- `#hub <x1> <z1> <x2> <z2> [y]`: previews an L-shaped Nether hub tunnel (5 wide, 3 high, packed-ice lane, glowstone every 8 blocks) between two overworld points scaled 1:8, loaded as a schematic placement ready to `#schematic build` in the Nether.

## 1.13.2

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7101.0`. Fixes on top of 1.13.1:

- The control panel's GitHub release parsing assumed pretty-printed JSON (`"tag_name": "..."`), but the API returns minified JSON (`"tag_name":"..."`), so update checks always failed and "Inject" could not download the DLL when none was installed. The parser now tolerates both, and the asset lookup reads each asset's `browser_download_url` from its own object. Verified end to end against the live release (latest tag read, `BaritoneBedrock.dll` downloaded from the release assets). Note: panels from 1.13.0/1.13.1 cannot auto-update themselves because of this bug; download 1.13.2 manually once.

## 1.13.1

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7101.0`. Fixes on top of 1.13.0:

- The water bucket clutch falls back to its own ray trace when the game's pick is not a readable block (the 26.71 hit-result move), instead of never clicking.
- `tools/import_recipes.py` also maps the remaining legacy variant families measured from the packed recipes: Bedrock dye aux values 0..19 (including the modern 16..19 aliases), stone, sand, sandstone and stonebrick variants, the sixteen-color families (wool, carpet, concrete powder, stained glass/panes, stained hardened clay/terracotta) and the log axis bits. 342 recipes now import from the current pack.

## 1.13.0

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7101.0`. This replaces support for package `1.26.7003.0` (the 1.11.2, 1.12.0 and 1.13.0 changes are combined into this single build). Built and unit-tested (188 offline tests pass, plus the recipe-importer and command-list checks); in-game verification of the water clutch, manual auto tool, block-name HUD, highlights and gather crafting is still pending.

- Native profile for `1.26.7101.0`. All 27 signatures still match uniquely; only the fixed references moved (controller tables `+0x28230`, their handlers `+0x25A30`). Crafting table `0x105F61C0`, anvil `0x105F4CB0`, grindstone `0x105F56D0`, scene pop `0xEF7920`, canonical empty stack `0x13A0E600` with `ItemStack` table `0x1029F550`. `profilecheck.py` passes 11/11. The inventory-key handler and recipe-book select replay remain unported, as on `1.26.7003.0`.
- Fixed for 26.71: what the crosshair points at (`Level::getHitResult`) moved from Level+0x1F0 to +0x1E8 and the world's save id from +0x260 to +0x258. The hit result offset is now read from the game's getter at runtime, and the world id is found by matching the save folders, so every visit to a local world keeps its waypoints and storage locations.
- New `renderTargetedBlocks` (on by default): outlines the blocks the active process is going for (`#mine` ores, the `#goto <block>` block, `#farm` crops, tree logs) in `colorTargetedBlocks` (orange) with a gentle pulse; the closest target gets a bolder box. The nearest `targetedBlocksRenderLimit` (64) are drawn, through walls unless `renderTargetedBlocksIgnoreDepth` is off.
- New `manualAutoTool` (on by default, replaces `autoToolCrosshair`): hooks the game's own `GameMode::startDestroyBlock` / `continueDestroyBlock`, so it switches to the fastest hotbar tool exactly when you start breaking a block by hand (any input device) and back (`manualAutoToolSwitchBack`) a few ticks after you stop. No mouse polling. Inactive while a bot process runs and in Creative.
- New `#gather`: reads the complete material list of the loaded schematic (`full`, the default) or only what is still missing from the placement in loaded chunks (`remaining`), then mines the materials one by one. When the inventory is full (`gatherDepositAtFreeSlots`, 1 free slot) it walks to the registered chest, deposits every schematic material, returns and keeps collecting. Several chests can be given; the next one is used when one is full. Tools, armor, food and `gatherKeepThrowaway` (64) throwaway blocks are never deposited; with `gatherDepositOther` other mined blocks are stored too when the inventory would otherwise stay full. A material with nothing collected for `gatherMaterialTimeoutMinutes` (15) is skipped. Only natural blocks with a dependable drop are mined (ores, logs, cobblestone, dirt, sand, gravel, stones, terracotta...); crafted blocks (planks, glass, bricks...) are listed as "Needs crafting". Materials can be excluded with `#gather exclude <item>` / `#gather include <item>` (setting `gatherExclude`, saved) or from the new **Gather** page of the control panel. `#gather list` reads the list without starting; `#gather status` and `#gather stop`. After `#gather craft <table> [furnace]` (settings `gatherCraftTable`, `gatherCraftFurnace`), each crafted material is made by the `#produce` machinery in batches of `gatherCraftBatch` and stored like mined ones; mined materials are stored first so recipes cannot use them up. New states "Crafting" and "Can't craft".
- New `autoEat` (on by default): when the food level drops below `autoEatBelow` (12), the bot eats the most filling safe food in the hotbar until the bar is full, then goes back to the previous slot. It works without `#survival on` and interrupts other processes while eating.
- The `#schematic survey full` command counts the whole placement regardless of what is built or loaded.
- New `autoWaterClutch` (on by default, also during manual play): when you fall `waterClutchMinFall` (5) blocks or more onto something that is not water, with a water bucket in the hotbar, the bot holds the bucket from the first tick of the fall, looks down, places the water just before the impact and scoops it back up `waterClutchPickupDelayTicks` (0.25 s) after you land in it, then returns to your previous slot. `waterClutchPickup` (on) turns the pickup off. Not in the Nether, in Creative, or while the bot follows a path.
- New `renderDangerousBlocks` (on by default): lava, fire, campfires, magma, powder snow, cactus, sweet berry bushes, wither roses and pointed dripstone within `dangerousBlocksRadius` (16) blocks are outlined through walls (lava red, fire orange, the rest yellow). Lava inside a lake is skipped.
- `tools/import_recipes.py` reads the game's packed recipes: a `recipes.brarchive`, or the whole `data/behavior_packs` folder with every `vanilla_<version>` layer applied in order. Old item ids with variant numbers ("planks" data 4) map to today's names, and the cosmetic `group` field is accepted: about 214 recipes import from the current pack instead of 170 from loose files. A loaded `recipes.txt` no longer drops the built-in basics.
- New `#highlight <block...>` (setting `highlightBlocks`): outlines the chosen block types through walls within `highlightBlocksRadius` (48) blocks without going to them, ores in the colour of their drop.
- New `lookingAtHud` (on by default): the name of the block under the crosshair ("Block: Iron Ore") is shown above the game's coordinates while in game (hidden in menus, the inventory and chat), drawn by a click-through overlay that follows the game window; position and size via `lookingAtHudX`, `lookingAtHudY` and `lookingAtHudScale`. Does not show in exclusive fullscreen.
- New `#autodiag`: shows what the auto tool, auto eat and the water clutch currently see.
- Control panel: resizable and maximizable, the layout scales to the window, and **F11** (or the sidebar button) toggles borderless fullscreen. New **Commands** page listing every command with its usage and description, 10 per page, with search; double-click (or "Put in command bar") to fill the command bar, "Run now" and "Show help". The list is generated from the DLL's command registrations (`tools/gen_command_list.py`, checked by ctest). New **Features** page with switches for auto tool, switching back, auto eat (and its food level) and the water bucket clutch (and its minimum fall, pickup switch and pickup time), mirrored live from the bot. New **Gather** page listing every material with collected/needed counts and exclusion checkboxes, chest and craft-station fields, and start/stop buttons.
- Control panel: **auto-update**. On start and every 6 hours it checks the latest GitHub release of `miked06/baritone-bedrock`; when it is newer it downloads the panel, the DLL and the PDB, swaps them in (files in use are renamed aside) and restarts. The DLL is updated where Minecraft last loaded it from (remembered in `%LOCALAPPDATA%\BaritoneBedrock\panel.ini`), otherwise next to the panel. "Check for updates" in the sidebar; "Panel auto-update" on the Settings page turns it off.
- Control panel: built-in **injector**. "Inject" loads the newest `BaritoneBedrock.dll` (the most recently built one under `Documents\baritone-re`, next to the panel, or where the updater installed it) into Minecraft; with no installed DLL it downloads the latest release first. "Reload DLL" unloads the running copy cleanly and injects the newest build; "Unload" removes the bot without restarting the game. The DLL is injected from a private copy under `%LOCALAPPDATA%\BaritoneBedrock\inject`, so builds can overwrite the original while the game runs.
- Control panel: new logo (an isometric bedrock block with a path across it, drawn by `tools/make_logo.py`) as the app, window and taskbar icon and in the sidebar.
- The reported version is now correct (1.11.2 still reported 1.11.1).

## 1.11.1

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7003.0` (same game version as 1.11.0).

- Redesigned `BaritoneControlPanel.exe` with a cheat-client style interface: near-black theme with a violet accent, square-ish buttons, icon sidebar with an active-page marker, connection pill, and status cards (world, position, activity, task queue with progress).
- The panel now has five pages: **Dashboard** (destination, one-click quick-move and quick-mine presets, quick actions such as Explore/Farm/Surface/Axis/Tunnel, Follow player, Fly to X/Z, Go to item/block), **Build** (preview/build/verify/materials, rotation and mirror segmented controls, build guide, 3D export, technical audit), **Automation** (task queue controls, queue wait, workflow editor), **Settings** (live Breaking/Placing ON/OFF toggles synced with the bot status, free look, chunk cache, movement log, elytra auto-jump and fluids toggles, list/save/reset settings, unload), and **Console** (live log, quick-command chips, compatibility check, report export).
- The command bar gained history (`↑`/`↓` recalls previous commands). The map window colors were matched to the new theme.
- No changes to the bot DLL behavior in this release; the panel was verified in game (status sync, toggles, movement buttons, console chips and map).

## 1.11.0

Windows x64 release for **Minecraft Bedrock 26.70**, package `1.26.7003.0`.
This replaces support for package `1.26.6501.0`.

- Updated all 27 signatures for 26.70. `GuiData::displayClientMessage` no longer
  exists in its old form: the bot now builds the `GuiMessage` itself and calls
  `GuiData::_addMessage` (the signature formerly named for display now resolves
  to `_addMessage`, which takes a `GuiMessage` by pointer). `MouseDevice::feed`
  also gained a `uint32_t` parameter before `forceMotionless`; the mouse hook
  forwards it, which fixes mouse input being swallowed while injected.
- Updated layouts that moved in 26.70: the `Platform_GameCore` chain
  (`WinMain_platform` is now `+0x18`), the client-instances map
  (`MinecraftGame +0x9F8`, and `ClientInterface` grew to hold three interface
  pointers before the owning `shared_ptr`), `ClientInstance` fields
  (minecraftGame `+0x1D0`, guiData `+0x678`, scene stack `+0x5F8` with its
  vector at `+0x20/+0x28`), Actor component pointers (`stateVector +0x248`,
  `aabbShape +0x250`, `rotation +0x258`), `Player_supplies +0x5F8`,
  `Player_containerManager +0x5E0`, `Block_serializationId +0xF8`,
  `BlockLegacy_namespacedId +0xE8` and the camera quaternion at `+0x38`.
- `ClientInstance::getRegion()/getLocalPlayer()` moved: the bot now finds the
  local player in the level's actor list (type 319, cached between ticks) and
  the region through the player's dimension (`Dimension +0xF0` BlockSource).
  Attribute names are read as `{ptr, size}` string views.
- Native profile for `1.26.7003.0`: crafting controller table and slots,
  scene-stack pop and the canonical empty stack were re-derived and verified
  in game (crafting slot 8 returns the expected empty `ItemStack`).
- An inventory/container screen left open by the player no longer stalls
  movement processes (for example `#elytra`): when Baritone next produces
  movement input it closes the current screen itself through the normal
  scene-stack pop, then resumes. Bot-owned transfers, crafting and repair
  screens are not interrupted.
- `#craft once`/`auto` no longer call the not-yet-relocated recipe-book
  select handler (profile slot 0 on 26.70): they now fail cleanly with
  "Recipe-book crafting is not available on this game version yet" instead
  of faulting the tick. `#craft list` and `#craft plan` are unaffected.
- Elytra fireworks now actually fire on 26.70: bot-generated clicks are fed
  into the mouse queue **before** the original `handleMouseInput` runs
  (it drains the queue inside that call, so clicks fed afterwards were
  discarded unprocessed). `#elytra` flights boost with rockets and hold
  their trajectory instead of sinking and finishing on foot.
- `#elytra` no longer closes the elytra mid-flight: glide detection flicker
  (or skimming a block top) could send a jump press — which closes the
  elytra in Bedrock — and drop the player to a lethal fall. Glide state now
  has hysteresis, jump re-open presses only fire after a genuine second
  without gliding, the creative-flight stop is disabled during elytra
  flights, firework clicks retry after a cooldown instead of giving up for
  the whole flight, and a rocket click briefly pitches the view to the sky
  so it is not eaten by use-on-block. Verified with long flights in
  survival (rockets consumed, no mid-air close, safe landing).

Known gaps on 26.70 (features stay disabled rather than guessed):

- The inventory-key handler and the recipe-book select replay have not been
  relocated yet, so opening the creative inventory screen and recipe-book
  crafting replay are unavailable (their profile slots are zero and skipped
  by the startup checks). The anvil and grindstone controller tables were
  re-derived and verified against the dump.

## 1.10.3

- `#parkour <x y z>` plans and executes a movement-only route. Shulker jumps wait
  for each box to open and for the player's feet to settle on the extended lid.
- Baritone can climb a wall of staggered shulker boxes. It checks each box's
  opening direction and follows the lids to a solid landing. Tested in game
  from `-50 -31 -34` to `-51 -25 -35` on Dean's Terrible Towers.
- Baritone can time its takeoff at the edge of a low ceiling and steer onto
  a single candle. It also accounts for the candle's height when choosing how
  to leave it. In game, it crossed both candles and reached `-54 -21 -35`.
- Baritone can jump back under a low ceiling to a platform three blocks away
  and one block lower. The planner checks the flight and the configured fall limit.

- **Parkour under candles and ceilings.** Jumps with a block or a candle 3 blocks
  above them were refused (Baritone's head-bump rule). A bump there only lowers the
  top of the jump from 1.25 to 1.2 blocks, so flat jumps, up to a 3 block gap,
  are now planned under it. Jumps that climb a block still need the full height.
- **Candles** are 6 pixels tall (they were 7) and are parkour supports: the bot
  lands on them and jumps from them, using one candle's 2 pixel footprint or the
  footprint of a group. It prefers short, straight jumps onto such small targets.
- Baritone's grid jumps no longer start from, or land on, candles, end rods and
  panes: their real height made those jumps fail (a jump from a candle to a block
  4 away climbs 0.625). The simulated jumps handle them.
- A one block gap with a block at head height above it is crossed with a simulated
  low hop.
- After a failed jump, the bot waits for the landing before planning again. It used
  to plan from mid-air, find nothing three times in a row and give up the `#goto`.
- `#terrain dump` writes the blocks around the player with their pathfinding
  properties, and the `dev_replay_terrain_dump` test replays a path problem from
  such a file offline.
- **Ladders hanging in the air**: the bot jumps into a ladder one or two blocks ahead
  and one up (the block it hangs on stops it in its cell), or straight up into one
  starting at head height, then climbs it. A ladder at head height is a thin plate on
  its wall and no longer blocks the jumps that pass under it.
- **Honey blocks** keep their real collision, 1/16 smaller than the cell: the bot sneaks
  along the edge of the floor beside them (new `EdgeWalk` movement), the body over the
  void, when they stand in the way.
- Closed shulker boxes are full blocks to stand and walk on.
- **Shulker box facing**: the bot reads the side each box's lid opens to from its block
  entity (Bedrock keeps it out of the block state; `BlockSource` virtual 3 and the
  byte at `0x380` of the shulker block actor in 26.65, found by comparing boxes with a
  single free side). Lid climbs are only planned from that side, instead of trying
  both and replanning after a failure. Terrain dumps keep the facings.
- **Ladder tops and ladder jumps**: climbing pushes into the wall the ladder hangs on,
  so the bot ends on the thin top of a ladder. From there it jumps into another ladder
  up to 2 blocks away, at the same height or one up, also around the corner of the
  block they hang on (`LadderHop`): zigzags of single ladders, ladders on two faces
  of a pillar. Hanging in a row of ladders under a ceiling, it moves sideways
  (`LadderShimmy`, sneaking keeps it on the ladders).
- From the top of a ladder the bot can step up onto the next block (Baritone forbids
  any jump from above a ladder): the spiral of ladders around the pillar near
  `56 3 0` now leads to the floor above. It never jumps onto the thin top of a
  ladder (too easy to miss): it walks into a ladder beside it and climbs it, and
  walking onto ladder tops aims against their wall.
- Ladder jumps aim straight at the ladder with a sprint jump; around a corner the
  body slides along the block between. Aiming at the free corner first turned too
  late in game.
- **Strings**: a tripwire that no hook holds triggers nothing and is no longer
  avoided (`blocksToAvoid` still avoids armed tripwires).
- `#bactor <x y z> [index] [bytes]` (developer): calls a `BlockSource` virtual on a
  position and dumps the result, to find block entity fields after a game update.
- Baritone's grid jumps wait to be on the ground before starting (they used to walk
  off the edge right after a ladder or an ascend) and correct their sideways drift in
  the air.
- `#terrain dump` takes an optional center, and the replay test a
  `BARITONE_SWEEP="x0 x1 z0 z1"` that lists which standing places are reachable.
- **4 block gaps** (5 blocks from middle to middle, new `MomentumJump` movement). A
  sprint jump from the ground falls short of one by about a hundredth of a block. With
  5 or 6 free blocks of run-up behind the takeoff block, the bot backs up onto them
  (sneaking: run-ups are often one block wide), sprints, hops once on the run-up and
  jumps again the tick it lands: that jump adds its boost to the speed kept from the
  air. It picks the hop tick with the most margin from a model of the run, and stops
  to run again if the moment passes, instead of jumping short.
- **Ladder zigzags on one wall and spirals**: before jumping into the next ladder up, the
  bot moves along the thin top to its end nearest to the destination, and away from
  the wall to the outer edge of the plate. That lets the body pass beside the next
  ladder's plate, which used to stop the jump dead. In the air it no longer brakes
  towards the wall of the destination ladder (the wall stops it anyway), keeping the
  height the feet need when they reach it.
- Arrival on the top of a ladder waits for the climb out of it to finish; it used to
  cancel in the air, drop back into the ladder and start over.
- Offline simulator for the tests (`tests/SimPlayer.h`): the bot's inputs drive a
  player with the game's walking, sprinting, jumping, ladder and sneaking physics
  against the real collision boxes. `dev_simulate_terrain_dump` plays a `#goto` on a
  terrain dump (`BARITONE_TERRAIN`, `BARITONE_SIMULATE`, `BARITONE_START`,
  `BARITONE_GOAL`, `BARITONE_TRACE="from count"`) before anything is tried in game.
- In the simulator on terrain dumps of Dean's Terrible Towers: the spiral of ladders
  from `58 0 0` and its 4 block gap (`#goto 61 6 11`, 17 seconds), the zigzag of
  single ladders and the row of ladders from `48 7 -16`, the corner pillar from
  `51 58 14`, and the green tower climb to `60 -22 4`.
- **Jumping from the top of a ladder in Bedrock.** The first tries of the spiral in game
  fell at its second hop. Standing on a ladder's top with the feet above its cell, the
  Bedrock client takes the player for being on the ladder: it ignores the sneaking (it
  moved 0.3 to 0.5 of a block further than the server) and a jump becomes a climb (0.2
  up, no boost), while the server jumps; the server's corrections arrived in mid-air. The
  bot now takes off from the end of the plate, the feet past the ladder's cell: it sneaks
  sideways only (pushing into the wall climbs it), lets the sneaking stop it at the end,
  keeps pushing until the server is there too, then stands still 12 ticks before the
  jump (the server corrects a gap over 0.3 that lasts 500 ms). An `Ascend` from a ladder
  top onto a block does the same, with a sprint jump. The momentum jump also waits
  between backing up and running. The simulator jumps like the Bedrock client above a
  ladder, so the tests catch takeoffs from inside its cell.
- **Jumps that land a block lower** over a gap (Baritone has none): where walking off the
  edge falls into the gap, as in the corridor after the 4 block gap (`60 6 12` to
  `58 5 12`). A step down onto the next block stays a descend.
- After being pushed off the path, the bot goes back to the most recent movement that
  holds its position (Baritone takes the first). In game it went back from the top of the
  spiral's pillar to the hop below it, jumped from there and fell back, over and over. A
  ladder hop's zone also stops a block above its higher end.
- **Staircases of ladders** (single ladders on one wall, each one along and one up, near
  `58 18 7`): the next one's plate stands beside the top of each, so no jump can start
  from the end of the plate there and ladder hops are no longer planned. The bot climbs
  from inside instead (`LadderShimmy` one up): it slides to the edge while sneaking
  (which holds it), climbs, and steps across as its feet pass the next ladder's bottom,
  braking early (inside a ladder it coasts about ten times its speed). It can step down
  into a ladder hanging in the air from its top, and keeps climbing (jump held) when it
  leaves a ladder for the block beside it. In game the bot froze there: the takeoff could
  not move along the plate and restarted its push forever.
- Short ladder hops (same height, a block and a half at most) no longer sprint: from
  standing still the Bedrock client starts sprinting a tick late, the server at once, and
  the server's correction put the player on top of the spiral's pillar, where the hop
  started over and fell. A hop that ends on the ground anywhere else (or finds the player
  at another height before jumping) gives up and the bot plans again from there.
- Tested in game on Dean's Terrible Towers after that: the spiral `#goto 53 6 8` from
  `58 0 0` in 16 seconds (one cancelled move recovered at the row of ladders), then the 4
  block gap `#goto 61 6 11` in 10 seconds: the hop landed 0.54 into the takeoff block (the
  model said 0.49 to 0.63) and the jump made the gap. Then `#goto 52 5 12` from `56 -20 12`
  in 65 seconds: the rest of the green tower, the spiral, the 4 block gap and the corridor.
  Then the staircase of ladders, `#goto 61 22 12` from the top of its first ladder, in 5.5
  seconds.
- `#walk <ticks> [sprint|sneak|normal] [left|right]` (test): also sneaks and steps
  sideways, and prints the positions with decimals, to compare them with the server's
  corrections.
- Tested in Survival on Dean's Terrible Towers with breaking and placing disabled:
  `#goto 60 -22 4` (twice), `#goto 53 -15 7`, then the whole green tower from its
  floor to its exit, `#goto 61 0 10` (33 blocks up: candles, low hop, hanging
  ladder, honey edge, 4 block jumps) in 44 seconds without a fall.

## 1.10.2

- Experimental advanced parkour now plans curved jumps around obstacles,
  including landings on lower platforms beneath overhangs.
- Baritone can use the lids of one or two stacked shulker boxes to climb onto a
  platform. If an approach fails, it can replan from another side.
- Tested in Survival on Dean's Terrible Towers with breaking and placing disabled.
  Baritone reached `-50 -31 -34` using `#goto`. The remaining climb through
  offset shulker boxes and the finish at `-42 82 -37` are still unverified.

## 1.10.1

- `#mine wood` (also `log`, `logs`, `tree`) now mines every natural log, bark
  block and nether stem. It used to look for the old `minecraft:wood` block,
  which no longer exists in Bedrock, find nothing and dig a branch mine at
  Y=-59. `leaves` and `planks` are understood the same way.
- When no matching block is known, `#mine` only digs down to branch mine for
  underground blocks (ores, deepslate, stone...). Surface blocks such as logs
  or sand are searched by walking away on the surface instead.
- A species name means its logs: `#mine oak`, `#mine oak wood` and
  `#mine birch log` mine only that species instead of looking for blocks
  named `oak` and `wood`.
- Read the level's entity list once per game tick. Mining, survival and
  pathing asked for it several times per tick, and each read checked the
  memory of every dropped item. The cost grew with the items left behind by
  mining until the game slowed down after a few minutes.
- **Fix the game slowing down over time.** Every check of a game pointer asked
  Windows `VirtualQuery`, which measures the whole memory region around the
  address. In Minecraft's multi-gigabyte heap one call took milliseconds and
  got slower as the game used more memory: profiled in game, these checks were
  78% of the bot's tick (armor, hunger and inventory reads every tick), up to
  55 ms per tick while mining. Pointers are now checked by reading them under
  a structured exception handler, which restores guard pages it touches.
- `#perf` also reports free RAM and the commit charge, and warns when Windows
  is low on memory: the game then slows down while it pages, whatever the bot
  does. Without samples it explains that `#perf on` starts the capture.

## 1.10.0

- **Experimental advanced parkour** supports offset jumps, low ceilings, and
  narrow landing surfaces such as end rods.
- Skip falling-block entity scans while moving through clear terrain to reduce
  frame-time spikes.

## 1.9.1

Windows x64 patch release for **Minecraft Bedrock 26.65**, package `1.26.6501.0`.

- Use the recipe book to craft in Survival from a crafting table or the
  personal 2 × 2 grid. Baritone waits for the game's response before moving
  the crafted item into the inventory.
- Check that the inventory can hold the ingredients before clearing the grid.
  Verify that the crafted stack fits before taking it, and report when more
  space is needed.

Verified in a local Survival world with a full inventory, an existing stack
that could accept the result, and a recipe change with ingredients in the grid.

## 1.9.0

Windows x64 release for **Minecraft Bedrock 26.65**, package `1.26.6501.0`.
This is the only active native profile in this release.

- Use `#schematic issues` after verification to page through recorded missing,
  wrong, extra or unloaded positions.
- Use `#rail inspect` with a station name or coordinates to check the stopping
  rail and dismount exits. Route and trip commands report the same cause when
  the destination fails inspection.

See the [Windows validation matrix](https://github.com/miked06/baritone-bedrock/blob/v1.9.0/docs/WINDOWS_NEXT.md#validation)
for the completed checks and remaining native scenarios.

## 1.8.0

Windows x64 release for **Minecraft Bedrock 26.65 and 26.63** (packages
`1.26.6501.0` and `1.26.6301.0`).

- Preview a route and its expected block actions with `#calc`.
- Load local resource-pack PNGs for in-game schematic previews with `#ghostpack`.
- Preserve more imported schematic states and resume construction from verified
  world-specific checkpoints after a reload.
- Plan production with optional smelting or crop harvesting. Withdraw supplies
  from supported vanilla shulker boxes with confirmed transfer and recovery.
- Register rail stations, preview connected routes and use experimental minecart
  travel. A complete in-game ride still needs validation.
- Keep selected destination coordinates visible across map refreshes. Report an
  empty inventory in chat and expose bounded timing diagnostics.

Validation on 26.65 covered 151 C++ tests (also under AddressSanitizer),
five Python importer tests, live command checks, route and construction previews,
schematic textures, and HTML and ZIP exports. The
[Windows validation matrix](docs/WINDOWS_NEXT.md#validation) records the
remaining live scenarios and villager trading work.

## 1.7.2

Windows x64 release for **Minecraft Bedrock 26.63** (package `1.26.6301.0`).
The optional `BaritoneControlPanel.exe` has a new dark interface.

- Sidebar sections for navigation, schematics, workflows and the console.
- Live world, player position and task progress across all sections.
- A command bar on every page with Enter to send and a persistent Stop button.
- Matching map and workflow editor styling with desktop DPI scaling.

In-game chat commands remain available through `BaritoneBedrock.dll`.

## 1.7.1

Windows x64 patch release for **Minecraft Bedrock 26.63** (package
`1.26.6301.0`). Update both the DLL and the control panel.

- Local saves with the same display name now have separate tasks, workflows,
  protections, waypoints, map destinations, storage and construction data.
  Older files remain in their original locations. Recreate applicable protected
  zones in the correct save before resuming automation.
- Replacement jobs preserve the original block until the replacement is available.
- Navigation waits for the player to settle within the destination before
  reporting arrival or disconnecting.
- Farming reports completion after the last eligible crop. Global storage scans
  skip registered workstations, and equip workflows can use items already held.
- History indicates when recent actions are still being verified.

The 142 C++ tests and 5 Python recipe importer tests passed. Live Windows
checks covered two same-name saves, six navigation runs, replacement and
clearing, wheat replanting, the equipment workflow and storage surveys.
See the [PC audit](https://github.com/miked06/baritone-bedrock/blob/v1.7.1/docs/PC_AUDIT_2026-11-14.md)
for the test scenarios and remaining coverage.

## 1.7.0

Compatibility fix and Windows automation additions for **Minecraft Bedrock 26.63**,
Windows x64 package **`1.26.6301.0`**. Earlier packages require their matching older
release. Download `BaritoneBedrock.dll` and optionally `BaritoneControlPanel.exe`;
`BaritoneBedrock.pdb` provides crash symbols.
See the [1.7.0 feature and validation matrix](https://github.com/miked06/baritone-bedrock/blob/v1.7.0/docs/WINDOWS_NEXT.md)
and [native port notes](https://github.com/miked06/baritone-bedrock/blob/v1.7.0/docs/DEVELOPMENT.md#reverse-engineering-notes-2663).

### Added

- Production objectives with fresh resource planning, supported gathering, stock
  acquisition, confirmed recursive crafting and optional delivery.
- Local Bedrock shaped/shapeless recipe importer with skip/variant reports,
  explicit tag mappings and a 2048-output planning catalog limit.
- Multi-station furnace workshop with empty-station checks, distributed loading,
  later collection, explicit fuel budgets and no blind request retries.
- Manual schematic build hints, hotbar material selection and a static technical
  audit for unsupported states, components and block-entity contents.
- World/dimension-bound construction checkpoints retaining target descriptions,
  support columns and phase, with explicit recovery against current world policy.
- Native panel map of loaded/session-visited chunks, local markers, path and
  protection footprints, with world-bound destination submission.
- Road/bridge previews with bounded width/grade, headroom, optional lights and
  existing foundation-planner integration.
- Quantity-bounded crop-specific harvest jobs preserving base stems, including a
  harvest/store workflow template.
- Local diagnostic ZIP export and paused, inventory-aware workflow templates for
  building, gathering, production, loadouts and harvesting.

### Fixed

- Port the exact package profile to `1.26.6301.0`, relocate fixed workstation,
  inventory and empty-stack references, and validate them before hooks are installed.
  This fixes immediate unloading after the game updated from 26.60.
- Gathering objectives do not count ore blocks already in inventory as the
  requested ordinary resource output.
- Build templates load their own placement, and workflow verification blocks on
  missing, wrong or extra supported blocks instead of accepting any loaded survey.

### Validation and remaining work

- **139 C++ core tests and 5 Python importer tests passed**, including the
  AddressSanitizer core build. The DLL and panel compiled, and an independent ZIP
  reader validated exported archive fixtures.
- Native checks passed in the existing world: loading/reinjection, `#help` typed
  in Minecraft's chat, player/inventory inspection, short navigation and return,
  and server-confirmed full-source inventory transfers in both directions.
- Core tests, native UI checks and gameplay observations are tracked separately
  in the validation matrix. Multi-furnace execution, targeted harvests, complete
  production/delivery workflows, construction recovery and other new module
  combinations still need gameplay validation; this release does not certify
  every feature or guarantee zero bugs or lag.
- The installed package `1.26.6301.0` retains all 27 signature patterns, but the
  old fixed crafting/repair references differed. They are now updated; the exact
  package guard remains. Loading, navigation and reversible inventory moves pass
  in the existing world; broader gameplay validation remains pending.
- In-game textured ghosts, portable shulker logistics, villager trading and rail
  travel remain unimplemented. No adaptive performance controller was added.

## 1.6.0

Windows automation expansion for **Minecraft Bedrock 26.60**, Windows x64 package
**`1.26.6005.0`**. Download `BaritoneBedrock.dll` and optionally
`BaritoneControlPanel.exe`; `BaritoneBedrock.pdb` provides crash symbols.

### Added

- Recursive crafting plans and confirmed intermediate crafting, with an editable
  starter catalog of 18 recipe outputs.
- Inventory loadouts, reserved deposit quantities, fresh supply surveys, automatic
  builder restocking, compatible stack merging, chest sorting and last-seen search.
- Construction support/foundation plans with conditional temporary-support cleanup,
  and selected vein/tunnel/branch mining plans with hazard preflight.
- Local textured HTML/WebGL schematic export with resource-pack import, layers,
  opacity and orbit controls. No resource-pack textures are redistributed.
- Native visual workflow editor with conditions, bounded loops, failure branches
  and paused recovery; linked portal-journey continuation with exit validation.
- Tool replacement policy, explicit anvil/unenchanted-grindstone repair jobs and
  Mending jobs at an existing XP waypoint.
- Session block-action history with conditional undo of supported plain blocks,
  plus in-game and external read-only compatibility doctors.

### Fixed

- Open Creative inventory through the full native inventory-key handler on the
  frame thread, retaining normal request/response and screen ownership behavior.
- Reconcile partial/full-source stack merges using capacity and native receipts;
  address anvil inputs by network slots 1/2 and grindstone inputs by 16/17.
- Remove formerly mismatched conditional builder cells when they become ignored,
  so completed support cleanup can finish instead of pausing.
- Record the actual placed/replaced cell in history rather than the clicked
  support. Reject incompatible skip/substitution settings before planned jobs.

### Validation and limits

**124 core tests passed**, including an AddressSanitizer build. Native Creative
checks covered inventory swaps/merges, chest sorting, supply/loadout trips,
three-phase construction, one-block vein mining, conditional placement undo,
workflow branches, textured export and anvil preview/cost refusal/repair.

Survival execution, real multi-portal travel, complete automated grindstone
combining and live Mending progress at an XP source still need gameplay validation.
The in-game schematic overlay remains colored outlines; textured viewing uses the
local exported viewer and approximates complex geometry. No adaptive performance
controller is included, and the test results do not guarantee zero bugs or lag.

See the [expansion guide](https://github.com/miked06/baritone-bedrock/blob/v1.6.0/docs/WINDOWS_EXPANSION.md)
and [tool repair guide](https://github.com/miked06/baritone-bedrock/blob/v1.6.0/docs/TOOL_REPAIR.md)
for commands, supported cases and the detailed validation matrix.

## 1.5.0

Module expansion for Windows Bedrock package `1.26.6005.0`. Commands and limits are
documented in [the module guide](docs/MODULES.md); the
[validation roadmap](docs/archive/MODULE_ROADMAP.md) distinguishes implemented behavior
from completed native gameplay checks.

### Added

- Incremental schematic verification, repair and inventory-aware material planning.
- Named schematic placements with persisted transforms and shared preview limits;
  block/state export to `.mcstructure`.
- Named storage locations and confirmed whole-stack deposit/withdrawal.
- Native recipe discovery and workstation crafting; furnace batch smelting with
  confirmed input, fuel and collected output.
- Persistent task queues, paused recovery, bounded retries and failure diagnostics.
- Native Windows control panel, including live status, schematic and task controls.
- Survival food/retreat assistance; selected-tree harvesting/replanting and animal
  breeding/harvesting with observed age, breeding and population checks.
- Protected areas enforced in pathing, block actions and module interactions.
- Quarry preflight and layered excavation with preserved access ramps, optional
  lighting/unloading and a final comparison against the quarry plan.
- Registered portal graph routing and coordinate scaling; boat and saddled-mount
  corridor planning, boarding, navigation and dismount processes.
- Repeatable gameplay scenarios with command/status assertions and JSON reports.

### Fixed

- Reconcile native container transfers from original stack snapshots and accepted
  server receipts without overwriting independent furnace updates.
- Address furnace fuel/output by network slot 1/2 while retaining local UI model
  index 0. Queue normal screen closure to prevent expired furnace UI bindings.
- Confirm entity interactions from observed state rather than the native dispatch
  return value, which can report false after successful feeding.
- Allow swimming toward the surface when the destination is still water and the
  block above it is clear air; continue rejecting solid ceilings and hazards.

The adaptive performance controller is excluded. Recursive ingredient crafting,
automatic continuation through portal transitions and textured schematic previews
are not included. Native validation remains incomplete for the scenarios identified
in the roadmap.

## 1.4.1

Stability/performance fixes for Minecraft Bedrock 26.60 (`1.26.6005.0`). See [the audit report](docs/archive/STABILITY_AUDIT.md) for the measured scope and remaining gameplay validation.

### Fixed

- Read and decompress schematic files on a background worker; prevent stale placement edits/builds while loading, discard cancelled results and stop builds across world/dimension changes. Report placement failures without claiming a successful load.
- Yield large builder scans across ticks and compact completed positions into section bitmaps. Enforce breaking/placing permissions, including placement cost overrides and fluid restrictions.
- Start farming even when periodic scans are disabled; respect breaking, planting and selection settings without destroying cached scan results.
- Search sparse exploration allowlists directly instead of enumerating huge rings around distant targets.
- Avoid joining a busy cache writer during periodic save/prune requests; retain concurrently changed chunks for the next save. Skip zero-limit cache searches.
- Preserve block-state selectors and exact ore allowlists when restricting mining permissions.
- Reject corrupt gzip/zlib checksums, sizes and headers in schematic imports.
- Track the `#calc` worker, reject concurrent diagnostic calculations and join it before DLL unload.

### Added

- Opt-in `#perf` timings with fixed-size sample buffers, disabled by default.
- Regression coverage for these failures, layered/repeated builder scans, cancellation, cache updates and deterministic malformed NBT inputs.

## 1.4.0

Supports **Minecraft Bedrock 26.60 for Windows x64**, package **`1.26.6005.0`**. Download `BaritoneBedrock.dll` from the release assets; the `.pdb` file is optional for crash diagnostics.

### Added

- Built-in schematic workspace: preview without building, origin editing, rotation/mirror, active layers, material-position counts and construction of the exact placement. `#schematica` / `#litematica` now use this Bedrock alternative instead of reporting an unavailable mod.
- Color-coded translucent preview differences and bounds, with bounded live-chunk comparisons; placement state clears between worlds/dimensions.
- Separate Java and Bedrock feature inventories, per-feature qualifications and reproducible complete command inventories.
- Quoted command arguments for schematic filenames with spaces; conversion/data-loss notes for imported structures.

### Fixed

- Validate schematic volumes, palette indices and Sponge varints; reject truncated/negative NBT collection lengths before allocation. Check Litematica region overflow and invalid packed indices.
- Keep an existing placement after a failed load; report file errors in chat.
- Use the native current shader color rather than its dark-color companion, and mark color uniforms dirty when drawing/restoring them.

### Preview, then build

Put schematic files in `%LOCALAPPDATA%\BaritoneBedrock\schematics\`, then use:

```text
#schematic load "house.litematic" ~5 ~ ~
#schematic rotate 90
#schematic materials
#schematic build
```

### Validation and limits

- Windows x64 RelWithDebInfo build and **59 passing core tests**. Preview, placement editing, invalid-file handling and a one-block automatic build were checked in an existing Minecraft world; the test block was removed and settings restored.
- The preview uses colored translucent cubes and outlines, capped at 512 differences within 16 blocks, rather than textured block models. Java mod binaries, arbitrary block-entity/entity data and every Java block state are not reproduced.
- This is not full Java behavioral parity: seed-based Nether terrain prediction, native chat Tab insertion and rich Java chat integration remain unimplemented. Large-build and long-distance flight campaigns have not been fully revalidated.
- See the [schematic guide](https://github.com/miked06/baritone-bedrock/blob/v1.4.0/docs/SCHEMATICS.md) and [Java/Bedrock feature comparison](https://github.com/miked06/baritone-bedrock/blob/v1.4.0/docs/FEATURE_COMPARISON.md) for the exact scope.

## 1.3.0

Compared against Baritone Java 26.3 at `25111daedf1d59e6a8dfb5a3e61885cdb8d953df`. See [the feature audit](docs/archive/JAVA_PARITY_AUDIT.md) for scope, verification and remaining differences.

### Added

- Block-state selectors for searching/mining and selection placement, named settings profiles, the `#c` alias, interactive `#click` goals/drag selections, and `#complete` suggestions.
- Normal asynchronous disconnect on arrival, configurable depth rendering, translucent cached-terrain surfaces, filled goal beams, and flight ray/hitbox diagnostics.
- Bounded chunk packing, flight cache culling, and an arena allocator option for flight searches.

### Fixed

- Replacement masks persist after breaking the old block and reset through schematic wrappers/repeats.
- Tool planning respects `autoTool=false`; inventory pickaxe retrieval considers efficiency and remaining durability. Water costs account for Depth Strider.
- `extendCacheOnThreshold` controls scans and rejects stale cached locations. Failed cache writes stay dirty so memory pruning cannot discard unsaved data.
- Missing profile files preserve current settings; overflowing vector/color components are rejected.

## 1.2.0

Supports Minecraft Bedrock 26.60 for Windows (package `1.26.6005.0`). This build replaces support for package `1.26.5203.0`.

### Changed

- All built-in output is now in English: command help and argument names, chat messages, process status, notifications, diagnostics, and settings/cache/schematic errors.

### Fixed

- Updated 13 function/global signatures, client map layout, player and world offsets, and inventory request offsets for 26.60.
- Updated the render context and camera origin offsets, and the scalar `Tessellator::color` calling convention. Using the previous tessellator offset could corrupt a lifetime control block and crash the game on a later frame.
- Main-inventory transfers use the game's server-authorized inventory-open request, wait for the response, and close the temporary screen. Bot movement pauses during the transfer; an inventory opened by the player stays open. Updated `#ism` diagnostics for the new manager layout.

### Added

- Exact package-version check before accessing game objects or installing hooks. Unsupported packages are logged and the DLL unloads.
- Runtime rejection of ambiguous signatures and an offline checker, `tools/sigcheck.py`, with optional JSON output.
- Reverse engineering notes for 26.60 in `docs/DEVELOPMENT.md`.

### Validation

- RelWithDebInfo build and offline core tests pass.
- All 27 signatures match uniquely in the 26.60 dump and resolve during injection.
- Checked in game: player/world diagnostics, entity listing, short navigation over uneven terrain, goal rendering, survival block placement and mining with automatic tool selection, durability and drops, hotbar/main inventory transfers (empty and occupied slots), automatic pickaxe retrieval, a one-block selection build with automatic material retrieval, and unload/reinjection.
- Complete farming, schematic-building, elytra and water-clutch scenarios have not been repeated on 26.60.

## 1.1.0

Supports Minecraft Bedrock 26.52 (package 1.26.5203.0), like 1.0.0.

### Added

- **Diagonal parkour.** The bot can now jump over a gap along a diagonal: 2 blocks diagonally, 3 when it can sprint, landing at the same height. Before, two blocks that only met diagonally across a gap had no path at all, because Baritone only jumps along the four axes. It never jumps over lava, needs head room and clear corner cells (the body sweeps through them), and follows `allowParkour`.
- **Thick render lines.** `pathRenderLineWidthPixels`, `goalRenderLineWidthPixels` and `selectionLineWidth` are now applied: lines wider than one pixel are drawn as two crossed ribbons, so the path, the goal and the selections are easy to see in game.
- `#quiet [on|off]` developer command: hides the bot's chat messages (they still go to `log.txt`), handy for screenshots and videos.

### Fixed

- **Builder:** when a path has to place a block where the schematic wants one (for example bridging over a gap that is part of the build), the bot now uses the schematic's block, like Baritone's `placeAt`. Before, it only looked for throwaway blocks and could get stuck.
- **Builder:** when the path to the blocks to place keeps failing, the bot now says so once in the chat, with the usual cause: no throwaway blocks to pillar or bridge with. Before, it retried silently forever.

### Changed

- `#proc` shows when a path calculation is in progress.
- With `chatDebug`, each path calculation reports its result (success, segment, failure and why) and the builder lists the goals it is working towards.

### Known issues

- A build whose lowest blocks float above the ground can stay without any goal to walk to before it is finished.
- During some elytra flights the automatic firework clicks are not detected, and the bot asks the player to fire the rockets.
- Thick lines have a width in blocks, so a path segment passing right next to the camera looks very wide.
- When the player's game mode is Bedrock's "Default" (the world's default mode), creative mode is not detected; use `/gamemode creative` explicitly.

## 1.0.0

First release: Baritone ported to Minecraft Bedrock 26.52 for Windows as an injected DLL.

- Pathfinding with Baritone's A*, cost model and movements (walk, sprint, ascend, descend, fall, diagonal, pillar, parkour, ladders, swimming), long trips in segments, long-distance chunk cache.
- Processes: `#goto`, `#mine`, `#follow`, `#explore`, `#farm`, `#build` (`.mcstructure`, `.schem`, `.litematic`, `.schematic`), `#sel`, `#tunnel`, `#elytra`, waypoints, backfill.
- Water bucket falls, elytra flight with automatic fireworks and safe landing, inventory management.
- All of Baritone's commands and settings, rendering of the path, goals and selections, Windows notifications.
- See [docs/PARITY.md](docs/PARITY.md) for the differences with Baritone Java.

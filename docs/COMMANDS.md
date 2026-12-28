# Commands

Type commands in the Minecraft chat, starting with the prefix `#` (setting `prefix`). They are handled by the bot and never sent to the server. `#help` lists them in game and `#help <command>` shows one.

Conventions used below:

- `<x y z>` are block coordinates. `~` means "relative to the player": `#goto ~10 ~ ~-5`.
- `[...]` is optional, `a | b` means "one of".
- `<block>` is a block name, with or without `minecraft:` (`diamond_ore`, `minecraft:oak_log`).
- State selectors use Bedrock properties: `#find oak_log[pillar_axis=y]`. Use `#nbt` to inspect nearby block states. Selection fills can request orientation states, for example `#sel set oak_log[pillar_axis=x]`.

You can also type a setting name directly: `#allowBreak false` is the same as `#set allowBreak false`, and `#allowBreak` alone toggles it.

## Contents

- [Moving](#moving)
- [Mining and gathering](#mining-and-gathering)
- [Building and selections](#building-and-selections)
- [Elytra](#elytra)
- [Exploring and farming](#exploring-and-farming)
- [Production, stations and storage](#production-stations-and-storage)
- [Automation](#automation)
- [Waypoints](#waypoints)
- [Long-distance cache](#long-distance-cache)
- [Control](#control)
- [Settings](#settings)
- [Developer commands](#developer-commands)

## Moving

| Command | Description |
|---|---|
| `#goto <x y z>` | Walk to a block. |
| `#parkour <x y z>` | Reach a block using movement only. Baritone can open shulker boxes to jump on their lids. It will neither break nor place blocks along this route. |
| `#goto <x z>` | Walk to a column, at any height. |
| `#goto <y>` | Go up or down to a height. |
| `#goto <block>` | Walk to the closest block of that type (`#goto crafting_table`). Looks in loaded chunks and in the long-distance cache. |
| `#goal [x y z \| x z \| y \| clear]` | Set the goal without moving (no argument: your position). `#goal clear` removes it. |
| `#path` | Start walking to the current goal. |
| `#thisway <distance>` (`#forward`) | Walk straight in the direction you look. |
| `#invert` | Run away from the current goal. |
| `#come` | Walk to the camera's position. |
| `#click` | Aim with the crosshair, then left click to go there, right click to go above, or hold left and change aim to select a box. |
| `#click cancel` / `#click here` | Cancel click mode / immediately walk above the aimed block. |
| `#surface` (`#top`) | Go up to the surface. |
| `#axis` (`#highway`) | Go to the closest axis or diagonal (at `axisHeight`). |
| `#follow players` | Follow every player. |
| `#follow player <name>` | Follow one player. |
| `#follow entities` / `#follow entity <type>` | Follow entities, or entities of one type (`#follow entity zombie`). All follow modes accept trailing filters: `baby`/`adult` (age), `name:<text>` (custom name-tag name), `dist:<n>` (max distance, overrides the `followTargetMaxDistance` setting). |
| `#rail add <name> [x y z]` / `#rail list` / `#rail remove <name>` | Register, list or remove stations in the current dimension. Use a loaded rail block. |
| `#rail inspect <name>` / `#rail inspect x y z` | Check whether a rail can brake a cart and provide safe dismount space. |
| `#rail route <from> <to>` | Check the connected rails and the destination platform. |
| `#rail go <from> <to>` / `#rail status` | Board a passenger minecart near the departure station and ride to a prepared braking platform. See [rail setup and validation](WINDOWS_NEXT.md#minecart-routes). |
| `#portal <add\|remove\|link\|unlink\|list\|route\|go\|scale>` | Register dimension links (overworld/nether/end), plan a route through them and walk to the next portal. |
| `#vehicle board boat\|horse`, `#vehicle goto boat\|horse x y z`, `#vehicle dismount` | Ride a boat or a saddled adult mount across wide water/ground corridors. |
| `#mapgoto world_key dimension x z` | Navigate to a point picked on the control panel map (the world and dimension are checked first). |

**Examples**

```text
#goto ~ 12 ~             dig down to Y=12 under you
#goto 0 0                walk to the world's center at any height
#goal 500 64 500
#path
```

## Mining and gathering

`#shulker inspect <slot>` reads a portable box in inventory slots 1–36.
`#shulker withdraw <hotbarSlot> <item> <count> <x y z>` places the box,
withdraws supplies and recovers it in Survival. See [portable shulker setup](WINDOWS_NEXT.md#portable-shulker-withdrawal).

| Command | Description |
|---|---|
| `#mine [amount] <block> [block...]` | Mine these blocks and pick up the drops. Stops after `amount` blocks if given. |
| `#pickup [item...]` | Pick up items on the ground (all of them, or only these). |
| `#tunnel` | Dig a 1×2 tunnel straight ahead. |
| `#tunnel <height> <width> <depth>` | Clear a box of that size in front of you, using the builder. |
| `#blacklist` | During `#goto <block>` or `#mine`: ignore the closest target. |
| `#find <block> [block...]` | List the known positions of these blocks. |
| `#mining <plan\|start> <vein\|tunnel\|branch> [objectiveBlock]` | Survey, then excavate a bounded mining layout inside the current selection. `plan` reports cells to break without touching anything. |
| `#quarry plan\|start [lights]\|status\|unload location\|unload off` | Excavate the selection top-down, layer by layer, preserving a perimeter access ramp. Selections below 5×5 or on sloped/wet terrain are refused by the preflight. |

`#mine` understands ore families:

- An ore includes its deepslate variant: `diamond_ore` also mines `deepslate_diamond_ore`.
- An item name means its ores: `diamond`, `iron`, `gold`, `coal`, `lapis`, `redstone`, `emerald`, `copper`, `quartz`, `netherite` (ancient debris).
- In the nether, `gold` also mines `nether_gold_ore`. Java names like `nether_quartz_ore` work too.
- `wood` (or `log`, `logs`, `tree`) means every natural log, bark block and nether stem: `oak_log`, `spruce_log`... `crimson_stem`. `leaves` and `planks` work the same way. Bedrock no longer has single `wood`, `log` or `leaves` blocks.

When nothing matching is known and the blocks are found on the surface (logs, sand, flowers...), the bot walks away from where it started on the surface while it keeps scanning the chunks that come into range. When no ore is known, the bot goes down to a mining level and branch-mines: `legitMineYLevel` (-59, diamonds) by default, or the best level of the ore (iron 16, gold -16, lapis 0, coal/copper/emerald 48; in the nether 15, quartz and nether gold 30). In survival you need a good enough pickaxe in your hotbar; in creative everything breaks at once.

```text
#mine 64 diamond
#mine 32 wood
#mine iron coal
#mine ancient_debris
```

## Building and selections

| Command | Description |
|---|---|
| `#build` | List the files in the `schematics` folder. |
| `#build <file> [x y z]` | Build a schematic at your position, or at `x y z`. |
| `#schematic load <file> [x y z]` | Preview a file without building. Quote filenames containing spaces. Aliases: `#schem`, `#blueprint`. |
| `#schematic list [page]` / `#schematic info` | List supported files / inspect the loaded placement. |
| `#schematic move x y z` / `#schematic move here` | Move relative to the current placement with `~`, or place it at your feet. |
| `#schematic rotate <degrees>` / `#schematic mirror <none\|x\|z>` | Set the placement's rotation (multiples of 90) / reflected axis. |
| `#schematic layer <all\|y\|yMin yMax>` | Restrict both preview and build to local zero-based layers. |
| `#schematic preview <on\|off>` / `#schematic materials [page]` | Toggle the ghost / count material block positions. |
| `#schematic build` / `#schematic clear` | Build the previewed placement / stop and unload it. |
| `#schematica` / `#litematica` | Build the loaded Bedrock placement. With a filename, load a preview; schematic subcommands also work. |
| `#schematic verify` / `#schematic survey [full]` / `#schematic issues [missing\|wrong\|extra\|unknown] [page]` | Compare the world against the placement and list differences by category. |
| `#export <name.mcstructure>` | Export the newest selection's loaded blocks (and supported states) to a `.mcstructure` file in the schematics folder. |
| `#preview3d <output.html>` | Export the transformed placement to a local interactive 3D viewer page. |
| `#ghostpack <load folder\|status\|off>` | Dress the nearby schematic preview with PNG textures from a local resource-pack folder. |
| `#technical` | Audit the loaded schematic for components/states that need manual construction checks. |
| `#assist on\|off\|status` | Guide manual placement by hand: highlights the next block and selects the matching hotbar material. |
| `#history list\|undo [count]\|clear` | List block changes the bot made this session and conditionally restore them (undo pauses asking for the needed material when it is not in reach). |
| `#construction plan\|start [temporary\|permanent] [supportBlock] [depth]`, `#construction checkpoint`, `#construction recover` | Plan foundations under the loaded placement, build with checkpointing, and recover an interrupted build. |
| `#road x1 y1 z1 x2 y2 z2 width stone\|cobblestone\|dirt [lightInterval]` | Preview a bounded road or bridge between two points. |
| `#hub <x1> <z1> <x2> <z2> [y]` | Preview a Nether hub tunnel between two overworld points (scaled 1:8), then build it with `#schematic build` in the Nether. |
| `#sel pos1 [x y z]` / `#sel pos2 [x y z]` | Set the corners of a selection (your position by default). Each `pos2` adds a selection: you can have several. |
| `#sel clear` / `#sel undo` | Remove all selections / the last corner or selection. |
| `#sel set <block>` | Fill the selections. |
| `#sel walls <block>` | Build the walls of the selections. |
| `#sel shell <block>` | Build walls, floor and ceiling. |
| `#sel sphere <block>` / `#sel hsphere <block>` | Build a sphere (filled / hollow) inside the selection. |
| `#sel cylinder <block> [x\|y\|z]` / `#sel hcylinder <block> [x\|y\|z]` | Build a cylinder along an axis (default `y`). |
| `#sel cleararea` | Empty the selections. |
| `#sel replace <from...> <to>` | Replace blocks in the selections. |
| `#sel copy` / `#sel paste [x y z]` | Copy the selection and build a copy somewhere else. |
| `#sel expand\|contract\|shift [a\|newest\|oldest] <direction> <n>` | Grow, shrink or move one or all selections (`north`, `south`, `east`, `west`, `up`, `down`). |

Supported schematic formats, put in `%LOCALAPPDATA%\BaritoneBedrock\schematics\`:

For the recommended preview-first workflow, color legend, transformations and limits, see [SCHEMATICS.md](SCHEMATICS.md). `#build <file>` remains the direct-build workflow with global file-transform settings.

| Format | Origin |
|---|---|
| `.mcstructure` | Bedrock structure blocks, Bedrock editors |
| `.schem` | WorldEdit / Sponge v1–v3 |
| `.litematic` | Litematica |
| `.schematic` | MCEdit (before 1.13, numeric ids) |

Java block names are converted to Bedrock names. The builder reproduces the orientation of stairs, logs and pillars, slabs, furnaces, chests and pumpkins by clicking the right face from the right spot. Blocks come from your hotbar, or from your whole inventory with `allowInventory`.

Useful builder settings: `buildIgnoreExisting`, `buildIgnoreBlocks`, `buildSubstitutes`, `buildInLayers`, `layerOrder`, `layerHeight`, `buildRepeat`, `buildRepeatCount`, `mapArtMode`, `buildOnlySelection`, `schematicOrientationX/Y/Z`, `buildSchematicRotation`, `buildSchematicMirror`. See [SETTINGS.md](SETTINGS.md).

```text
#sel pos1
#sel pos2 ~10 ~5 ~10
#sel hsphere glass
#build castle.schem 100 70 -40
```

## Elytra

| Command | Description |
|---|---|
| `#elytra` | Fly to the last goal set with `#goal` / `#goto` (a column or a block). |
| `#elytra <x z>` / `#elytra <x y z>` | Fly to these coordinates. |
| `#elytra reset` | Plan the current flight again from scratch. |
| `#elytra repack` | Read the loaded chunks again. |
| `#elytra supported` | Tell whether elytra flight is available. |

You need an elytra on and fireworks in your inventory. By default you take off yourself (jump, then jump again in the air) and the bot takes over as soon as you glide; with `elytraAutoJump` it takes off by itself. The bot fires rockets when it needs speed, flies around obstacles, then spirals down and lands, and walks the rest of the way.

It lands early if the elytra is almost broken (`elytraMinimumDurability`) or fireworks run low (`elytraMinFireworksBeforeLanding`), on solid ground away from water, and swaps a worn elytra for a better one from the inventory (`elytraAutoSwap`). The first `#elytra` shows a short notice; set `elytraTermsAccepted` to hide it.

## Exploring and farming

| Command | Description |
|---|---|
| `#explore [x z]` | Visit chunks never loaded before, in a spiral around you or `x z`. |
| `#explorefilter <file.json> [invert]` | Chunks to treat as already explored: a JSON list `[{"x": 0, "z": 0}, ...]` in the data folder. |
| `#farm [radius]` | Harvest ripe crops, replant, use bone meal and pick up the drops. |
| `#breed <species> <babies> [radius] [name:<text>]` | Repeatedly feed a species (`cow`, `mooshroom`, `sheep`, `chicken`, `pig`, `rabbit`) until that many babies are born (breeders are adults; `name:` restricts to animals with that custom name). Needs the animals' feed in the inventory. |
| `#animals list\|breed species count [radius] [name:<text>]\|harvest species count keep [radius] [name:<text>]` | List nearby animals (with age/custom name), breed a counted number of adults, or harvest animals while keeping at least `keep` adults; `name:` restricts targets to that custom name. |
| `#trees [count]` | Harvest complete trees inside the selection and replant matching saplings. |
| `#harvest sugar_cane\|bamboo\|cactus\|pumpkin\|melon additional [radius]` | Harvest one of these crops up to an observed inventory target, preserving the base stems. |
| `#fish` / `#fish stop` / `#fish status` | Fish from nearby water: cast, reel in on a bite (the bobber dipping under), collect the catch and repeat. The bot stays still while fishing. |
| `#findbiome <snowy\|desert\|jungle\|savanna\|badlands\|mushroom\|deep_dark\|taiga\|mangrove\|cherry\|pale_garden\|stop>` | Announce when nearby terrain matches the biome heuristic while you travel or `#explore`. |

## Waypoints

Waypoints are saved per world. The bot adds `death` when you die and `bed` when you sleep (`doDeathWaypoints`, `doBedWaypoints`).

| Command | Description |
|---|---|
| `#wp list [tag] [page]` | List waypoints. |
| `#wp save [tag] [name] [x y z]` | Save a waypoint (your position by default). |
| `#wp info <name\|tag>` | Show a waypoint. |
| `#wp goto <name\|tag>` / `#wp goal <name\|tag>` | Walk to a waypoint / set it as the goal. |
| `#wp delete <name\|tag>` | Delete a waypoint. |
| `#wp clear <tag>` | Delete every waypoint with a tag. |
| `#wp restore <n>` | Bring back deleted waypoints. |
| `#sethome` / `#home` | Save / go to your `home` waypoint. |

`#waypoint` and `#waypoints` are aliases of `#wp`. When several waypoints share a name, add `@ <date>` to pick one.

## Long-distance cache

Every chunk the bot sees is remembered in 2 bits per block (air, water, avoid, solid), plus the position of interesting blocks (chests, portals, spawners, rare ores...). The pathfinder plans through these chunks even when they are not loaded, and `#mine`, `#goto <block>` and `#find` search them.

| Command | Description |
|---|---|
| `#repack` (`#rescan`) | Put the loaded chunks into the cache again. |
| `#saveall` / `#reloadall` | Write the cache to disk / read it back. |
| `#render` | Read every loaded chunk again. |
| `#gc` | Free memory (cache regions far from the player). |

Setting: `chunkCaching` (on by default).

## Control

| Command | Description |
|---|---|
| `#stop` (`#cancel`, `#c`) | Stop everything, including click mode. |
| `#forcecancel` | Stop everything, even in the middle of a movement. |
| `#pause` (`#p`, `#paws`) / `#resume` (`#r`, `#unpause`, `#unpaws`) | Pause the current task / continue it. |
| `#paused` | Tell whether the bot is paused. |
| `#proc` | Show the process in control and its goal. |
| `#eta` | Estimated time to the end of the segment and to the goal. |
| `#version` | Show the version. |
| `#help [page\|command]` (`#?`) | List commands / show one. |
| `#complete [prefix...]` | Suggest commands, settings and arguments. Examples: `#complete go`, `#complete set toggle allow`, `#complete set allowBreak`, `#complete find oak_log[pillar_`. |
| `#unload` | Unload the DLL cleanly. |
| `#unfault` | Turn the bot back on after it caught an internal error. |
| `#litematica`, `#schematica` | Native Bedrock placement bridge; see [schematic preview and building](SCHEMATICS.md). The Java mods themselves are not loaded. |

## Settings

| Command | Description |
|---|---|
| `#set <name> <value>` (aliases: `#setting`, `#settings`) | Change a setting. |
| `#set <name>` | Show a setting. |
| `#set toggle <name>` | Toggle a boolean. |
| `#set reset <name\|all>` | Back to the default. |
| `#set list [page]` / `#set modified [filter] [page]` | List all / changed settings. |
| `#set save [file]` / `#set load [file]` | Write / read a settings profile (default: `settings.txt` in the data folder). Loading resets defaults first; a missing file preserves current values. |
| `#modified` (`#mod`, `#modifiedsettings`, `#baritone`) | List the changed settings. |
| `#reset [all\|name]` | Reset settings. |
| `#profile save\|load <name>` / `#profile list` | Save or load named settings profiles (in `profiles\` in the data folder). |

The full list is in [SETTINGS.md](SETTINGS.md).

## Production, stations and storage

Stations (crafting table, furnace, enchanting table, anvil, grindstone, chests...) are registered by name; production commands then walk to them, use the game's own screens and confirm every server response before continuing.

| Command | Description |
|---|---|
| `#craft list [item]` | List recipes visible in the open crafting interface for an item. Recipe tabs are selected automatically. |
| `#craft once <item>` | Craft one batch of an item at the open crafting table, using the normal recipe-book selection. |
| `#craft plan <item> <count>` / `#craft status` / `#craft state` | Show the ingredient plan / recursive production status / raw crafting-interface state. |
| `#craft auto <station> <item> <count> [supply <location>]` / `#craft <station> <item> <count>` | Full recursive production: walk to the station, gather/craft intermediates, craft the target and confirm the output. With `supply <location>`, missing ingredients are first withdrawn from that registered storage location (trips included; progress via `#produce status`). |
| `#gather [full\|remaining] [chest...]`, `#gather list\|status\|stop`, `#gather exclude\|include <item>`, `#gather craft <table> [furnace]` | Mine (and optionally craft) every material of the loaded schematic, depositing at registered chests. |
| `#produce <table> <item> <additional> [supply\|-] [delivery\|-] [furnace\|-] [farmRadius]`, `#produce status` | Gather, harvest, smelt or craft whatever is missing for an item, then optionally deliver it somewhere. |
| `#recipe <list\|set\|remove\|load\|save\|reset>` | Maintain the ingredient-dependency descriptions used by recursive production (native recipes stay authoritative). |
| `#smelt <station> <input> <output> <count> <fuel> <fuelCount>` | Load one empty registered furnace, wait for the smelt and collect the confirmed output. |
| `#smith <station> <inputSlot> <materialSlot> [templateSlot] [repeats]` / `#smith status` | Upgrade or trim an item at a registered smithing table via screen-path tap deposits (slots 0-35; template optional for plain material upgrades). |
| `#stonecut <station> <inputSlot> <outputItem> [repeats]` / `#stonecut status` | Cut stone-family blocks at a registered stonecutter (`minecraft:stonecutter_block` on 1.26) via screen-path tap deposit; the recipe selection step is still being mapped. |
| `#workshop start <input> <output> <count> <fuel> <fuelCount> <station...>` / `#workshop status` | Spread a smelting batch over several registered furnaces and collect the outputs. |
| `#enchant <station> <itemSlot> <lapisSlot> <option 1-3>` / `#enchant status` | Enchant the item in an inventory slot (0-35) at a registered enchanting table. Deposits go through the screen's own place path so the server sends its option list; all three options are confirmed end to end on 26.71. Enchanting an already-enchanted item may not be offered options by the server. |
| `#trade <giveSlot> <count> [maxTrades]` / `#trade status` | Trade repeatedly with the nearest villager: selects the offer that buys the given item, deposits through the screen's place path, executes the native trade action and takes the output, looping until the stack or the offer runs out. Single-ingredient offers only (the given item must be the offer's first buy item); verified live on 26.71. |
| `#repair preview\|start <anvil\|grindstone> <station> <toolSlot> <materialSlot> <materialCount> <maxLevels>` | Repair a tool at a registered anvil or grindstone, previewing cost first and confirming each server action. |
| `#repair mend <xpSource> <toolSlot> <targetPercent> <timeoutSeconds>` | Mend a tool by using a real XP source (bottles, etc.) until the target durability is reached. |
| `#repair open <station>` / `#repair close` / `#repair status` | Open a registered repair station / close the bot-owned container / show repair state. |
| `#storage add <name> <x y z>` / `#storage remove <name>` / `#storage list` | Register named containers (chests, stations...) for production and logistics. |
| `#storage open <name>` / `#storage inspect` | Open a registered container / list the open container's views and contents. |
| `#storage scan\|find\|sort` | Survey registered containers, locate an item, or sort contents into order. |
| `#storage withdraw\|deposit <name> <item> [count]` | Move supplies between the inventory and a registered container. |
| `#restock <item> <target> [source]` / `#restock auto on [source]\|off\|status` | Keep absolute inventory targets topped up from a source, resuming a paused builder after a confirmed supply trip. |
| `#loadout capture\|set\|list\|check\|equip\|use\|off\|remove\|load\|reset` | Save inventory quantities and hotbar roles as named loadouts, equip them, and preserve minimum reserves. |
| `#merge <sourceSlot> <destinationSlot> <count>` | Move part of a stack onto a compatible pile through a normal server request. |

## Automation

| Command | Description |
|---|---|
| `#survival on\|off`, `#survival home x y z`, `#survival threshold food health` | Eat safe food, retreat from nearby hostiles and return home for supplies. |
| `#autototem on\|off\|status` | Keep a totem of undying in the offhand, refilling it from the inventory when missing or popped (setting `autoTotem`, off by default). |
| `#deathrecovery on\|off\|status` | After respawning, walk back to the death location, pick up the dropped items and re-equip the active loadout (setting `deathRecovery`, off by default). |
| `#autoeffects on\|off\|status` | Manage status effects from the hotbar: drink milk to clear negative effects (unless a managed buff is up), fire resistance in the Nether, water breathing while in water, and night vision underground or outside the Overworld (setting `autoEffects`, off by default). |
| `#autoequip on\|off\|status` | Automatically wear the best available armor (defense, then mending, then durability), replacing worn pieces and bringing spares from the main inventory; an elytra in the chest slot is never replaced (setting `autoEquip`, off by default). |
| `#shieldassist on\|off\|status` | Raise the offhand shield against nearby melee threats (within 4.5 blocks) and incoming projectiles (tracked over consecutive ticks); the shield must be in the offhand, is not raised while a block/food/bow is held, and moving it back to the main hand overrides until the threat clears (setting `shieldAssist`, off by default). Auto-totem keeps priority for the offhand. |
| `#emergencyescape on\|off\|status` | Hazard reflex layer above pathfinding: hop out of lava, swim to the surface when drowning, break out of cobwebs/powder snow, and place a block under a void fall (setting `emergencyEscape`, off by default). |
| `#pearl <x> <y> <z>\|status` | Throw an ender pearl at a target block with a simulated ballistic aim (pitch scan over gravity/drag), from the hotbar or main inventory (`~` relative offsets allowed); refuses lava/fire landings, the teleport resets fall distance. |
| `#riptide <x> <y> <z>\|status` | Launch yourself toward a target block with a riptide trident (must be in water; the trident is charged like a bow, then released; `~` relative offsets allowed); refuses lava/fire landings and aborts early when no boost happens. |
| `#rule add <trigger> <action...>\|list\|remove <index>\|clear\|on\|off\|status` | Bind automations together (per-session rules, edge-triggered with a 10 s cooldown): triggers `health<N`, `hunger<N`, `invfull`, `hostile[:dist]`, `item:<name>`, `noitem:<name>`; actions `eat` (forced eat cycle), `flee` (run from the nearest hostile), `stop`, `goto x y z`, `deposit <location> <item> <count>`. |
| `#cure` / `#cure status` / `#cure stop` | Cure the nearest zombie villager: throws a splash weakness potion at it, feeds a golden apple and waits at a distance until it turns back into a villager. Both items must be in the inventory (main-inventory stacks are swapped into the hotbar). |
| `#maintenance on [remainingPercent]\|off\|check` | Automatically replace worn tools with spares through confirmed swaps; pauses if no suitable spare is available. |
| `#afk on\|off\|status` | Hop periodically so an idle session is not kicked (pauses while the bot works). |
| `#task add\|list\|resume\|pause\|retry\|clear\|configure` (`#queue`) | Persistent, world-specific task workflows with conditions and recovery, saved between sessions. |
| `#workflow node\|list\|run\|pause\|restart\|clear` | Edit and run a bounded workflow graph (inventory branches, loops, failure paths). |
| `#protect add <name> entry\|modify\|both`, `#protect remove <name>`, `#protect list` | Persist protected zones from the newest selection; the bot avoids breaking/placing there. |
| `#highlight <block...> \| clear \| list` | Outline chosen block types through walls within `highlightBlocksRadius` (ores in their drop color). Only highlighted types are outlined. |

## Developer commands

These read the game's memory and help when updating the bot to a new game version. They are safe to run but print raw data to `log.txt`.

| Command | Description |
|---|---|
| `#debug` (`#info`) | What the bot reads from the game: position, block under the feet, held item, armor, hunger, effects, the game's target. Run it first after a game update. |
| `#world` | State of the world snapshot. |
| `#calc <x> [y] <z>` / `#calc clear` | Preview a path without moving, then hide it with `clear`. Reports estimated travel time, required block changes, nearby hazards, drops and movements planned from cached chunks. The in-game overlay uses cyan for the route, red for break, green for placement and amber for nearby hazards. |
| `#cost` | Cost of every movement from the player's position. |
| `#terrain dump [radius] [below] [above] [x y z]` | Write the blocks around you, or around `x y z` (default 32 around, 16 below, 32 above), with the properties the pathfinder gives them, to `terrain	errain_<x>_<y>_<z>.txt`. The `dev_replay_terrain_dump` test replays a path problem from such a file: set `BARITONE_TERRAIN` to the file, `BARITONE_GOAL` to `x y z` and optionally `BARITONE_START`, then run `baritone_tests.exe --filter dev_replay`. `BARITONE_SWEEP="x0 x1 z0 z1"` lists the standing places of that area the bot can reach. |
| `#inv [all]` (`#hotbar`) | Hotbar (or whole inventory) contents. |
| `#entities` (`#ent`) | Loaded entities. |
| `#perf [on\|off\|reset]` | Opt-in rolling timings in milliseconds: mean, p95, p99 and maximum for game-frame intervals, bot work, scanning, preview/rendering and background loads. Reports Minecraft's current and peak working set and private allocation. `on` starts a fresh capture; `off` stops and reports; no argument reports the current capture. The last 4096 samples per metric are retained; `n` counts all recorded samples. Disabled by default. |
| `#nbt [dx dy dz]` | Block states of a block near the player. |
| `#bactor <x y z> [index] [bytes]` | Call a `BlockSource` virtual function (default 3, `getBlockEntity`) on a position and dump the object it returns to `log.txt`. Used to find block entity fields, such as the shulker box facing, after a game update. |
| `#ecs <Component...>` / `#ecsdump <Component> [bytes]` | Does the player have these EnTT components / raw content of one. |
| `#attrs` | Player attributes (health, hunger, speed...). |
| `#quiet [on\|off]` | Hide the bot's messages from the chat (screenshots, videos); they still go to `log.txt`. |
| `#vt <object> [count]` / `#hex <object> [size]` / `#hexat <address> [size]` | Dump a vtable or memory to the log. |
| `#ism [slot...]` / `#swap <slot> <slot> [local\|server]` | Inventory request manager state / swap two slots. |
| `#slot <0-8>`, `#walk <ticks> [sprint\|sneak\|normal] [left\|right]`, `#look <yaw> <pitch>`, `#jump <ticks>`, `#break dx dy dz`, `#place dx dy dz`, `#grab <0\|1>` | Low-level tests of input and interaction. |
| `#doctor` | Compatibility and module-prerequisite check (game version, profile, hooks) without changing game state. Run it first when a feature misbehaves after a game update. |
| `#autodiag` | Show what the manual auto tool, auto-eat and water clutch currently see (targeted block, best tool, food, fall height...). |
| `#why` | Recent task status with the concrete reason the last process stopped or failed. |
| `#report <new-output.zip>` | Export a diagnostic archive (log, settings, stats) to inspect before sharing. |
| `#testdiscard <slot> <expectedItem> <expectedCount>` | Dev: discard an exact Creative test stack through the normal inventory action. |
| `#useitem` | Dev: right-click use the held item once (spawn eggs, bottles...). |

# Native module integration notes

Target: Windows package 1.26.6501.0. Generated headers are references; live layouts and virtual functions must be checked for this binary.

- GameMode vtable RVA `0xF1A8E90`: slot 14 `interact(Actor&, Vec3 const&, HandSlot)` at RVA `0x37685D0`, slot 15 attack at `0x3769340`. Register use was checked in disassembly. Calls require live entities, reach/line-of-sight checks and permitted modification at their position.
- The native interaction return value is not an outcome receipt: chicken feeding returned false while the animal entered in-love state. The adapter reports successful dispatch after its checks, and processes separately require observed breeding/death/riding metadata. One feeding and immediate-repeat refusal were checked live.
- ContainerManagerModel: container id `+0x50`, type `+0x51`, MSVC unordered-map object `+0xC8`, linked-list head `+0xD0`. Inventory screen exposes fourteen models in the observed session. Model-name and collection bounds are checked before access.
- ContainerModel: FullContainerName at `+0x30`, item vector at `+0x100`; virtual slot 4 returns size, slot 8 returns ItemStack by model index, slot 13 sets an item. Native ItemStack stride is `0x98`.
- The client inventory model has 27 slots, hotbar nine, combined inventory 36. Network inventory addressing uses the existing verified inventory adapter; UI model indices must not be confused with player inventory indices.
- FullContainerName is 12 bytes: byte enum, optional uint value at `+4`, presence byte `+8`. Native transfer slot info is 40 bytes, slot at `+0xC`, net-id variant at `+0x10`.
- ActorDataFlagComponent stores the actor bitset. Baby is bit 11, in-love 7, saddled 8, tamed 28, riding 2. Missing metadata is treated as unknown, never assumed adult or mountable.
- Crafting controller callback map at manager `+0x60`; verified CraftingContainerManagerController vtable `0xF1B6660`: slot 10 `0x3A47BB0` is the slot-tap handler, slot 16 `0x3A4C250` the normal auto-place-stack recipe path, slot 23 `0x3A282E0` discard. SlotData and AutoPlaceItem are 40 bytes. Recipe model virtual slot 11 returns ItemStackBase via ItemInstance (slot 8 is the empty ItemStack for these models). The crafting screen's proxy is the base container proxy (type 2), not a crafting proxy, so recipe-book callbacks are not reachable through `ScreenController::mProxy`. The recipe-book tap thunk sets screen `+0x13B7` and calls the non-virtual `CraftingScreenController::_handleRecipeSelect` at `0x5029980` with `takeOutput=false` to fill the grid; the slot-tap handler then emits the CraftRecipe/Consume/Take request. A real tap leaves the output on the cursor, so the same handler is called again with an inventory slot and the cursor to place it. This sequence was confirmed live across recipes. The select and slot-tap RVAs are specific to this package.
- ItemStackResponseInfo uses a 40-byte container-info vector at `+0x18`; each slot receipt is 88 bytes, count `+2`, net id `+4`. Native container models update independently of the player's inventory. Reconciliation retains original game-allocated item data, respects the server receipt and updates only the omitted player prediction; furnace models are left to normal server updates.
- Furnace UI model indices are local (zero for each one-slot model), while network slot numbers are input 0, fuel 1 and output 2. Sending fuel as slot 0 was rejected with ItemStackNetResult 50 (FailedToValidateDstSlot). The corrected input/fuel/output sequence was accepted in a live smelting cycle.
- Container closing must queue the UI pop. Immediate deleteContainerManager leaves furnace UI binding callbacks holding expired weak references (observed native crash at `0xCC50ED8`). ClientInstance's scene pointer `+0x5E8` and SceneStack virtual slot 26 (`0x56C490`) schedule one normal pop; the screen's exit path owns container cleanup. Inventory swaps, crafting and furnace completion were checked with this sequence.

Primary reference declarations/implementations:

- [GameMode](https://github.com/LiteLDev/LeviLamina/blob/main/src/mc/world/gamemode/GameMode.h)
- [Container manager](https://github.com/LiteLDev/LeviLamina/blob/main/src/mc/world/containers/managers/models/ContainerManagerModel.h)
- [Container model](https://github.com/LiteLDev/LeviLamina/blob/main/src/mc/world/containers/models/ContainerModel.h)
- [Actor flag access](https://github.com/LiteLDev/LeviLamina/blob/main/src/mc/world/actor/provider/SynchedActorDataAccess.cpp)
- [Intrinsic block-state types/directions](https://learn.microsoft.com/en-us/minecraft/creator/reference/content/blockreference/examples/intrinsicblockstateslist)

Declarations and disassembly checks do not establish end-to-end gameplay support. Individual modules still require tests of request acceptance, refusal, interruption and restored state.

## Windows expansion checks (2026-11-02)

- The inventory-key handler at RVA `0x657D810` takes `ClientInstance*` and the default layout (`0`). Creative inventory opening must follow this complete handler on the frame thread. Sending only InteractPacket action 6 timed out in Creative. Calling LocalPlayer virtual `0xC3` (`0x6DA8900`) directly omitted controller preparation, hit an expired weak-reference assertion and was removed. The same world was saved/reopened to clear the failed UI session. The corrected full-handler path subsequently opened, transferred and closed inventory normally.
- Native main-inventory swaps (slots 18/0 and inverse) and quantity transfers (slots 9/10 and inverse) were accepted after automatic Creative UI opening. Original names, counts and pickaxe damage were verified restored.
- Item `maxStackSize` is byte `+0xA8` in this binary (getter `+0x176E30`, virtual slot 100); do not copy the newer reference header's slot number. Plain compatible stacks require the same Item/Block identity and aux value with no user-data pointer. Unknown metadata never merges.
- The guarded canonical empty ItemStack is at RVA `0x1293AE90`, vtable `0xEFF9E80`, null item/data and count zero. A live fully consumed merge returned source count/net ID zero and restored the original target count correctly.
- A temporary chest at `1164 67 -8` was used for accepted partial deposits, full-source merging into an occupied pile, three-step sorting with an inventory scratch slot, fresh surveys, `#restock item` and `#loadout fill`. Contents were returned, the empty test chest removed, its Creative test item stack discarded through an accepted normal request, and original inventory slots/counts restored. The temporary location/profile/selection were removed.
- Conditional history undo removed an owned cobblestone fixture and confirmed air. Placement history now records the actual replaced/adjacent target rather than the clicked support, avoiding attribution of natural changes in the support block.
- Three-phase Creative construction placed two supports at `1164 67 -8` and `1164 68 -8`, placed the target stone at `1164 69 -8`, then removed both temporary supports. This exposed a builder mismatch-cache bug: a conditional cell becoming ignored after removal remained cached and paused completion. Removing ignored cells from that cache fixed the regression, covered by an offline test. Repeating the native job completed all three phases and final schematic verification reported one matching block, zero differences. Native selected-vein mining then removed the owned target and verified completion; all three fixture cells were checked as air.

## Repair ABI and gameplay checks (2026-11-02/03)

- Active repair controllers are found in the manager's callback map at `+0x60`.
  This binary's anvil controller vtable is RVA `0xF499460`, grindstone
  `0xF497C50`. Both profiles require exact vtable/method matches before calls.
- Virtual slot 8 returns the takeable `ItemStackBase` from the output `SlotData`:
  anvil RVA `0xCC9C7B0`, grindstone `0xCC57970`. The returned preview is an
  `ItemInstance` (`0x80` bytes), not a full `ItemStack` (`0x98` bytes). Native
  preview reads were verified in both interfaces. Anvil cost is `+0xC8`, material
  count `+0x1F4`; these offsets were checked in preview-update disassembly and a
  live one-plank/one-level preview.
- Virtual slot 15 is the normal `handleAutoPlace(SlotData const&, int,
  vector<AutoPlaceItem> const&, vector<AutoPlaceResult>&)` path: anvil
  `0xCC9A9D0`, grindstone `0xCC57F10`. The amount is one. Anvil execution generated
  action 15 (optional recipe), two consume actions and an output transfer in the
  same accepted request. Capturing every request emitted inside this call, then
  observing the improved output, avoids treating dispatch as a completed repair.
  The grindstone output call has not yet been exercised with two damaged tools.
- One-slot UI models do not supply usable network indices by themselves.
  Anvil network container 0 uses slot **1**, material container 1 slot **2**.
  Sending input to slot 0 was refused with result 55 (`CannotPlaceItem`), without
  changing inventory. Normal UI deposit/return traces and corrected automatic
  transfers confirmed the 1/2 mapping. Grindstone containers 50/51 use shared-UI
  slots **16/17**, confirmed by normal UI deposits and accepted returns. Never
  take from anvil/grindstone result-preview containers with a raw transfer.
- Native Creative anvil tests confirmed input transfers, preview-only recovery,
  zero-level cost-ceiling refusal and accepted execution. The wooden pickaxe's
  damage changed from 1 to 0 of 59, one Creative test plank was consumed, and the
  repaired pickaxe was returned to original slot 18. Temporary station blocks,
  Creative item piles and registration/selection were removed; original item
  quantities/slots and selected slot were restored. No new world or game-mode
  change was used.
- Mending's identifier is 26 in the reference `Enchant::Type`. The process waits
  for actual durability changes rather than writing damage or XP. Offline tests
  cover confirmed swaps, real-progress observation, no-progress timeout, health
  loss and slot restoration. A real XP-source repair and Survival XP debit/anvil
  wear still require gameplay validation.

References: [AnvilContainerManagerController](https://github.com/LiteLDev/LeviLamina/blob/main/src/mc/world/containers/managers/controllers/AnvilContainerManagerController.h),
[GrindstoneContainerManagerController](https://github.com/LiteLDev/LeviLamina/blob/main/src/mc/world/containers/managers/controllers/GrindstoneContainerManagerController.h),
[ItemStackNetResult](https://github.com/LiteLDev/LeviLamina/blob/main/src/mc/world/inventory/network/ItemStackNetResult.h),
[Enchant](https://github.com/LiteLDev/LeviLamina/blob/main/src/mc/world/item/enchanting/Enchant.h).

## Enchanting, trading, recipe-book and inventory handlers (26.71 checks, 2026-12-19)

- Enchanting controller table `0x105F55B0` (identified by its custom `registerContainerCallbacks`/`handlePlaceAll` slots; reads the input container enum 22 in `handlePlaceAll`). `EnchantingContainerManagerController::enchantResult(int option)` at `0x7E22850` (0-based option; bounds-checks against the model's option vector, then builds the single craft/consume/place request). `getStatusForOption` at `0x7E22690`; screen `_enchantmentClicked` at `0x14503E0` keeps the controller at screen `+0x12D0`.
- Enchanting model options vector at model `+0x198` (begin/end/capacity), stride 128: cost `+0`, enchants `+8`, name `+0x58`, net id `+0x78`. `recalculateOptions` at `0x7E7B940`; the refresh wrapper at `0x7E35FC0` (invoked with a holder whose `+8` is the controller) sets `mShouldBookBeOpen` (`+0x194`) from the input item then recalculates. Network slots: enchanting input 14, lapis 15 (shared-UI numbering, like anvil 1/2 and grindstone 16/17); both deposits confirmed by server receipts in Survival.
  Live-verified limitation: after a raw-transfer insert the option list fills only briefly (packet) and is cleared by the screen tick's recalculation before the bot can act; manual UI insertion fills persistently. Wrapper/recalculate calls, a gating-byte flip, an out/in retrigger cycle and a mouse-click open were all tried live and still left the list empty - executing the option from the bot remains blocked on the packet handler's fill path (cereal dispatch, packet id 146).
- Enchanting execution resolved on 26.71 (2026-12-20, live-verified options 1-3): deposits must use the screen path, not a raw ItemStackRequest. `EnchantingContainerManagerController::handlePlaceAll` is vtable slot 11 (RVA `0x7E24FC0` in the controller vtable at `0x105F55B0`); the enchanting-input collection routes through the special base path (`0x65C65A0`), everything else through `0x65C6200`. Arguments are `(SelectedSlotInfo{SlotData const* slot, int progressiveTake}, SlotData dst)`. Only this path makes the server generate and send its EnchantOptions list. The model's `recalculateOptions` (`0x7E7B940`) clears the list when its gate getter (object at `[model+0x30]+0x200`, vtable slot 317 -> byte `+0x238`) is non-zero and model vt20 is non-zero; vt20 (`0x7E74520`) forwards to the ItemStackNetManager at `player+0xAF8` (its `isEnabled` byte is at manager `+8`). A MinHook detour on `recalculateOptions` flips both guards only for the duration of the call (gate byte 0 + vt20 stubbed false, original validated against RVA `0x7E74520`) so the no-op branch preserves the server list until the bot polls it and calls `enchantResult` in the same tick. Holding either byte across ticks crashes the game (access violation in an unrelated tick path that branches on the gate byte; net-manager byte breaks request handling). A locally computed list (gate flipped, recalc compute branch) is refused by the server with result 37 (`FailedToEnchant`). Already-enchanted items may not be offered options through this path.
- Trade2 screen (verified live): collections `trade2_ingredient1_item` (network 47, network slot 4), `trade2_ingredient2_item` (48, slot 5), `trade2_result_item` (49). Deposits at those slots are accepted; execution needs offer selection plus the native trade action (Bedrock sends one craft/consume/place request from the created-output slot), which is not yet located. Villager discovery on 26.71: type strings are empty for most actors; the villager template reads numeric type id 16778099.
- Recipe-book select handler relocated to `0x66E3360` (same signature as 26.65: screen, collection name, slot index, take-output flag; screen manager member at `+0x12E0` matches the crafting-screen finder). Inventory-key handler relocated to `0x20FEBF0` (debounced; builds an InteractPacket — vtable `0x10494D30` — with action byte 6 and sends it through the ClientInstance network slot). Both are real prefix checks in `profilecheck.py` (14/14 on the 1.26.7101.0 dump); gameplay validation of recipe-book crafting and of main-inventory swaps through the opened inventory is still pending.
- `#unload` is now a soft unload: it stops the bot, restores the GameMode vtable, drains detours and removes hooks, but keeps the DLL mapped (no `FreeLibraryAndExitThread`) and blocks re-patching the vtable while stopping. Hard-unloading intermittently crashed the game on process exit from the unmapped image; restart the game to load a new build instead.

## Recipe-book tab selection, entity identifiers, unload crash and live excavations (26.71 checks, 2026-12-20)

- Recipe-book tabs populate lazily: only the selected tab's model is filled (`recipe_equipment` had 50 entries while `recipe_construction` read 0), which made `#craft once/auto` and craft-via-gather report "recipe not available" even though the select handler was correct. The native tab setter is `CraftingScreenController::_setLeftSideInventoryTab(this, int tab, bool saveOptions)` at RVA `0x66EAF60` (profile field `recipeTabSelect`; enum `InventoryLeftTabIndex`: Construction=1, Equipment=2, Items=3, Nature=4, Search=5). `CraftProcess` now cycles tabs 1/3/4/2 and re-checks `visibleRecipes` after each selection.
- Screen-controller finder correction: the member at screen `+0x12E0` is a `shared_ptr<CraftingContainerManagerController>` - the same object `controller(player)` returns from the manager callback map - not the container-manager model. Passing `containerManager()` made the finder return null; passing the manager controller fixes it. The scene-stack walk (vector at stack `+0x20/+0x28`, 32-byte entries, scene at `+8`, view at scene `+0x40`, controller at view `+0x40`) is unchanged on 26.71; the finder is now tolerant of view/controller offset drift and validates strictly by that `+0x12E0` member.
- Live-validated end to end on 26.71: `#craft auto <station> stick 1` selected the Construction tab, replayed recipe select, sent the craft requests, confirmed the output and closed the workstation (2 dark oak planks consumed, 4 sticks produced). `#swap`, anvil and enchanting-table opens also re-verified live.
- Entity names on 26.71: `ActorDefinitionIdentifierComponent` storage elements are 8 bytes larger than the documented field layout (trailing qword). With the old `sizeof`, EnTT `try_get` drifted by 8 bytes per element index, so namespace/identifier strings read empty for most actors (measured live: plausible `minecraft` / species strings at +8, +0x10, +0x18, +0x48, +0x50 depending on index). Adding the trailing qword to `ActorDefinitionIdentifier` restored all names (`#entities` shows correct `minecraft:*` for every loaded actor). The numeric `tid` fallbacks remain as a safety net.
- `#unload` crash (fixed): the first soft-unload build still crashed the game ~12 s after unload (WER MoBEX in the DLL). The old order stopped the bot while tick/render detours were still live and then freed MinHook trampolines via `MH_RemoveHook`/`MH_Uninitialize`. The unload now (1) sets a stopping flag so every detour bails straight to its original, (2) disables all hooks and drains running detours with a 250 ms quiescence requirement, (3) only then stops the bot, and (4) never removes hooks or uninitializes MinHook (trampolines stay valid because the DLL stays mapped). Staged `unload stage:` log lines were added. Live-verified: unload completes in under a second and the game keeps running normally afterwards.
- Live excavation checks on 26.71: `#mining start branch` excavated and verified its selected cells; `#quarry start` on a 5x5 selection (66,63,44)-(70,64,48) passed preflight and cleared all 47 blocks with the access ramp preserved (selections below 5x5 or on sloped/wet terrain are refused cleanly by preflight); `#schematic build` placed and verified `test_buches.schem`, the builder pauses cleanly when materials are missing, and `#history undo 1` restored a schematic placement (undo of a mined grass block correctly pauses asking for a grass block item).

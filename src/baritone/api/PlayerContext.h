#pragma once
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "baritone/utils/BlockPos.h"
#include "baritone/utils/Rotation.h"
#include "baritone/world/BlockProps.h"

namespace baritone {

// One hotbar slot as the bot sees it.
struct HotbarStack {
    std::string name;  // "minecraft:diamond_pickaxe", empty if no item
    int count = 0;
    bool isBlock = false;  // places a block
    Tool tool = Tool::None;
    int toolTier = 0;      // 0 none, 1 wood/gold, 2 stone, 3 iron, 4 diamond, 5 netherite
    float toolSpeed = 1;   // vanilla destroy speed multiplier of the tool
    int damage = 0;        // durability used
    int maxDamage = 0;     // 0 = no durability
    int efficiency = 0;    // enchantment levels
    bool silkTouch = false;
    bool mending = false;
    int frostWalker = 0;   // boots
    int depthStrider = 0;  // boots: affects the cost of walking through water
    int maxStackSize = 64;
    // Ephemeral exact identity for supported plain stacks. Empty means merging
    // is unavailable; this key is never a substitute for native/server checks.
    std::string stackKey;
    std::vector<std::pair<int, int>> enchantments;
    std::string customName;
    int potionData = -1;  // Bedrock potion data value, -1 for non-potions
    bool empty() const { return count == 0 || name.empty(); }
};

// An entity of the world, copied (safe to keep after the tick).
struct EntityInfo {
    uint64_t id = 0;       // runtime id
    uint32_t typeId = 0;   // numeric actor type (reliable where the name string is not)
    std::string type;      // "minecraft:zombie", "minecraft:player", "minecraft:item"
    std::string name;      // player name (players only)
    std::string customName;  // name-tag name when readable (may be empty)
    std::string itemName;  // dropped items: "minecraft:diamond"
    int itemCount = 0;
    Vec3d position;        // feet
    bool isPlayer = false;
    bool isItem = false;
    std::optional<bool> baby, inLove, tamed, saddled;
    std::optional<float> health;
    bool dead = false;
};
struct ContainerSlot {
    std::string collection;
    int slot = 0;
    bool playerInventory = false;
    HotbarStack stack;
    uint8_t networkName = 0;
};
enum class TransferState { Idle, Pending, Accepted, Rejected };
struct ShulkerItem {
    std::string name;
    int count = 0;
    bool operator==(const ShulkerItem&) const = default;
};
struct PortableShulker {
    std::string block;
    std::map<int, ShulkerItem> items;
    bool operator==(const PortableShulker&) const = default;
};
struct RecipeOption { std::string collection,item; int slot=0,count=0; };
struct RepairPreview {
    std::string method;
    HotbarStack output;
    int levels = -1, materialCost = 0;
    bool supported = false;
};

// Everything the bot reads from or does to the local player (Baritone's IPlayerContext +
// PlayerController). Implemented on the game side; only used on the game thread.
class PlayerContext {
public:
    virtual ~PlayerContext() = default;

    virtual bool valid() const = 0;
    virtual Vec3d position() const = 0;     // feet: bottom center of the bounding box
    virtual Vec3d eyePosition() const = 0;  // camera height while standing
    virtual Vec3d velocity() const = 0;
    virtual Rotation rotation() const = 0;  // current rotation of the player
    virtual bool onGround() const = 0;
    virtual bool isSneaking() const = 0;
    virtual bool isInWater() const = 0;
    virtual double blockReachDistance() const = 0;

    // Hotbar (slots 0-8) and main inventory (9-35)
    virtual int selectedSlot() const = 0;
    virtual void selectSlot(int slot) = 0;
    virtual HotbarStack hotbar(int slot) const = 0;  // any slot: 0-8 hotbar, 9-35 main inventory
    virtual std::optional<PortableShulker> portableShulker(int /*slot*/) const { return std::nullopt; }
    // worn armor: 0 head, 1 chest, 2 legs, 3 feet (Java getItemBySlot)
    virtual HotbarStack armor(int /*slot*/) const { return {}; }
    virtual HotbarStack offhand() const { return {}; }
    // Swaps two inventory slots through the server (Baritone's windowClick SWAP). False if
    // the request could not be sent; the hotbar changes a few ticks later.
    virtual bool swapSlots(int /*slotA*/, int /*slotB*/) { return false; }
    // A move was sent and the server has not answered yet: the slots are about to change.
    virtual bool inventoryMovePending() const { return false; }
    // Queue a normal leave-world operation after the current player tick.
    virtual bool requestDisconnect() { return false; }
    // Elytra: gliding right now. The platform uses the game's normal right-click path
    // for fireworks, including its server transaction.
    virtual bool isGliding() const { return false; }
    virtual bool isFlying() const { return false; }  // creative flight
    virtual bool isCreative() const { return false; }  // blocks break instantly
    virtual bool isAdventure() const { return false; }
    virtual int foodLevel() const { return 20; }       // hunger 0-20
    virtual float health() const { return 20; }
    virtual bool holdUseItem(bool) { return false; }
    virtual std::optional<bool> ridingState() const { return std::nullopt; }
    // True means the interaction was dispatched, not accepted by the server.
    virtual bool interactEntity(uint64_t) { return false; }
    virtual bool attackEntity(uint64_t) { return false; }
    virtual bool containerOpen() const { return false; }
    virtual bool ownedContainerReady() const { return false; }
    virtual bool adoptOpenContainer() { return false; }
    virtual bool openContainerAt(BlockPos) { return false; }
    virtual void closeOwnedContainer() {}
    // Close the currently open inventory/container screen, whoever opened it.
    virtual void closeOpenContainer() {}
    virtual std::vector<ContainerSlot> containerSlots() const { return {}; }
    virtual bool transferContainerItem(const ContainerSlot&, const ContainerSlot&, int) { return false; }
    virtual TransferState transferState() const { return TransferState::Idle; }
    virtual std::string transferError() const { return {}; }
    virtual std::vector<RecipeOption> recipes(std::string_view = {}) const { return {}; }
    virtual bool craftRecipe(const RecipeOption&) { return false; }
    virtual bool selectRecipeTab(int /*tab*/) { return false; }
    virtual TransferState craftState() const { return TransferState::Idle; }
    virtual std::string craftError() const { return {}; }
    virtual RepairPreview repairPreview() const { return {}; }
    virtual bool takeRepairOutput(const RepairPreview&) { return false; }
    virtual TransferState repairState() const { return TransferState::Idle; }
    virtual std::string repairError() const { return {}; }
    // Runs the open enchanting table's native option handler (option 1..3).
    virtual bool performEnchant(int /*option*/) { return false; }
    virtual int enchantOptionCount() { return -1; }
    virtual bool setEnchantOptionHold(bool /*hold*/) { return false; }
    virtual bool tapEnchantDeposit(int /*inventorySlot*/, const std::string& /*dstCollection*/, int /*count*/) { return false; }
    virtual bool tapSmithDeposit(int /*inventorySlot*/, const std::string& /*dstCollection*/, int /*count*/, int /*dstIndex*/ = 0) { return false; }
    virtual bool tapStonecutterDeposit(int /*inventorySlot*/, const std::string& /*dstCollection*/) { return false; }
    virtual bool selectStonecutterRecipe(const std::string& /*outputItem*/) { return false; }
    virtual bool tapLoomDeposit(int /*inventorySlot*/, const std::string& /*dstCollection*/) { return false; }
    virtual bool selectLoomPattern(int /*patternId*/) { return false; }
    // Station result previews (controller-embedded ItemStackBase) and native
    // takes through handleTakeAll; empty/false when unavailable.
    virtual HotbarStack smithPreview() { return {}; }
    virtual bool smithTake(int /*inventorySlot*/) { return false; }
    virtual HotbarStack loomPreview() { return {}; }
    virtual bool loomTake(int /*inventorySlot*/) { return false; }
    virtual bool tapBrewDeposit(int /*inventorySlot*/, const std::string& /*dstCollection*/, int /*dstIndex*/) { return false; }
    virtual HotbarStack stonecutterPreview() { return {}; }
    virtual bool stonecutterTake(int /*inventorySlot*/) { return false; }
    virtual bool tapCartoDeposit(int /*inventorySlot*/, const std::string& /*dstCollection*/) { return false; }
    virtual HotbarStack cartographyPreview() { return {}; }
    virtual bool cartographyTake(int /*inventorySlot*/) { return false; }
    // Moves one item from an inventory slot into the offhand (opens the
    // inventory screen if needed, sends a tracked transfer, closes it).
    // Call repeatedly; true while in progress or done, false on failure.
    virtual bool moveToOffhand(int /*inventorySlot*/) { return false; }
    virtual bool selectTradeOffer(const std::string& /*item*/, int& /*tier*/, int& /*index*/, int& /*buyCount*/) { return false; }
    virtual bool tapTradeDeposit(int /*inventorySlot*/, const std::string& /*dstCollection*/, int /*count*/) { return false; }
    virtual bool performTrade(int /*tier*/, int /*index*/) { return false; }
    virtual bool tradeCreateResult(const std::string& /*collection*/) { return false; }
    virtual TransferState tradeState() const { return TransferState::Idle; }
    virtual std::string tradeError() const { return {}; }
    virtual TransferState enchantState() const { return TransferState::Idle; }
    virtual std::string enchantError() const { return {}; }
    // Amplifier (0 = level I) of an active effect ("haste", "mining_fatigue"), -1 if none.
    virtual int effectAmplifier(std::string_view) const { return -1; }
    virtual int effectDuration(std::string_view) const { return -1; }
    virtual bool useHeldItem() { return false; }
    // Uses the held item on the first block the game targets, checked every frame, for about
    // the next tick (call it every tick to keep it on). Water bucket clutch: at full speed a
    // fall crosses the reach in one tick.
    virtual void useHeldItemWhenTargeting() {}
    virtual bool slotChangePending() const { return false; }
    // Number of items named `name` in the whole inventory.
    virtual int countItem(std::string_view name) const = 0;

    // Loaded entities except the local player.
    virtual std::vector<EntityInfo> entities() const = 0;
    virtual std::vector<Vec3d> fallingBlockPositions() const {
        std::vector<Vec3d> positions;
        for (const auto& entity : entities())
            if (entity.type == "minecraft:falling_block") positions.push_back(entity.position);
        return positions;
    }
    virtual std::optional<Vec3d> entityPosition(uint64_t id) const {
        for (const auto& entity : entities())
            if (entity.id == id && !entity.dead) return entity.position;
        return std::nullopt;
    }

    // Interaction. `face` is the face of `pos` being clicked.
    // true when the block broke after several ticks of hitting (Java hasBrokenBlock after damage)
    virtual bool startOrContinueBreaking(const BlockPos& pos, Direction face) = 0;
    virtual void stopBreaking() = 0;
    virtual void useItemOn(const BlockPos& pos, Direction face, const Vec3d& hit) = 0;  // place / open doors
    virtual void swingArm() = 0;

    // Re-read the live world around a position into the snapshot before deciding.
    virtual void refreshWorld(const BlockPos& center, int radius) = 0;
};

}  // namespace baritone

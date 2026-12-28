#include "platform/GamePlayerContext.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>
#include <set>
#include <tuple>
#include <cstring>

#include "baritone/Settings.h"
#include "baritone/task/ActionHistory.h"
#include "baritone/world/BlockStateInterface.h"
#include "baritone/utils/RayTrace.h"
#include "core/Log.h"
#include "hooks/GameHooks.h"
#include "platform/WorldTracker.h"
#include "sdk/Game.h"
#include "sdk/Recipes.h"

namespace platform {

using baritone::BlockPos;
using baritone::Vec3d;

namespace {

Vec3d toVec(const sdk::Vec3& v) {
    return {v.x, v.y, v.z};
}

sdk::BlockPos toSdk(const BlockPos& p) {
    return {p.x, p.y, p.z};
}

struct ToolInfo {
    baritone::Tool tool = baritone::Tool::None;
    int tier = 0;
    float speed = 1;
};

ToolInfo toolOf(std::string_view name) {
    using baritone::Tool;
    ToolInfo t;
    if (name.ends_with("_pickaxe")) t.tool = Tool::Pickaxe;
    else if (name.ends_with("_axe")) t.tool = Tool::Axe;
    else if (name.ends_with("_shovel")) t.tool = Tool::Shovel;
    else if (name.ends_with("_hoe")) t.tool = Tool::Hoe;
    else if (name.ends_with("_sword")) t.tool = Tool::Sword;
    else if (name == "minecraft:shears") {
        t.tool = Tool::Shears;
        t.speed = 1.5f;
        return t;
    } else return t;
    struct Tier {
        std::string_view prefix;
        int tier;
        float speed;
    };
    static constexpr Tier tiers[] = {{"minecraft:wooden_", 1, 2}, {"minecraft:stone_", 2, 4},
                                     {"minecraft:iron_", 3, 6},   {"minecraft:golden_", 1, 12},
                                     {"minecraft:diamond_", 4, 8}, {"minecraft:netherite_", 5, 9},
                                     {"minecraft:copper_", 2, 5}};
    for (const Tier& tier : tiers) {
        if (name.starts_with(tier.prefix)) {
            t.tier = tier.tier;
            t.speed = t.tool == Tool::Sword ? 1.5f : tier.speed;
        }
    }
    return t;
}

}  // namespace

Vec3d GamePlayerContext::position() const {
    return toVec(player_->feet());
}

Vec3d GamePlayerContext::eyePosition() const {
    return toVec(player_->stateVector()->pos);  // the state vector of players is at eye height
}

Vec3d GamePlayerContext::velocity() const {
    return toVec(player_->stateVector()->velocity);
}

baritone::Rotation GamePlayerContext::rotation() const {
    const sdk::Vec2& r = player_->rotation()->rotation;
    return {r.y, r.x};
}

bool GamePlayerContext::onGround() const {
    // A straight edge or a thin post can support the player between the box corners.
    if (velocity().y > 0.01) return false;
    auto snapshot = WorldTracker::get().snapshot();
    if (!snapshot) return false;
    baritone::BlockStateInterface bsi(snapshot);
    const sdk::AABB& box = player_->aabbShape()->box;
    double feetY = box.min.y;
    int by = static_cast<int>(std::floor(feetY - 0.01));
    constexpr double edge = 0.001;
    for (int bx = static_cast<int>(std::floor(box.min.x + edge)); bx <= std::floor(box.max.x - edge); ++bx) {
        for (int bz = static_cast<int>(std::floor(box.min.z + edge)); bz <= std::floor(box.max.z - edge); ++bz) {
            for (int y : {by, by - 1}) {  // fences are 1.5 high
                const baritone::BlockProps& p = bsi.props(bx, y, bz);
                if (!p.collides) continue;
                const double top = y + (p.topSlab ? 1.0 : static_cast<double>(p.height));
                if (std::fabs(feetY - top) >= 0.02) continue;
                const double hx = p.supportHalfX(), hz = p.supportHalfZ();
                if (box.max.x > bx + 0.5 - hx + edge && box.min.x < bx + 0.5 + hx - edge &&
                    box.max.z > bz + 0.5 - hz + edge && box.min.z < bz + 0.5 + hz - edge) return true;
            }
        }
    }
    return false;
}

bool GamePlayerContext::isSneaking() const {
    auto* input = player_->moveInput();
    return input && input->sneaking;
}

bool GamePlayerContext::isInWater() const {
    auto snapshot = WorldTracker::get().snapshot();
    if (!snapshot) return false;
    baritone::BlockStateInterface bsi(snapshot);
    Vec3d p = position();
    return bsi.props(static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.y)), static_cast<int>(std::floor(p.z)))
               .fluid == baritone::Fluid::Water;
}

double GamePlayerContext::blockReachDistance() const {
    return baritone::Settings::get().blockReachDistance;
}

int GamePlayerContext::selectedSlot() const {
    return player_->supplies()->selectedSlot();
}

void GamePlayerContext::selectSlot(int slot) {
    if (slot < 0 || slot > 8) return;
    int& selected = player_->supplies()->selectedSlot();
    if (selected == slot) return;
    // LocalPlayer's tick notices the change and sends the MobEquipmentPacket itself.
    if (breaking_) stopBreaking();
    selected = slot;
    slotChangedAt_ = tick_;
}

namespace {
baritone::HotbarStack describe(const sdk::ItemStack* stack, bool transferDetails = false);
}

baritone::HotbarStack GamePlayerContext::hotbar(int slot) const {
    if (!player_ || slot<0 || slot>=36) return {};
    auto* inv = player_->supplies()->inventory();
    if (!inv) return {};
    return describe(inv->getItem(slot));
}

baritone::HotbarStack GamePlayerContext::offhand() const {
    if (!player_) return {};
    auto* hand = player_->handContainer();
    return hand ? describe(hand->getItem(1)) : baritone::HotbarStack{};
}

baritone::HotbarStack GamePlayerContext::armor(int slot) const {
    if (!player_ || slot < 0 || slot > 3) return {};
    auto* armor = player_->armorContainer();
    return armor ? describe(armor->getItem(slot)) : baritone::HotbarStack{};
}

std::optional<baritone::PortableShulker> GamePlayerContext::portableShulker(int slot) const {
    if (!player_ || slot < 0 || slot >= 36) return std::nullopt;
    auto* inventory = player_->supplies()->inventory();
    const auto* stack = inventory ? inventory->getItem(slot) : nullptr;
    if (!mem::isReadable(stack, offsets::ItemStack_size) || stack->count() != 1 || !stack->block() ||
        !mem::isReadable(stack->item(), offsets::Item_namespacedId + sizeof(sdk::HashedString))) return std::nullopt;
    const std::string_view item = stack->item()->name();
    if (item.size() > 128 || !mem::isReadable(item.data(), item.size())) return std::nullopt;
    if (item != "minecraft:shulker_box" && !item.ends_with("_shulker_box")) return std::nullopt;
    if (!mem::isReadable(stack->block(), offsets::Block_serializationId + sizeof(sdk::nbt::CompoundTag))) return std::nullopt;
    const auto name = stack->block()->serializationId().boundedString("name", 128);
    if (!name || (!name->ends_with("_shulker_box") && *name != "minecraft:shulker_box")) return std::nullopt;
    baritone::PortableShulker result{std::string(*name), {}};
    const auto* data = stack->itemData();
    if (!data) return result;
    if (!mem::isReadable(data, sizeof(*data)) || data->tags.size() > 2) return std::nullopt;
    for (const auto& [key, value] : data->tags)
        if (key != "Items" && key != "BlockEntityTag") return std::nullopt;
    if (data->get("BlockEntityTag")) {
        if (data->get("Items")) return std::nullopt;
        data = data->compound("BlockEntityTag");
        if (!data || data->tags.size() > 1 || (!data->tags.empty() && !data->get("Items"))) return std::nullopt;
    }
    const auto entries = data->compounds("Items", 27);
    if (!entries) return std::nullopt;
    for (const auto* entry : *entries) {
        if (entry->tags.size() > 7) return std::nullopt;
        const auto itemName = entry->boundedString("Name", 128);
        const auto count = entry->integer("Count"), index = entry->integer("Slot");
        if (!itemName || itemName->size() > 128 || !itemName->starts_with("minecraft:") ||
            itemName->ends_with("shulker_box") || !count || *count < 1 || *count > 64 ||
            !index || *index < 0 || *index >= 27 || (entry->get("Damage") && entry->integer("Damage") != 0)) return std::nullopt;
        for (const auto& [key, value] : entry->tags) {
            if (key == "Name" || key == "Count" || key == "Damage" || key == "Slot" || key == "WasPickedUp") continue;
            if (key == "Block" && value.type() == sdk::nbt::TagType::Compound) {
                const auto* block = entry->compound("Block");
                const auto* states = block->compound("states");
                if (states && states->tags.empty() && block->tags.size() <= 3 && block->boundedString("name", 128) == itemName) continue;
            }
            return std::nullopt;
        }
        if (!result.items.emplace(static_cast<int>(*index), baritone::ShulkerItem{std::string(*itemName), static_cast<int>(*count)}).second)
            return std::nullopt;
    }
    return result;
}

namespace {
baritone::HotbarStack describe(const sdk::ItemStack* stack, bool transferDetails) {
    baritone::HotbarStack out;
    if (!stack || stack->empty()) return out;
    out.name = stack->item()->name();
    out.count = stack->count();
    if (out.name == "minecraft:potion" || out.name == "minecraft:splash_potion" || out.name == "minecraft:lingering_potion")
        out.potionData = stack->potionData();
    if (transferDetails) {
        out.maxStackSize = stack->maxStackSize();
        out.stackKey = stack->plainStackKey();
    }
    out.isBlock = stack->block() != nullptr;
    ToolInfo t = toolOf(out.name);
    out.tool = t.tool;
    out.toolTier = t.tier;
    out.toolSpeed = t.speed;
    if (out.tool != baritone::Tool::None || stack->maxDamage() > 0) {
        out.maxDamage = stack->maxDamage();
        out.damage = out.maxDamage > 0 ? stack->damage() : 0;
        out.enchantments = stack->enchants();
        std::ranges::sort(out.enchantments);
        out.customName = stack->customName();
        for (auto [id, lvl] : out.enchantments) {
            if (id == 15) out.efficiency = lvl;  // Bedrock enchantment ids
            if (id == 16) out.silkTouch = lvl > 0;
            if (id == 25) out.frostWalker = lvl;
            if (id == 7) out.depthStrider = lvl;
            if (id == 26) out.mending = lvl > 0;
        }
    }
    return out;
}
}  // namespace

bool GamePlayerContext::isGliding() const {
    // FallFlyTicksComponent: ticks spent gliding, present only while gliding
    if (!player_) return false;
    auto* ticks = static_cast<const int32_t*>(player_->entityContext().raw(componentHash("FallFlyTicksComponent")));
    // the component can stay a moment after touching the ground: on the ground is never gliding
    return ticks && *ticks > 0 && !onGround();
}

bool GamePlayerContext::isFlying() const {
    return player_ && player_->isFlying();
}

namespace {
// Bedrock effect ids by name.
constexpr std::pair<std::string_view, uint32_t> effectIds[] = {
    {"speed", 1}, {"slowness", 2}, {"haste", 3}, {"mining_fatigue", 4}, {"strength", 5},
    {"jump_boost", 8}, {"nausea", 9}, {"resistance", 11}, {"fire_resistance", 12},
    {"water_breathing", 13}, {"invisibility", 14}, {"blindness", 15}, {"night_vision", 16},
    {"hunger", 17}, {"weakness", 18}, {"poison", 19}, {"wither", 20}, {"fatal_poison", 25},
    {"levitation", 24}, {"conduit_power", 26}, {"slow_falling", 27},
};
}  // namespace

int GamePlayerContext::effectAmplifier(std::string_view effect) const {
    if (!player_) return -1;
    for (auto [name, id] : effectIds)
        if (name == effect) return player_->effectAmplifier(id);
    return -1;
}

int GamePlayerContext::effectDuration(std::string_view effect) const {
    if (!player_) return -1;
    for (auto [name, id] : effectIds)
        if (name == effect) return player_->effectDurationTicks(id);
    return -1;
}

int GamePlayerContext::foodLevel() const {
    if (!player_) return 20;
    auto hunger = player_->attribute("minecraft:player.hunger");
    return hunger ? static_cast<int>(hunger->value) : 20;
}

static int playerGameType(sdk::LocalPlayer* player) {
    // ActorGameTypeComponent starts with the GameType: 0 survival, 1 creative, 2 adventure, 6 spectator
    if (!player) return -1;
    auto* type = static_cast<const int32_t*>(player->entityContext().raw(componentHash("ActorGameTypeComponent")));
    return type ? *type : -1;
}

bool GamePlayerContext::isCreative() const { return playerGameType(player_) == 1; }
bool GamePlayerContext::isAdventure() const { return playerGameType(player_) == 2; }

bool GamePlayerContext::useHeldItem() {
    // a right click through the game's mouse queue: the game itself uses the item and tells the server
    if (!player_) return false;
    gamehooks::requestClick(2);
    return true;
}
float GamePlayerContext::health() const {
    if (!player_) return 0;
    auto value = player_->attribute("minecraft:health"); return value ? value->value : 20;
}
bool GamePlayerContext::holdUseItem(bool held) {
    gamehooks::holdUseItem(held ? 150 : 0); return valid();
}
std::optional<bool> GamePlayerContext::ridingState() const { return player_ ? player_->dataFlag(2) : std::nullopt; }
std::optional<baritone::Vec3d> GamePlayerContext::entityPosition(uint64_t id) const {
    if (!level_) return std::nullopt;
    for (auto* actor : level_->actors()) {
        if (actor && actor != player_ && actor->runtimeId() == id && actor->stateVector() && actor->aabbShape() && !actor->isDead())
            return toVec(actor->feet());
    }
    return std::nullopt;
}
bool GamePlayerContext::interactEntity(uint64_t id) { return actOnEntity(id, false); }
bool GamePlayerContext::attackEntity(uint64_t id) { return actOnEntity(id, true); }
bool GamePlayerContext::actOnEntity(uint64_t id, bool attack) {
    if (!player_ || !level_ || inventoryMovePending() || slotChangePending()) return false;
    auto world = WorldTracker::get().snapshot(); if (!world) return false;
    for (auto* actor : level_->actors()) {
        if (!actor || actor == player_ || actor->runtimeId() != id || actor->isPlayer() || !actor->aabbShape() || actor->isDead()) continue;
        const auto& box = actor->aabbShape()->box;
        sdk::Vec3 hit{(box.min.x + box.max.x) * .5f, (box.min.y + box.max.y) * .5f, (box.min.z + box.max.z) * .5f};
        const auto target = toVec(hit), eye = eyePosition();
        if (!std::isfinite(target.x) || !std::isfinite(target.y) || !std::isfinite(target.z) ||
            std::abs(target.x)>30000000 || std::abs(target.z)>30000000 || std::abs(target.y)>1000000) return false;
        if ((target - eye).lengthSq() > blockReachDistance() * blockReachDistance()) return false;
        const BlockPos pos{int(std::floor(target.x)), int(std::floor(box.min.y)), int(std::floor(target.z))};
        if (auto policy = world->protection(); policy && !policy->permitsModify(pos)) return false;
        baritone::BlockStateInterface blocks(world);
        auto aim = baritone::rotation_utils::calcRotationFromVec3d(eye, target, rotation());
        auto block = baritone::rayTrace(blocks, eye, aim, blockReachDistance());
        if (block && (block->hit - eye).lengthSq() + .01 < (target - eye).lengthSq()) return false;
        // This API reports dispatch. The native return value does not confirm
        // the server's outcome (feeding can succeed while it is false); processes
        // confirm breeding/death/riding state separately from live metadata.
        if (attack) player_->gameMode()->attack(*actor, hit);
        else player_->gameMode()->interact(*actor, hit);
        return true;
    }
    return false;
}

void GamePlayerContext::useHeldItemWhenTargeting() {
    if (player_) gamehooks::autoUseWhileTargeting(80);
}

bool GamePlayerContext::swapSlots(int slotA, int slotB) {
    return inventoryMove(slotA,slotB,0);
}
bool GamePlayerContext::mergeInventorySlots(int slotA, int slotB, int count) {
    return count >= 1 && count <= 64 && inventoryMove(slotA,slotB,count);
}
bool GamePlayerContext::inventoryMove(int slotA, int slotB, int count) {
    if (!player_ || inventoryMovePending() || slotA < 0 || slotA >= 36 || slotB < 0 || slotB >= 36 || slotA == slotB)
        return false;
    if (hotbar(slotA).empty()) return false;
    const auto a = sdk::inventorySlotRef(slotA), b = sdk::inventorySlotRef(slotB);
    const auto* from = sdk::containerItem(*player_,a); const auto* to = sdk::containerItem(*player_,b);
    if (count && (!from || !to || from->count() < count || (!to->empty() && !from->mergeCompatible(*to)) || (to->empty() ? 0 : to->count()) + count > from->maxStackSize())) return false;
    if ((slotA >= 9 || slotB >= 9) && !player_->containerManager()) {
        // 26.60: the server only exposes InventoryContainer while its screen is open.
        // Use the normal open/close flow; never pretend a refused move succeeded locally.
        openingMove_ = OpeningMove{slotA, slotB, tick_, count};
        // isCreative() misses GameType::Default (5): in a creative-default
        // world the survival open below never produces a container manager.
        // advanceInventoryOpen retries with the other path on timeout.
        if (isCreative()) {
            openingMove_->triedCreative = true;
            creativeInventoryPending_ = true;
        } else {
            openingMove_->triedSurvival = true;
            player_->openInventory();
        }
        return true;
    }
    auto snapshot=sdk::snapshotContainerTransfer(*player_,sdk::inventorySlotRef(slotA),sdk::inventorySlotRef(slotB));
    const int fromCount=from ? from->count() : 0, toCount=to && !to->empty() ? to->count() : 0;
    int id = count ? sdk::sendContainerTransfer(*player_,a,b,count) : sdk::sendInventoryMove(*player_, slotA, slotB);
    logger::debug("Inventory move {} -> {}: {}", slotA, slotB, id ? std::format("request {}", id) : "not sent");
    if (!id) return false;
    Move move{id,slotA,slotB,tick_}; move.snapshot=std::move(snapshot); move.count=count;
    if (count) { move.fromCount=fromCount; move.toCount=toCount; }
    moves_.push_back(std::move(move));
    return true;
}

void GamePlayerContext::advanceInventoryOpen() {
    const auto move = *openingMove_;
    if (void* manager = player_->containerManager(); manager && tick_ - move.started >= 3) {
        ownedInventory_ = manager;
        openingMove_.reset();
        auto snapshot=sdk::snapshotContainerTransfer(*player_,sdk::inventorySlotRef(move.slotA),sdk::inventorySlotRef(move.slotB));
        const auto a=sdk::inventorySlotRef(move.slotA),b=sdk::inventorySlotRef(move.slotB);
        const auto* from=sdk::containerItem(*player_,a); const auto* to=sdk::containerItem(*player_,b);
        const int fromCount=from ? from->count() : 0, toCount=to && !to->empty() ? to->count() : 0;
        int id = move.count ? sdk::sendContainerTransfer(*player_,a,b,move.count) : sdk::sendInventoryMove(*player_, move.slotA, move.slotB);
        logger::debug("Inventory move {} -> {} after opening inventory: request {}", move.slotA, move.slotB, id);
        if (id) { Move pending{id,move.slotA,move.slotB,tick_}; pending.snapshot=std::move(snapshot); pending.count=move.count; pending.fromCount=fromCount; pending.toCount=toCount; moves_.push_back(std::move(pending)); }
        else closeOwnedInventory();
    } else if (tick_ - move.started > 100) {
        // The chosen open path produced no container manager (e.g.
        // GameType::Default players routed down the wrong branch): retry
        // once with the other path before cancelling the move.
        if (!openingMove_->triedCreative) {
            openingMove_->triedCreative = true;
            openingMove_->started = tick_;
            creativeInventoryPending_ = true;
            logger::debug("Inventory screen did not open via survival path; retrying via creative path");
            return;
        }
        if (!openingMove_->triedSurvival) {
            openingMove_->triedSurvival = true;
            openingMove_->started = tick_;
            player_->openInventory();
            logger::debug("Inventory screen did not open via creative path; retrying via survival path");
            return;
        }
        openingMove_.reset();
        logger::warn("Inventory screen did not open; move cancelled");
    }
}

void GamePlayerContext::pumpInventoryUi() {
    if (!creativeInventoryPending_) return;
    creativeInventoryPending_ = false;
    const auto* client=sdk::ClientInstance::get();
    if (!openingMove_ || !player_ || !client || client->localPlayer()!=player_ || containerOpen()) return;
    if (!player_->openCreativeInventoryScreen()) logger::warn("Creative inventory scene profile mismatch; no UI call was made");
}

void GamePlayerContext::closeOwnedInventory() {
    if (!ownedInventory_) return;
    if (player_->containerManager() == ownedInventory_) {
        player_->closeInventory();
        inventoryClosedAt_ = tick_;
    }
    ownedInventory_ = nullptr;
}

void GamePlayerContext::onItemStackResponse(int requestId, int result, const void* response) {
    if (craft_ && craft_->responses.contains(requestId)) craft_->responses[requestId]=result;
    if (repair_ && repair_->responses.contains(requestId)) repair_->responses[requestId]=result;
    if (enchant_ && enchant_->responses.contains(requestId)) enchant_->responses[requestId]=result;
    if (trade_ && trade_->responses.contains(requestId)) trade_->responses[requestId]=result;
    if (transfer_ && transfer_->id == requestId) {
        transfer_->result = result;
        if (result == 0) transfer_->receipt = sdk::containerTransferReceipt(response, transfer_->source, transfer_->target);
    }
    for (Move& m : moves_)
        if (m.requestId == requestId) {
            m.result = result;
            if (result==0) m.receipt=sdk::containerTransferReceipt(response,sdk::inventorySlotRef(m.slotA),sdk::inventorySlotRef(m.slotB));
        }
}

// The server answered: apply accepted moves to the client's slots (tick context).
void GamePlayerContext::applyAnsweredMoves() {
    std::erase_if(moves_, [&](const Move& m) {
        if (m.result == 0) {
            const bool applied = m.count ? sdk::applyContainerTransfer(*player_,sdk::inventorySlotRef(m.slotA),sdk::inventorySlotRef(m.slotB),m.count,m.fromCount,m.toCount,m.receipt,m.snapshot) : sdk::applyInventorySwap(*player_,m.slotA,m.slotB,m.receipt,m.snapshot);
            if (!applied) logger::warn("Inventory move receipt could not be reconciled; close and reopen the inventory before retrying");
            slotChangedAt_ = tick_;  // like a slot change: let the server settle before clicking
            return true;
        }
        if (m.result > 0) {
            logger::warn("Inventory move {} -> {} refused by the server (result {})", m.slotA, m.slotB, m.result);
            return true;
        }
        if (tick_ - m.sentAt > 100) {
            logger::warn("Inventory move {} -> {}: no answer from the server", m.slotA, m.slotB);
            return true;
        }
        return false;
    });
    if (moves_.empty()) closeOwnedInventory();
}

int GamePlayerContext::countItem(std::string_view name) const {
    auto* inv = player_->supplies()->inventory();
    if (!inv) return 0;
    int total = 0;
    for (int i = 0; i < 36; ++i) {
        const sdk::ItemStack* stack = inv->getItem(i);
        if (stack && !stack->empty() && stack->item()->name() == name) total += stack->count();
    }
    return total;
}

bool GamePlayerContext::containerOpen() const { return player_ && player_->containerManager(); }
bool GamePlayerContext::ownedContainerReady() const { return ownedContainer_ && player_ && player_->containerManager() == ownedContainer_; }
bool GamePlayerContext::adoptOpenContainer() {
    if (!player_ || !player_->containerManager() || ownedContainerReady()) return ownedContainerReady();
    ownedContainer_ = player_->containerManager();
    ownedContainerPos_.reset();
    containerClosing_ = false;
    return true;
}
bool GamePlayerContext::openContainerAt(BlockPos pos) {
    if (!player_ || !region_) { transferError_ = "No player or world region"; return false; }
    if (isSneaking()) { transferError_ = "Sneaking prevents opening containers; release sneak"; return false; }
    if (inventoryMovePending()) { transferError_ = "An inventory action is still pending"; return false; }
    if (containerClosing_) { transferError_ = "A container is still closing"; return false; }
    if (ownedContainerReady()) return ownedContainerPos_ == pos;
    if (containerOpening_) return containerOpening_->first == pos;
    if (containerOpen()) { transferError_ = "Close the current container before starting automatic storage"; return false; }
    auto world = WorldTracker::get().snapshot(); if (!world) return false;
    if (auto policy = world->protection(); policy && !policy->permitsModify(pos)) { transferError_ = "Container is in a protected area"; return false; }
    const auto target = baritone::Vec3d::center(pos);
    if ((target - eyePosition()).lengthSq() > blockReachDistance() * blockReachDistance()) {
        transferError_ = "Container out of reach";
        return false;
    }
    const auto* block = region_->getBlock(toSdk(pos));
    if (!block) return false;
    const auto name = block->serializationId().string("name").value_or("");
    if (name != "minecraft:chest" && name != "minecraft:trapped_chest" && name != "minecraft:barrel" && name.find("shulker_box") == std::string::npos &&
        name != "minecraft:furnace" && name != "minecraft:lit_furnace" && name != "minecraft:crafting_table" &&
        name != "minecraft:blast_furnace" && name != "minecraft:lit_blast_furnace" && name != "minecraft:smoker" && name != "minecraft:lit_smoker" &&
        name != "minecraft:anvil" && name != "minecraft:chipped_anvil" && name != "minecraft:damaged_anvil" && name != "minecraft:grindstone" &&
        name != "minecraft:smithing_table" && name != "minecraft:stonecutter" && name != "minecraft:stonecutter_block" &&
        name != "minecraft:loom" && name != "minecraft:cartography_table" && name != "minecraft:brewing_stand" &&
        name != "minecraft:enchanting_table") {
        transferError_ = "The registered block is not a supported container or workstation"; return false;
    }
    baritone::BlockStateInterface blocks(world);
    auto aim = baritone::rotation_utils::calcRotationFromVec3d(eyePosition(), target, rotation());
    auto hit = baritone::rayTrace(blocks, eyePosition(), aim, blockReachDistance());
    if (!hit || hit->pos != pos) {
        // Low workstations (enchanting table, anvil...) are missed when aiming
        // at the block center from above: retry at lower and side aim points.
        const baritone::Vec3d aimPoints[] = {
            {target.x, pos.y + 0.25, target.z},
            {target.x, pos.y + 0.75, target.z},
            {pos.x + 0.02, pos.y + 0.5, target.z},
            {pos.x + 0.98, pos.y + 0.5, target.z},
            {target.x, pos.y + 0.5, pos.z + 0.02},
            {target.x, pos.y + 0.5, pos.z + 0.98},
        };
        for (const auto& point : aimPoints) {
            aim = baritone::rotation_utils::calcRotationFromVec3d(eyePosition(), point, rotation());
            hit = baritone::rayTrace(blocks, eyePosition(), aim, blockReachDistance());
            if (hit && hit->pos == pos) break;
        }
    }
    if (!hit || hit->pos != pos) {
        // Anvil shapes are non-colliding for the classifier, so rays pass
        // through them to the block underneath: a hit in the anvil column
        // (the anvil itself or the block below) still identifies it — open
        // it directly on its top face. Low workstations (smithing table) have
        // the same thin-collision miss, so they share the fallback.
        const bool anvilLike = name.find("anvil") != std::string::npos || name == "minecraft:smithing_table";
        bool throughAnvil = false;
        if (anvilLike) {
            aim = baritone::rotation_utils::calcRotationFromVec3d(eyePosition(), {target.x, pos.y + 1.0, target.z}, rotation());
            hit = baritone::rayTrace(blocks, eyePosition(), aim, blockReachDistance());
            throughAnvil = hit && hit->pos.x == pos.x && hit->pos.z == pos.z && (hit->pos.y == pos.y || hit->pos.y == pos.y - 1);
        }
        if (!throughAnvil) { transferError_ = "No line of sight to the container"; return false; }
        player_->gameMode()->buildBlock(toSdk(pos), sdk::Face::Up);
        containerOpening_ = std::pair{pos, tick_}; containerClosing_ = false; transferError_.clear();
        return true;
    }
    player_->gameMode()->buildBlock(toSdk(pos), static_cast<sdk::Face>(hit->face));
    containerOpening_ = std::pair{pos, tick_}; containerClosing_ = false; transferError_.clear();
    return true;
}
void GamePlayerContext::closeOwnedContainer() {
    if (containerOpening_ || ownedContainerReady()) containerClosing_ = true;
}
void GamePlayerContext::closeOpenContainer() {
    void* manager = player_ ? player_->containerManager() : nullptr;
    if (!manager) {
        containerCloseRequested_ = false;
        return;
    }
    // Never interrupt a bot-managed transfer/craft/repair or a screen that is
    // still opening/closing; the normal owned-container flow handles those.
    if (inventoryMovePending()) return;
    if (containerCloseRequested_ && tick_ - containerCloseRequestedAt_ < 60) return;
    player_->closeInventory();
    inventoryClosedAt_ = tick_;
    containerCloseRequested_ = true;
    containerCloseRequestedAt_ = tick_;
    // This generic close supersedes any pending owned-container close for the
    // same screen, so advanceContainer() does not queue a second scene pop.
    if (ownedContainer_ == manager) { ownedContainer_ = nullptr; ownedContainerPos_.reset(); }
    containerOpening_.reset();
    containerClosing_ = false;
    logger::info("Closed the open inventory/container so Baritone can continue");
}
std::vector<baritone::ContainerSlot> GamePlayerContext::containerSlots() const {
    std::vector<baritone::ContainerSlot> result;
    if (!player_ || !containerOpen()) return result;
    auto* inventory = player_->supplies()->inventory();
    if (!inventory) return result;
    for (int i = 0; i < 36; ++i) result.push_back({"player", i, true, describe(inventory->getItem(i), true)});
    std::set<std::tuple<uint8_t, int, bool, uint32_t>> seen;
    for (const auto& view : sdk::openContainerViews(*player_)) {
        static std::set<std::string> loggedViews;
        if (loggedViews.insert(view.name + "#" + std::to_string(view.networkName)).second)
            logger::debug("Container view: {} network {} slots {}", view.name, view.networkName, view.size);
        // Distinct smithing/loom collections share network ids with other
        // screens' views: admit them by name even when another screen's view
        // with the same network id was processed first (dedup is per slot ref).
        const bool isSmithingView = view.name.starts_with("smithing_table_") || view.name.starts_with("loom_") ||
                                    view.name.starts_with("brewing_") || view.name.starts_with("cartography_");
        if (!isSmithingView &&
            view.networkName != 7 && view.networkName != 30 && view.networkName != 58 &&
            view.networkName != 24 && view.networkName != 25 && view.networkName != 26 && view.networkName != 45 && view.networkName != 46 &&
            view.networkName != 22 && view.networkName != 23 && view.networkName != 31 && view.networkName != 32 && view.networkName != 33 &&
            view.networkName != 47 && view.networkName != 48 && view.networkName != 49 &&
            view.networkName != 0 && view.networkName != 1 && view.networkName != 2 && view.networkName != 50 && view.networkName != 51 && view.networkName != 52 &&
            view.networkName != 3 && view.networkName != 4 && view.networkName != 5 && view.networkName != 61 &&
            view.networkName != 53 && view.networkName != 54) continue;  // stonecutter input(53)/result(54)
        for (int i = 0; i < view.size; ++i) {
            auto ref = sdk::containerSlotRef(*player_, view.name, i);
            uint32_t dynamic = 0; std::memcpy(&dynamic, ref.name.data() + 4, sizeof(dynamic));
            if (!seen.emplace(ref.name[0], ref.slot, bool(ref.name[8]), ref.name[8] ? dynamic : 0).second) continue;
            result.push_back({view.name, i, false, describe(sdk::containerItem(*player_, ref), true), view.networkName});
        }
    }
    return result;
}
bool GamePlayerContext::transferContainerItem(const baritone::ContainerSlot& source, const baritone::ContainerSlot& target, int count) {
    if (!ownedContainerReady() || inventoryMovePending()) return false;
    auto a = source.playerInventory ? sdk::inventorySlotRef(source.slot) : sdk::containerSlotRef(*player_, source.collection, source.slot);
    auto b = target.playerInventory ? sdk::inventorySlotRef(target.slot) : sdk::containerSlotRef(*player_, target.collection, target.slot);
    auto* from = sdk::containerItem(*player_, a); auto* to = sdk::containerItem(*player_, b);
    if (!from || !to || from->empty() || (!to->empty() && !from->mergeCompatible(*to))) return false;
    int before = from->count(), after = to->count();
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    int id = sdk::sendContainerTransfer(*player_, a, b, count); if (!id) return false;
    Transfer transfer; transfer.id = id; transfer.count = count; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear(); return true;
}
std::vector<baritone::RecipeOption> GamePlayerContext::recipes(std::string_view item) const {
    std::vector<baritone::RecipeOption> result;
    if (player_) for (auto& r:sdk::visibleRecipes(*player_,item)) result.push_back({std::move(r.collection),std::move(r.item),r.slot,r.count});
    return result;
}
bool GamePlayerContext::selectRecipeTab(int tab) { return player_ && sdk::selectRecipeTab(*player_, tab); }
bool GamePlayerContext::craftRecipe(const baritone::RecipeOption& recipe) {
    if (!containerOpen() || inventoryMovePending()) return false;
    Craft pending;
    pending.item = recipe.item;
    pending.before = countItem(recipe.item);
    pending.container = player_->containerManager();
    pending.sent = tick_;
    const auto step = sdk::prepareCraftRecipe(*player_, {recipe.collection, recipe.item, recipe.slot, recipe.count});
    if (!step.error.empty()) {
        craftState_ = baritone::TransferState::Rejected;
        craftError_ = step.error;
        return false;
    }
    for (int id : step.requests) pending.responses.emplace(id, -1);
    craft_ = std::move(pending);
    craftState_ = baritone::TransferState::Pending;
    craftError_.clear();
    return true;
}
int GamePlayerContext::matchingRepairOutputs(const baritone::HotbarStack& expected) const {
    int count = 0;
    for (int i = 0; i < 36; ++i) {
        const auto stack = hotbar(i);
        if (stack.name == expected.name && stack.damage == expected.damage && stack.maxDamage == expected.maxDamage &&
            stack.enchantments == expected.enchantments && stack.customName == expected.customName) count += stack.count;
    }
    return count;
}
baritone::RepairPreview GamePlayerContext::repairPreview() const {
    if (!player_ || !containerOpen()) return {};
    const auto native = sdk::workstationPreview(*player_);
    if (native.method.empty()) return {};
    return {native.method, describe(native.output, false), native.levels, native.materialCost, true};
}
bool GamePlayerContext::takeRepairOutput(const baritone::RepairPreview& expected) {
    if (!ownedContainerReady() || inventoryMovePending() || !expected.supported || expected.output.empty()) return false;
    const auto current = repairPreview();
    if (!current.supported || current.method != expected.method || current.levels != expected.levels || current.materialCost != expected.materialCost ||
        current.output.name != expected.output.name || current.output.count != 1 || current.output.damage != expected.output.damage ||
        current.output.maxDamage != expected.output.maxDamage || current.output.enchantments != expected.output.enchantments ||
        current.output.customName != expected.output.customName) return false;
    Repair pending; pending.output = expected.output; pending.before = matchingRepairOutputs(expected.output); pending.sent = tick_;
    const auto ids = sdk::takeWorkstationOutput(*player_, sdk::workstationPreview(*player_));
    if (ids.empty()) { repairError_ = "The workstation produced no normal repair request; inspect its inputs and XP cost"; return false; }
    for (int id : ids) pending.responses.emplace(id, -1);
    repair_ = std::move(pending); repairState_ = baritone::TransferState::Pending; repairError_.clear(); return true;
}
int GamePlayerContext::enchantOptionCount() { return player_ ? sdk::enchantOptionCount(*player_) : -1; }
bool GamePlayerContext::setEnchantOptionHold(bool hold) { return player_ && sdk::setEnchantOptionsHold(*player_, hold); }
bool GamePlayerContext::tapEnchantDeposit(int inventorySlot, const std::string& dstCollection, int count) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36 || count < 1)
        return false;
    auto a = sdk::inventorySlotRef(inventorySlot);
    auto b = sdk::containerSlotRef(*player_, dstCollection, 0);
    auto* from = sdk::containerItem(*player_, a); auto* to = sdk::containerItem(*player_, b);
    if (!from || !to || from->empty() || (!to->empty() && !from->mergeCompatible(*to)) || count > from->count()) return false;
    int before = from->count(), after = to->count();
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    const auto ids = sdk::enchantTapDeposit(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                            inventorySlot < 9 ? inventorySlot : inventorySlot - 9,
                                            dstCollection, 0, count);
    if (ids.empty()) return false;
    Transfer transfer; transfer.id = ids.front(); transfer.count = count; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear(); return true;
}
bool GamePlayerContext::tapSmithDeposit(int inventorySlot, const std::string& dstCollection, int count, int dstIndex) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36 || count < 1)
        return false;
    auto a = sdk::inventorySlotRef(inventorySlot);
    auto b = sdk::containerSlotRef(*player_, dstCollection, dstIndex);
    auto* from = sdk::containerItem(*player_, a); auto* to = sdk::containerItem(*player_, b);
    if (!from || !to || from->empty() || (!to->empty() && !from->mergeCompatible(*to)) || count > from->count()) return false;
    int before = from->count(), after = to->count();
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    const auto ids = sdk::smithingTapDeposit(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                            inventorySlot < 9 ? inventorySlot : inventorySlot - 9,
                                            dstCollection, dstIndex, count);
    if (ids.empty()) return false;
    Transfer transfer; transfer.id = ids.front(); transfer.count = count; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear(); return true;
}
bool GamePlayerContext::tapStonecutterDeposit(int inventorySlot, const std::string& dstCollection) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36)
        return false;
    auto a = sdk::inventorySlotRef(inventorySlot);
    auto b = sdk::containerSlotRef(*player_, dstCollection, 0);
    auto* from = sdk::containerItem(*player_, a); auto* to = sdk::containerItem(*player_, b);
    if (!from || !to || from->empty() || (!to->empty() && !from->mergeCompatible(*to))) return false;
    int before = from->count(), after = to->count();
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    const auto ids = sdk::stonecutterTapDeposit(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                                inventorySlot < 9 ? inventorySlot : inventorySlot - 9,
                                                dstCollection, 0, 1);
    if (ids.empty()) return false;
    Transfer transfer; transfer.id = ids.front(); transfer.count = 1; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear(); return true;
}
bool GamePlayerContext::selectStonecutterRecipe(const std::string& outputItem) {
    return player_ && sdk::selectStonecutterRecipe(*player_, outputItem);
}
baritone::HotbarStack GamePlayerContext::stonecutterPreview() {
    if (!player_ || !ownedContainerReady()) return {};
    return describe(sdk::stonecutterPreviewStack(*player_), true);
}
bool GamePlayerContext::tapCartoDeposit(int inventorySlot, const std::string& dstCollection) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36)
        return false;
    auto a = sdk::inventorySlotRef(inventorySlot);
    auto b = sdk::containerSlotRef(*player_, dstCollection, 0);
    auto* from = sdk::containerItem(*player_, a); auto* to = sdk::containerItem(*player_, b);
    if (!from || !to || from->empty() || (!to->empty() && !from->mergeCompatible(*to))) return false;
    int before = from->count(), after = to->count();
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    const auto ids = sdk::cartoTapDeposit(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                          inventorySlot < 9 ? inventorySlot : inventorySlot - 9,
                                          dstCollection, 0, 1);
    if (ids.empty()) return false;
    Transfer transfer; transfer.id = ids.front(); transfer.count = 1; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear(); return true;
}
baritone::HotbarStack GamePlayerContext::cartographyPreview() {
    if (!player_ || !ownedContainerReady()) return {};
    return describe(sdk::cartographyPreviewStack(*player_), true);
}
bool GamePlayerContext::cartographyTake(int inventorySlot) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36)
        return false;
    if (!hotbar(inventorySlot).empty()) return false;
    const auto ids = sdk::cartographyTake(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                          inventorySlot < 9 ? inventorySlot : inventorySlot - 9);
    return !ids.empty();
}
bool GamePlayerContext::stonecutterTake(int inventorySlot) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36)
        return false;
    if (!hotbar(inventorySlot).empty()) return false;
    const auto ids = sdk::stonecutterTake(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                          inventorySlot < 9 ? inventorySlot : inventorySlot - 9);
    return !ids.empty();
}
bool GamePlayerContext::tapLoomDeposit(int inventorySlot, const std::string& dstCollection) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36)
        return false;
    auto a = sdk::inventorySlotRef(inventorySlot);
    auto b = sdk::containerSlotRef(*player_, dstCollection, 0);
    auto* from = sdk::containerItem(*player_, a); auto* to = sdk::containerItem(*player_, b);
    if (!from || !to || from->empty() || (!to->empty() && !from->mergeCompatible(*to))) return false;
    int before = from->count(), after = to->count();
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    const auto ids = sdk::loomTapDeposit(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                         inventorySlot < 9 ? inventorySlot : inventorySlot - 9,
                                         dstCollection, 0, 1);
    if (ids.empty()) return false;
    Transfer transfer; transfer.id = ids.front(); transfer.count = 1; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear(); return true;
}
bool GamePlayerContext::selectLoomPattern(int patternId) {
    return player_ && sdk::selectLoomPattern(*player_, patternId);
}
baritone::HotbarStack GamePlayerContext::smithPreview() {
    if (!player_ || !ownedContainerReady()) return {};
    return describe(sdk::smithPreviewStack(*player_), true);
}
bool GamePlayerContext::smithTake(int inventorySlot) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36)
        return false;
    if (!hotbar(inventorySlot).empty()) return false;
    const auto ids = sdk::smithTake(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                    inventorySlot < 9 ? inventorySlot : inventorySlot - 9);
    return !ids.empty();
}
baritone::HotbarStack GamePlayerContext::loomPreview() {
    if (!player_ || !ownedContainerReady()) return {};
    return describe(sdk::loomPreviewStack(*player_), true);
}
bool GamePlayerContext::tapBrewDeposit(int inventorySlot, const std::string& dstCollection, int dstIndex) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36 ||
        dstIndex < 0)
        return false;
    auto a = sdk::inventorySlotRef(inventorySlot);
    auto b = sdk::containerSlotRef(*player_, dstCollection, dstIndex);
    auto* from = sdk::containerItem(*player_, a); auto* to = sdk::containerItem(*player_, b);
    if (!from || !to || from->empty() || (!to->empty() && !from->mergeCompatible(*to))) return false;
    int before = from->count(), after = to->count();
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    const auto ids = sdk::brewTapDeposit(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                         inventorySlot < 9 ? inventorySlot : inventorySlot - 9,
                                         dstCollection, dstIndex, 1);
    if (ids.empty()) return false;
    Transfer transfer; transfer.id = ids.front(); transfer.count = 1; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear(); return true;
}
bool GamePlayerContext::loomTake(int inventorySlot) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36)
        return false;
    if (!hotbar(inventorySlot).empty()) return false;
    const auto ids = sdk::loomTake(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                   inventorySlot < 9 ? inventorySlot : inventorySlot - 9);
    return !ids.empty();
}
bool GamePlayerContext::moveToOffhand(int inventorySlot) {
    if (!player_ || inventorySlot < 0 || inventorySlot >= 36) return false;
    if (offhandMove_ == OffhandMove::Sending) {
        if (transferState_ == baritone::TransferState::Accepted) {
            player_->closeInventory();
            offhandMove_ = OffhandMove::Idle;
            return true;
        }
        if (transferState_ == baritone::TransferState::Rejected || tick_ - offhandMoveTick_ > 200) {
            player_->closeInventory();
            offhandMove_ = OffhandMove::Idle;
            return false;
        }
        return true;  // in progress
    }
    if (offhandMove_ == OffhandMove::Opening) {
        if (tick_ - offhandMoveTick_ > 100) {
            offhandMove_ = OffhandMove::Idle;
            return false;
        }
        if (!containerOpen()) return true;
        offhandMove_ = OffhandMove::Idle;  // fall through to the send below
    }
    if (inventoryMovePending() || slotChangePending()) return true;  // busy elsewhere; retry next tick
    if (!containerOpen()) {
        player_->openInventory();
        offhandMove_ = OffhandMove::Opening;
        offhandMoveTick_ = tick_;
        return true;
    }
    auto a = sdk::inventorySlotRef(inventorySlot);
    auto b = sdk::containerSlotRef(*player_, "offhand_items", 0);
    b.slot = 1;  // network slot may differ from the model slot (shared-UI numbering)
    auto* from = sdk::containerItem(*player_, a);
    auto* to = sdk::containerItem(*player_, b);
    if (!from || from->empty() || (to && !to->empty() && !from->mergeCompatible(*to))) return false;
    int before = from->count(), after = to ? to->count() : 0;
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    int id = sdk::sendContainerTransfer(*player_, a, b, 1);
    if (!id) return false;
    Transfer transfer; transfer.id = id; transfer.count = 1; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear();
    offhandMove_ = OffhandMove::Sending;
    offhandMoveTick_ = tick_;
    return true;
}

bool GamePlayerContext::selectTradeOffer(const std::string& item, int& tier, int& index, int& buyCount) {
    tier = index = -1; buyCount = 0;
    if (!player_) return false;
    sdk::TradeOfferInfo offer;
    if (!sdk::findTradeOffer(*player_, item, offer)) return false;
    if (!sdk::selectTradeOffer(*player_, offer.tier, offer.index)) return false;
    tier = offer.tier; index = offer.index; buyCount = offer.buyACount > 0 ? offer.buyACount : 1;
    return true;
}
bool GamePlayerContext::tapTradeDeposit(int inventorySlot, const std::string& dstCollection, int count) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || inventorySlot < 0 || inventorySlot >= 36 || count < 1)
        return false;
    auto a = sdk::inventorySlotRef(inventorySlot);
    auto b = sdk::containerSlotRef(*player_, dstCollection, 0);
    auto* from = sdk::containerItem(*player_, a); auto* to = sdk::containerItem(*player_, b);
    if (!from || !to || from->empty() || (!to->empty() && !from->mergeCompatible(*to)) || count > from->count()) return false;
    int before = from->count(), after = to->count();
    auto snapshot = sdk::snapshotContainerTransfer(*player_, a, b);
    if (!snapshot.source || !snapshot.target) return false;
    const auto ids = sdk::tradeTapDeposit(*player_, inventorySlot < 9 ? "hotbar_items" : "inventory_items",
                                          inventorySlot < 9 ? inventorySlot : inventorySlot - 9,
                                          dstCollection, 0, count);
    if (ids.empty()) return false;
    Transfer transfer; transfer.id = ids.front(); transfer.count = count; transfer.fromCount = before; transfer.toCount = after;
    transfer.sent = tick_; transfer.source = a; transfer.target = b; transfer.snapshot = std::move(snapshot); transfer_ = std::move(transfer);
    transferState_ = baritone::TransferState::Pending; transferError_.clear(); return true;
}
bool GamePlayerContext::tradeCreateResult(const std::string& collection) {
    if (!player_) return false;
    auto ref = sdk::containerSlotRef(*player_, collection, 0);
    const auto* item = sdk::containerItem(*player_, ref);
    return item && !item->empty() && sdk::tradeCreateResult(*player_, *item);
}
bool GamePlayerContext::performTrade(int tier, int index) {
    if (!player_ || !ownedContainerReady() || inventoryMovePending() || tier < 0 || index < 0) return false;
    const auto ids = sdk::performTrade(*player_, tier, index);
    if (ids.empty()) { tradeError_ = "The trade screen produced no trade request (offer unavailable or inputs missing)"; return false; }
    Trade pending; pending.sent = tick_;
    for (int id : ids) pending.responses.emplace(id, -1);
    trade_ = std::move(pending); tradeState_ = baritone::TransferState::Pending; tradeError_.clear(); return true;
}
bool GamePlayerContext::performEnchant(int option) {
    if (!ownedContainerReady() || inventoryMovePending() || option < 1 || option > 3) return false;
    const auto ids = sdk::enchantAtTable(*player_, option - 1);
    if (ids.empty()) { enchantError_ = "The enchanting table produced no enchantment request (option unavailable, or lapis/XP missing)"; return false; }
    Enchant pending; pending.sent = tick_;
    for (int id : ids) pending.responses.emplace(id, -1);
    enchant_ = std::move(pending); enchantState_ = baritone::TransferState::Pending; enchantError_.clear(); return true;
}
void GamePlayerContext::advanceCraft() {
    auto& pending = *craft_;
    const auto reject = [&](std::string_view error) {
        craftError_ = error;
        craftState_ = baritone::TransferState::Rejected;
        craft_.reset();
    };
    const bool refused = std::ranges::any_of(pending.responses, [](const auto& entry) { return entry.second > 0; });
    if (refused) return reject("Crafting request refused by the server");
    const bool answered = std::ranges::all_of(pending.responses, [](const auto& entry) { return entry.second == 0; });
    if (pending.phase == CraftPhase::Store && answered && countItem(pending.item) > pending.before) {
        craftState_ = baritone::TransferState::Accepted;
        craft_.reset();
        slotChangedAt_ = tick_;
        return;
    }
    if (player_->containerManager() != pending.container) return reject("Crafting screen closed before the output was confirmed");
    if (containerClosing_ && pending.phase == CraftPhase::Prepare) return reject("Crafting was cancelled before taking the output");
    if (tick_ - pending.sent > 100) return reject("Crafting output/response timed out; inspect inventory before retrying");
    if (!answered || pending.phase == CraftPhase::Store) return;

    // Wait for the game's inventory prediction to settle before consuming
    // ingredients or moving the result. Each native tap is sent at most once.
    const bool prepared = pending.phase == CraftPhase::Prepare;
    const auto step = prepared ? sdk::takeCraftOutput(*player_, pending.item) : sdk::storeCraftOutput(*player_, pending.item);
    if (!step.error.empty()) return reject(step.error);
    pending.phase = prepared ? CraftPhase::Take : CraftPhase::Store;
    pending.sent = tick_;
    pending.responses.clear();
    for (int id : step.requests) pending.responses.emplace(id, -1);
}
void GamePlayerContext::advanceContainer() {
    if (!player_->containerManager()) containerCloseRequested_ = false;
    if (repair_) {
        const bool rejected = std::ranges::any_of(repair_->responses, [](const auto& r) { return r.second > 0; });
        const bool accepted = std::ranges::all_of(repair_->responses, [](const auto& r) { return r.second == 0; });
        if (rejected || tick_ - repair_->sent > 140) {
            repairState_ = baritone::TransferState::Rejected;
            repairError_ = rejected ? "Repair refused by the server; inspect XP, inputs and inventory before retrying" : "Repair output/response timed out; no automatic retry was sent";
            repair_.reset();
        } else if (accepted && matchingRepairOutputs(repair_->output) > repair_->before) {
            repairState_ = baritone::TransferState::Accepted; repair_.reset(); slotChangedAt_ = tick_;
        }
    }
    if (enchant_) {
        const bool rejected = std::ranges::any_of(enchant_->responses, [](const auto& r) { return r.second > 0; });
        const bool accepted = std::ranges::all_of(enchant_->responses, [](const auto& r) { return r.second == 0; });
        if (rejected || tick_ - enchant_->sent > 140) {
            enchantState_ = baritone::TransferState::Rejected;
            enchantError_ = rejected ? "Enchanting request refused by the server; inspect lapis, XP level and bookshelves before retrying" : "Enchanting request was not answered; inspect the open screen before retrying";
            enchant_.reset();
        } else if (accepted) {
            enchantState_ = baritone::TransferState::Accepted; enchant_.reset(); slotChangedAt_ = tick_;
        }
    }
    if (trade_) {
        const bool rejected = std::ranges::any_of(trade_->responses, [](const auto& r) { return r.second > 0; });
        const bool accepted = std::ranges::all_of(trade_->responses, [](const auto& r) { return r.second == 0; });
        if (rejected || tick_ - trade_->sent > 140) {
            tradeState_ = baritone::TransferState::Rejected;
            tradeError_ = rejected ? "Trade request refused by the server; inspect inputs and remaining offer uses before retrying" : "Trade request was not answered; inspect the open screen before retrying";
            trade_.reset();
        } else if (accepted) {
            tradeState_ = baritone::TransferState::Accepted; trade_.reset(); slotChangedAt_ = tick_;
        }
    }
    if (craft_) advanceCraft();
    if (containerOpening_) {
        if (player_->containerManager()) {
            ownedContainer_ = player_->containerManager();
            ownedContainerPos_ = containerOpening_->first;
            containerOpening_.reset();
        }
        else if (tick_ - containerOpening_->second > 100) { containerOpening_.reset(); transferError_ = "Container did not open"; }
    }
    if (transfer_) {
        if (transfer_->result == 0) {
            bool applied = sdk::applyContainerTransfer(*player_, transfer_->source, transfer_->target, transfer_->count,
                transfer_->fromCount, transfer_->toCount, transfer_->receipt, transfer_->snapshot);
            transferState_ = applied ? baritone::TransferState::Accepted : baritone::TransferState::Rejected;
            if (!applied) transferError_ = "Server accepted the move but its slot receipt could not be reconciled; close and reopen the container";
            transfer_.reset(); slotChangedAt_ = tick_;
        } else if (transfer_->result > 0 || tick_ - transfer_->sent > 100) {
            transferState_ = baritone::TransferState::Rejected;
            transferError_ = transfer_->result > 0 ? "Container transfer refused by the server" : "Container transfer response timed out";
            transfer_.reset();
        }
    }
    if (ownedContainer_ && !ownedContainerReady()) {
        ownedContainer_ = nullptr;
        ownedContainerPos_.reset();
    }
    if (containerClosing_ && !containerOpening_ && !transfer_ && !craft_ && !repair_ && !enchant_ && !trade_) {
        if (ownedContainer_ && player_->containerManager() == ownedContainer_) { player_->closeInventory(); inventoryClosedAt_ = tick_; }
        ownedContainer_ = nullptr; ownedContainerPos_.reset(); containerClosing_ = false;
    }
}

std::vector<Vec3d> GamePlayerContext::fallingBlockPositions() const {
    std::vector<Vec3d> positions;
    if (!level_) return positions;
    for (sdk::Actor* actor : level_->actors()) {
        if (actor && actor != player_ && actor->identifier() == "minecraft:falling_block" && actor->aabbShape())
            positions.push_back(toVec(actor->feet()));
    }
    return positions;
}

std::vector<baritone::EntityInfo> GamePlayerContext::entities() const {
    std::lock_guard lock(entityCacheMutex_);
    if (entityCacheTick_ != tick_ || entityCacheLevel_ != level_) {
        entityCache_ = readEntities();
        entityCacheTick_ = tick_;
        entityCacheLevel_ = level_;
    }
    return entityCache_;
}

std::vector<baritone::EntityInfo> GamePlayerContext::readEntities() const {
    std::vector<baritone::EntityInfo> out;
    if (!level_) return out;
    for (sdk::Actor* actor : level_->actors()) {
        if (!actor || actor == player_) continue;
        if (!actor->stateVector() || !actor->aabbShape()) continue;
        baritone::EntityInfo e;
        e.id = actor->runtimeId();
        e.typeId = actor->typeId();
        e.type = actor->identifier();
        e.isPlayer = actor->isPlayer();
        e.isItem = actor->isItem();
        e.baby = actor->dataFlag(11); e.inLove = actor->dataFlag(7);
        e.tamed = actor->dataFlag(28); e.saddled = actor->dataFlag(8); e.dead = actor->isDead();
        if (auto health = actor->attribute("minecraft:health")) e.health = health->value;
        if (e.isPlayer) e.name = static_cast<sdk::Player*>(actor)->name();
        // Best-effort custom (name tag) name: try the likely name components,
        // accepting only a bounded printable string at the component start.
        for (const char* comp : {"CustomNameComponent", "NameTagComponent", "ActorNameComponent"}) {
            auto* c = static_cast<const uint8_t*>(actor->entityContext().raw(componentHash(comp)));
            if (!c || !mem::isReadable(c, sizeof(std::string))) continue;
            const auto& value = mem::member<std::string>(c, 0);
            if (value.size() > 64 || !mem::isReadable(value.data(), value.size())) continue;
            bool printable = true;
            for (const unsigned char ch : value)
                if (ch < 0x20 || ch == 0x7f) printable = false;
            if (printable && !value.empty()) {
                e.customName = value;
                break;
            }
        }
        if (e.isItem) {
            const auto* stack = &mem::member<sdk::ItemStack>(actor, offsets::ItemActor_stack);
            if (mem::isReadable(stack, offsets::ItemStack_size) && stack->count() > 0 && stack->count() <= 64) {
                const auto* weak = mem::member<sdk::Item* const*>(stack, 0x8);
                const auto* item = mem::isReadable(weak, sizeof(*weak)) ? *weak : nullptr;
                if (mem::isReadable(item, offsets::Item_namespacedId + sizeof(sdk::HashedString))) {
                    const auto& name = item->name();
                    if (!name.empty() && name.size() <= 128 && mem::isReadable(name.data(), name.size()) &&
                        std::string_view(name).starts_with("minecraft:")) {
                        e.itemName = name;
                        e.itemCount = stack->count();
                    }
                }
            }
        }
        e.position = toVec(actor->feet());
        out.push_back(std::move(e));
    }
    return out;
}

bool GamePlayerContext::startOrContinueBreaking(const BlockPos& pos, baritone::Direction face) {
    if (toolPolicy_ && !toolPolicy_(hotbar(selectedSlot()))) { stopBreaking(); return false; }
    if (auto world = WorldTracker::get().snapshot(); world) {
        if (auto policy = world->protection(); policy && !policy->permitsModify(pos)) { stopBreaking(); return false; }
    }
    sdk::GameMode* gm = player_->gameMode();
    auto isAirNow = [this](const BlockPos& p) {
        const sdk::Block* b = region_ ? region_->getBlock(toSdk(p)) : nullptr;
        return b && mem::isReadable(b->legacy(), 0x30) && b->legacy()->name() == "minecraft:air";
    };
    bool destroyed = false;
    auto f = static_cast<sdk::Face>(face);
    if (breaking_ && *breaking_ != pos && hitTicks_ > 1 && isAirNow(*breaking_)) {
        // the block hit over several ticks broke (the client removes it a tick after the last
        // hit, so this shows when moving on to the next block): Java's break delay starts now
        WorldTracker::get().refreshAround(*breaking_, 1);
        breaking_.reset();
        breakingFace_.reset();
        hitTicks_ = 0;
        return true;
    }
    if (!breaking_ || *breaking_ != pos) {
        if (actionObserver_) actionObserver_(pos);
        if (breaking_) gm->stopDestroyBlock(toSdk(*breaking_));
        gm->startDestroyBlock(toSdk(pos), f, destroyed);
        breaking_ = pos;
        breakingFace_ = face;
        hitTicks_ = 1;
    } else {
        // Keep hitting the face the break started on: a raycast that lands
        // on another face of the same block this tick must not restart it.
        gm->continueDestroyBlock(toSdk(pos), static_cast<sdk::Face>(breakingFace_.value_or(face)),
                                 player_->stateVector()->pos, destroyed);
        ++hitTicks_;
        if (!destroyed && isAirNow(pos)) {
            destroyed = true;
            WorldTracker::get().refreshAround(pos, 1);
            breaking_.reset();
            breakingFace_.reset();
            hitTicks_ = 0;
            return true;
        }
    }
    if (destroyed) {
        breaking_.reset();
        breakingFace_.reset();
        WorldTracker::get().refreshAround(pos, 1);
        bool multiTick = hitTicks_ > 1;
        hitTicks_ = 0;
        return multiTick;
    }
    return false;
}

void GamePlayerContext::stopBreaking() {
    gamehooks::holdBreak(0);  // mouse-hold breaking has no packet state to clear
    if (!breaking_) return;
    player_->gameMode()->stopDestroyBlock(toSdk(*breaking_));
    breaking_.reset();
    breakingFace_.reset();
}

void GamePlayerContext::useItemOn(const BlockPos& pos, baritone::Direction face, const Vec3d&) {
    if (auto world = WorldTracker::get().snapshot(); world) {
        if (auto policy = world->protection(); policy && (!policy->permitsModify(pos) || !policy->permitsModify(pos.offset(face)))) return;
    }
    baritone::HotbarStack held = hotbar(selectedSlot());
    if (held.isBlock && actionObserver_) {
        auto& tracker = WorldTracker::get(); tracker.refreshAround(pos,0);
        if (auto world = tracker.snapshot()) {
            baritone::BlockStateInterface blocks(world);
            actionObserver_(baritone::ActionHistory::placementTarget(pos,face,blocks.props(pos.x,pos.y,pos.z)));
        }
    }
    if (held.count > 0 && !held.isBlock) {
        // items (bone meal, seeds, buckets...): GameMode::buildBlock only places blocks, so a real
        // right click on the block the player looks at (the caller checked it is `pos`)
        gamehooks::requestClick(2);
        clickRefreshes_.emplace_back(pos, tick_ + 4);
        clickRefreshes_.emplace_back(pos, tick_ + 10);  // the server's answer, on a slow connection
    } else {
        player_->gameMode()->buildBlock(toSdk(pos), static_cast<sdk::Face>(face));
    }
    WorldTracker::get().refreshAround(pos, 1);
}

void GamePlayerContext::refreshClickedBlocks() {
    std::erase_if(clickRefreshes_, [this](const auto& r) {
        if (r.second > tick_) return false;
        WorldTracker::get().refreshAround(r.first, 1);
        return true;
    });
}

void GamePlayerContext::refreshWorld(const BlockPos& center, int radius) {
    WorldTracker::get().refreshAround(center, radius);
}

}  // namespace platform

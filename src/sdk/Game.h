#pragma once
// Thin views over the game objects we use. Classes are opaque: every access goes through
// an offset or a vtable index from sdk/Offsets.h.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "memory/Memory.h"
#include "sdk/Components.h"
#include "sdk/Math.h"
#include "sdk/Nbt.h"
#include "sdk/Offsets.h"

// Our std::string must have the same layout as the game's (MSVC STL, no iterator debugging).
static_assert(sizeof(std::string) == 32, "Build in Release/RelWithDebInfo: the game's std::string is 32 bytes");

namespace sdk {
class Actor;

struct HashedString {
    uint64_t hash;
    std::string str;
    const HashedString* lastMatch;
};

enum class Face : uint8_t { Down = 0, Up = 1, North = 2, South = 3, West = 4, East = 5 };

class BlockLegacy {
public:
    // e.g. "minecraft:stone"
    const std::string& name() const { return mem::member<HashedString>(this, offsets::BlockLegacy_namespacedId).str; }
};

class Block {
public:
    BlockLegacy* legacy() const { return mem::member<BlockLegacy*>(this, offsets::Block_legacy); }
    // {"name": "minecraft:stone_slab", "states": {"minecraft:vertical_half": "top", ...}, "version": ...}
    const nbt::CompoundTag& serializationId() const {
        return mem::member<nbt::CompoundTag>(this, offsets::Block_serializationId);
    }
    const nbt::CompoundTag* states() const { return serializationId().compound("states"); }
};

class BlockSource {
public:
    const Block* getBlock(const BlockPos& pos) const {
        return mem::callVirtual<const Block*, const BlockPos&>(this, offsets::BlockSource_vt_getBlock, pos);
    }
    // layer 1 = the "extra" block (water in waterlogged blocks)
    const Block* getBlock(const BlockPos& pos, uint32_t layer) const {
        return mem::callVirtual<const Block*, const BlockPos&, uint32_t>(this, offsets::BlockSource_vt_getBlockLayer,
                                                                         pos, layer);
    }
    const void* getBlockEntity(const BlockPos& pos) const {
        return mem::callVirtual<const void*, const BlockPos&>(this, offsets::BlockSource_vt_getBlockEntity, pos);
    }
    bool hasChunksAt(const BlockPos& pos, int radius) const {
        return mem::callVirtual<bool, const BlockPos&, int, bool>(this, offsets::BlockSource_vt_hasChunksAt, pos,
                                                                  radius, false);
    }
    int minHeight() const { return mem::member<int16_t>(this, offsets::BlockSource_minHeight); }
    int maxHeight() const { return mem::member<int16_t>(this, offsets::BlockSource_maxHeight); }
};

class Item {
public:
    const std::string& name() const { return mem::member<HashedString>(this, offsets::Item_namespacedId).str; }
};

class ItemStack {
public:
    Item* item() const {
        auto weak = mem::member<Item**>(this, 0x8);  // WeakPtr<Item>
        return weak ? *weak : nullptr;
    }
    uint8_t count() const { return mem::member<uint8_t>(this, 0x22); }
    bool empty() const { return item() == nullptr || count() == 0; }
    const Block* block() const { return mem::member<const Block*>(this, 0x18); }  // set for block items
    // Durability used (ItemStackBase::getDamageValue) and the item's maximum (0 = no durability).
    int damage() const;
    int maxDamage() const;
    int maxStackSize() const;
    bool mergeCompatible(const ItemStack& other) const;
    std::string plainStackKey() const;
    const nbt::CompoundTag* itemData() const;
    // Enchantments (Bedrock ids: 15 efficiency, 16 silk touch, 17 unbreaking...) -> level.
    std::vector<std::pair<int, int>> enchants() const;
    std::string customName() const;
    // Potion data value (Bedrock aux: 5/6 night vision, 12/13 fire resistance,
    // 19/20 water breathing, 34/35 weakness...), -1 for non-potions.
    int potionData() const;
};

class Inventory {
public:
    ItemStack* getItem(int slot) const {
        return mem::callVirtual<ItemStack*, int>(this, offsets::Inventory_vt_getItem, slot);
    }
    // Client-side only: the server must be told separately (see sendInventoryMove).
    void setItem(int slot, const ItemStack& stack) {
        mem::callVirtual<void, int, const ItemStack&>(this, offsets::Inventory_vt_setItem, slot, stack);
    }
};

class PlayerInventory {
public:
    int& selectedSlot() { return mem::member<int>(this, offsets::PlayerInventory_selectedSlot); }
    Inventory* inventory() const { return mem::member<Inventory*>(this, offsets::PlayerInventory_inventory); }
};

// Vtable order of GameMode (index 0 is the destructor).
class GameMode {
public:
    bool interact(Actor& actor, const Vec3& hit) {
        return mem::callVirtual<bool, Actor&, const Vec3&, int>(this, 14, actor, hit, 0);
    }
    bool attack(Actor& actor, const Vec3& hit) {
        return mem::callVirtual<bool, Actor&, const Vec3&>(this, 15, actor, hit);
    }
    bool startDestroyBlock(const BlockPos& pos, Face face, bool& hasDestroyedBlock) {
        return mem::callVirtual<bool, const BlockPos&, uint8_t, bool&>(this, 1, pos, static_cast<uint8_t>(face),
                                                                       hasDestroyedBlock);
    }
    // Verified on 26.60: continueDestroyBlock(pos, face, Vec3 const& playerPos, bool& hasDestroyedBlock)
    bool continueDestroyBlock(const BlockPos& pos, Face face, const Vec3& playerPos, bool& hasDestroyedBlock) {
        return mem::callVirtual<bool, const BlockPos&, uint8_t, const Vec3&, bool&>(
            this, 3, pos, static_cast<uint8_t>(face), playerPos, hasDestroyedBlock);
    }
    void stopDestroyBlock(const BlockPos& pos) { mem::callVirtual<void, const BlockPos&>(this, 4, pos); }
    // Right click on a block face: places the held block, opens doors... (sends an
    // ItemUseInventoryTransaction). Verified on 26.60: buildBlock(pos, face, bool offhand?, bool isSimTick);
    // the transaction's trigger type is isSimTick + 1 (1 = player input). A wrong value makes
    // the integrated server drop the connection ("bat" error).
    bool buildBlock(const BlockPos& pos, Face face) {
        return mem::callVirtual<bool, const BlockPos&, uint8_t, bool, bool>(this, 6, pos, static_cast<uint8_t>(face),
                                                                             false, false);
    }
};

class Dimension {
public:
    const std::string& name() const { return mem::member<std::string>(this, offsets::Dimension_name); }
};

class Actor {
public:
    EntityContext& entityContext() { return mem::member<EntityContext>(this, offsets::Actor_entityContext); }

    template <GameComponentType T>
    T* tryGet() {
        return entityContext().tryGet<T>();
    }

    StateVectorComponent* stateVector() const {
        return mem::member<StateVectorComponent*>(this, offsets::Actor_stateVector);
    }
    AABBShapeComponent* aabbShape() const { return mem::member<AABBShapeComponent*>(this, offsets::Actor_aabbShape); }
    ActorRotationComponent* rotation() const {
        return mem::member<ActorRotationComponent*>(this, offsets::Actor_rotation);
    }
    Dimension* dimension() const { return mem::member<std::shared_ptr<Dimension>>(this, offsets::Actor_dimension).get(); }

    uint32_t typeId() {
        auto* c = tryGet<ActorTypeComponent>();
        return c ? c->type : 0;
    }
    bool isPlayer() { return typeId() == offsets::ActorType_Player; }
    bool hasComponent(uint32_t typeHash) { return entityContext().has(typeHash); }
    // ActorEquipmentComponent: unique_ptr<SimpleContainer> hand, armor, ... The armor container
    // (slots 0 head, 1 chest, 2 legs, 3 feet) shares Container::getItem's vtable index with
    // Inventory.
    // A player attribute's current {min, max, value} by name ("minecraft:player.hunger"...).
    struct AttributeValue {
        float min, max, value;
    };
    std::optional<AttributeValue> attribute(std::string_view name) {
        auto* c = static_cast<const uint8_t*>(entityContext().raw(componentHash("AttributesComponent")));
        if (!c || !mem::isReadable(c, offsets::Attributes_instances + 16)) return std::nullopt;
        auto begin = mem::member<const uint8_t*>(c, offsets::Attributes_instances);
        auto end = mem::member<const uint8_t*>(c, offsets::Attributes_instances + 8);
        if (!begin || end < begin || (end - begin) % offsets::AttributeInstance_size != 0 || end - begin > 0x10000) return std::nullopt;
        for (const uint8_t* inst = begin; inst < end; inst += offsets::AttributeInstance_size) {
            if (!mem::isReadable(inst, offsets::AttributeInstance_size)) return std::nullopt;
            auto attr = mem::member<const uint8_t*>(inst, offsets::AttributeInstance_attribute);
            if (!mem::isReadable(attr, offsets::Attribute_name + 16)) continue;
            // 26.70: the attribute name is a {ptr, size} string_view, not an MSVC std::string.
            const char* data = mem::member<const char*>(attr, offsets::Attribute_name);
            uint64_t size = mem::member<uint64_t>(attr, offsets::Attribute_name + 8);
            if (size > 64 || !data || !mem::isReadable(data, static_cast<size_t>(size))) continue;
            if (size == name.size() && std::memcmp(data, name.data(), static_cast<size_t>(size)) == 0)
                return mem::member<AttributeValue>(inst, offsets::AttributeInstance_current);
        }
        return std::nullopt;
    }
    // Remaining ticks of an active effect (Bedrock effect id), -1 if none.
    int effectDurationTicks(uint32_t id) {
        auto* c = static_cast<const uint8_t*>(entityContext().raw(componentHash("MobEffectsComponent")));
        if (!c || !mem::isReadable(c, 16)) return -1;
        auto begin = mem::member<const uint8_t*>(c, 0);
        auto end = mem::member<const uint8_t*>(c, 8);
        if (!begin || end < begin || (end - begin) % offsets::MobEffectInstance_size != 0) return -1;
        const uint8_t* inst = begin + id * offsets::MobEffectInstance_size;
        if (inst >= end || !mem::isReadable(inst, offsets::MobEffectInstance_size)) return -1;
        if (mem::member<uint32_t>(inst, 0) != id) return -1;
        const int duration = mem::member<int32_t>(inst, offsets::MobEffectInstance_duration);
        return duration > 0 ? duration : -1;
    }
    // Amplifier of an active effect (Bedrock effect id: 3 haste, 4 mining fatigue...), -1 if none.
    int effectAmplifier(uint32_t id) {
        auto* c = static_cast<const uint8_t*>(entityContext().raw(componentHash("MobEffectsComponent")));
        if (!c || !mem::isReadable(c, 16)) return -1;
        auto begin = mem::member<const uint8_t*>(c, 0);
        auto end = mem::member<const uint8_t*>(c, 8);
        if (!begin || end < begin || (end - begin) % offsets::MobEffectInstance_size != 0) return -1;
        const uint8_t* inst = begin + id * offsets::MobEffectInstance_size;
        if (inst >= end || !mem::isReadable(inst, offsets::MobEffectInstance_size)) return -1;
        if (mem::member<uint32_t>(inst, 0) != id || mem::member<int32_t>(inst, offsets::MobEffectInstance_duration) <= 0) return -1;
        return mem::member<int32_t>(inst, offsets::MobEffectInstance_amplifier);
    }
    Inventory* handContainer() {
        auto* c = static_cast<Inventory* const*>(entityContext().raw(componentHash("ActorEquipmentComponent")));
        if (!c || !mem::isReadable(c, sizeof(void*))) return nullptr;
        Inventory* hand = c[0];
        return (hand && mem::isReadable(hand, 16)) ? hand : nullptr;
    }
    Inventory* armorContainer() {
        auto* c = static_cast<Inventory* const*>(entityContext().raw(componentHash("ActorEquipmentComponent")));
        if (!c || !mem::isReadable(c + 1, 8)) return nullptr;
        Inventory* armor = c[1];
        if (!mem::isReadable(armor, 16) || mem::member<uint8_t>(armor, 8) != offsets::ContainerType_Armor) return nullptr;
        return armor;
    }
    bool isDead() { return hasComponent(componentHash("IsDeadFlagComponent")); }
    std::optional<bool> dataFlag(unsigned index) const {
        if (index >= 131) return std::nullopt;
        const auto* flags = static_cast<const uint64_t*>(const_cast<Actor*>(this)->entityContext().raw(componentHash("ActorDataFlagComponent")));
        if (!mem::isReadable(flags, ((index / 64) + 1) * sizeof(uint64_t))) return std::nullopt;
        return (flags[index / 64] & (uint64_t{1} << (index % 64))) != 0;
    }
    bool isSleeping() { return hasComponent(componentHash("PlayerIsSleepingFlagComponent")); }
    // MovementAbilitiesComponent: flags at +4, bit 0 = flying (creative flight), bits 1-3 set
    // when the player may fly.
    bool isFlying() {
        auto* c = static_cast<const uint8_t*>(entityContext().raw(componentHash("MovementAbilitiesComponent")));
        return c && (c[offsets::MovementAbilities_flags] & 1);
    }
    bool isItem() { return typeId() == offsets::ActorType_ItemEntity; }
    uint64_t runtimeId() {
        auto* c = tryGet<RuntimeIDComponent>();
        return c ? c->runtimeId : 0;
    }
    // "minecraft:zombie"
    std::string identifier() {
        auto* c = tryGet<ActorDefinitionIdentifierComponent>();
        if (!c) return {};
        const auto& id = c->identifier;  // fullName is "minecraft:zombie<initEvent>"
        const bool primaryValid = id.nameSpace.size() <= 128 && !id.identifier.empty() && id.identifier.size() <= 128 &&
                                  (id.nameSpace.empty() || mem::isReadable(id.nameSpace.data(), id.nameSpace.size())) &&
                                  mem::isReadable(id.identifier.data(), id.identifier.size());
        if (primaryValid)
            return (id.nameSpace.empty() ? "minecraft" : id.nameSpace) + ":" + id.identifier;
        // 26.71 fallback: the separate namespace/identifier strings read empty
        // for most actors, while fullName / the canonical name still hold the
        // namespaced identifier. Validate strictly before trusting either.
        const auto usable = [](const std::string& value) {
            if (value.empty() || value.size() > 128 || !mem::isReadable(value.data(), value.size())) return false;
            const auto colon = value.find(':');
            if (colon == std::string::npos || colon == 0 || colon > 32) return false;
            for (char ch : value) {
                const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == ':' || ch == '<' || ch == '>';
                if (!ok) return false;
            }
            return true;
        };
        for (const std::string* candidate : {&id.fullName, &id.canonicalName.str}) {
            if (!usable(*candidate)) continue;
            std::string value = candidate->substr(0, candidate->find('<'));
            if (usable(value)) return value;
        }
        return {};
    }

    // Eye position for players; feet = aabb min y.
    Vec3 position() const { return stateVector()->pos; }
    Vec3 feet() const {
        const AABB& box = aabbShape()->box;
        return {(box.min.x + box.max.x) * 0.5f, box.min.y, (box.min.z + box.max.z) * 0.5f};
    }
};

class Player : public Actor {
public:
    PlayerInventory* supplies() const { return mem::member<PlayerInventory*>(this, offsets::Player_supplies); }
    GameMode* gameMode() const { return mem::member<GameMode*>(this, offsets::Player_gameMode); }
    const std::string& name() const { return mem::member<std::string>(this, offsets::Player_name); }
    MoveInputComponent* moveInput() { return tryGet<MoveInputComponent>(); }
};

class LocalPlayer : public Player {
public:
    void* containerManager() const { return mem::member<void*>(this, offsets::Player_containerManager); }
    // Tick only. 26.60 validates main-inventory slots against the open screen.
    void openInventory();
    bool openCreativeInventoryScreen();
    void closeInventory();
};

// Frees memory allocated by the game (its operator delete / custom allocator).
void gameFree(void* ptr);
// Allocates with the game's allocator (for objects the game will delete).
void* gameAlloc(std::size_t size);

// Asks the server to move slotA's stack to slotB (0-8 hotbar, 9-35 main inventory), swapping
// them when slotB is not empty: an ItemStackRequest like the inventory screen's. Returns the
// request id (negative) or 0 if nothing was sent. The client's slots do not change: call
// applyInventoryMoveLocally once the server accepted it (predicting first makes it refuse).
int sendInventoryMove(LocalPlayer& player, int slotA, int slotB);
// Same move on the client's inventory only. Tick only: item stacks need the game's item
// registry, which is only reachable during the tick.
bool applyInventoryMoveLocally(LocalPlayer& player, int slotA, int slotB);

// What the crosshair points at (the game's pick), used by its mouse clicks.
struct HitResult {
    Vec3 start;
    Vec3 end;
    int32_t type;  // 0 block, 1 entity, 3 nothing
    uint8_t face;
    BlockPos block;
    Vec3 pos;
};

class Level {
public:
    // Every actor loaded on the client.
    std::vector<Actor*> actors() const;
    const HitResult* hitResult() const;
    // Name of the world (empty if unreadable).
    std::string name() const;
    std::string id() const;
};

struct Vec4 {
    float x, y, z, w;
};

// The camera entity component read by UpdatePlayerFromCameraSystemUtil::_updatePlayer.
struct CameraComponent {
    char pad[0x38];
    Vec4 lookAngles;  // orientation quaternion
    Vec3 position;
};

// pitch/yaw in degrees <-> the camera quaternion convention of the game
Vec4 rotationToQuaternion(float pitch, float yaw);

class GuiData {
public:
    void displayClientMessage(const std::string& message);
};

// Level of the running world, refreshed by the subTick hook every tick (26.70:
// ClientInstance no longer exposes usable getRegion/getLocalPlayer slots).
extern Level* g_tickLevel;

class ClientInstance {
public:
    // Primary client instance, or nullptr while the game is starting.
    static ClientInstance* get();

    BlockSource* region() const;
    LocalPlayer* localPlayer() const;
    GuiData* guiData() const { return mem::member<GuiData*>(this, offsets::ClientInstance_guiData); }
    // 26.60 RVA 0x6593740: queues the game's own leave operation on its scheduler.
    void requestLeaveGameAsync() { mem::callVirtual<void>(this, offsets::ClientInstance_vt_requestLeaveGameAsync); }
    void* minecraftGame() const { return mem::member<void*>(this, offsets::ClientInstance_minecraftGame); }
    // The game only reads movement keys while the cursor is grabbed (in game, window focused).
    bool& cursorGrabbedFlag() const { return mem::member<bool>(minecraftGame(), offsets::MinecraftGame_cursorGrabbed); }
};

}  // namespace sdk

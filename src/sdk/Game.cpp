#include "sdk/Game.h"

#include "core/GameVersion.h"
#include "core/Paths.h"

#include <cmath>
#include <algorithm>
#include <format>
#include <cstring>
#include <map>
#include <memory>

#include "memory/Signatures.h"
#include <Windows.h>
#include "core/Log.h"

namespace sdk {

namespace {

struct ClientInterface {
    void* clientInterface;       // complete object +0x18 (26.70)
    void* clientInterface98;     // complete object +0x98
    void* clientInterfaceA0;     // complete object +0xA0
    std::shared_ptr<ClientInstance> instance;
};
static_assert(sizeof(ClientInterface) == 0x28);
static_assert(offsetof(ClientInterface, instance) == 0x18);

}  // namespace

void LocalPlayer::openInventory() {
    // Mirror the native inventory-key handler at 26.63 RVA 0x657E3B2. Calling the
    // client-only openInventory virtual skips server authorization of the container.
    // The server answers this request by opening the game's normal inventory UI.
    struct InventoryOpenPacket {
        uintptr_t vtable;
        uint32_t priority = 2, reliability = 1;
        uint8_t senderSubId = 0, handled = 0;
        uint8_t pad0[6]{};
        uint64_t receiveTime = 0;
        void* handler = nullptr;
        uint32_t compressibility = 0;
        uint8_t pad1[4]{};
        uint8_t action = 6;  // InteractPacket::OpenInventory
        uint8_t pad2[7]{};
        uint64_t targetId;
        Vec3 position{};
        bool hasPosition = false;
        uint8_t pad3[3]{};
        uint32_t serializationMode = 5;
    };
    static_assert(sizeof(InventoryOpenPacket) == 0x58);
    static_assert(offsetof(InventoryOpenPacket, action) == 0x30);
    static_assert(offsetof(InventoryOpenPacket, targetId) == 0x38);
    static_assert(offsetof(InventoryOpenPacket, serializationMode) == 0x50);
    InventoryOpenPacket packet{};
    packet.vtable = sigs::InteractPacket_vtable.address;
    packet.targetId = runtimeId();
    mem::callVirtual<void, InventoryOpenPacket&>(this, offsets::Player_vt_sendNetworkPacket, packet);
}

bool LocalPlayer::openCreativeInventoryScreen() {
    // Use the complete inventory-key handler, not LocalPlayer vt C3: the latter
    // is a server-open callback and omits Creative's controller preparation.
    // Checked in 1.26.6301.0 at +657E170, including the native request/scene branch.
    const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto* client=ClientInstance::get(); const auto address=base+gameversion::profile().inventoryKey;
    constexpr uint8_t prefix[]{0x55,0x41,0x56,0x56,0x57,0x53,0x48,0x81,0xEC,0x90,0,0,0};
    if (!client || client->localPlayer()!=this || containerManager() || !mem::isReadable(reinterpret_cast<void*>(address),sizeof(prefix)) ||
        std::memcmp(reinterpret_cast<void*>(address),prefix,sizeof(prefix))!=0) return false;
    reinterpret_cast<void(__fastcall*)(ClientInstance*,int)>(address)(client,0); return true;
}

void LocalPlayer::closeInventory() {
    if (!containerManager()) return;
    auto* client=ClientInstance::get();
    // 1.26.6301.0 ClientInstance::getClientSceneStack returns a checked weak
    // wrapper around this pointer. Queue the normal pop: the UI's onExit owns
    // container cleanup, after all its bound callbacks have finished.
    auto* scene=client ? mem::member<void*>(client,offsets::ClientInstance_sceneStack) : nullptr;
    const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!mem::isReadable(scene,0x40) || reinterpret_cast<uintptr_t>(mem::vtable(scene)[26])!=base+gameversion::profile().scenePop) {
        logger::warn("Cannot close container: native scene-stack interface does not match this game profile"); return;
    }
    mem::callVirtual<void,int>(scene,26,1);
}

ClientInstance* ClientInstance::get() {
    static ClientInstance* cached = nullptr;
    if (cached) return cached;

    void* winMain = *sigs::PlatformGameCore.as<void**>();
    if (!winMain) return nullptr;
    void* platform = mem::member<void*>(winMain, offsets::WinMain_platform);
    if (!platform) return nullptr;
    void* holder = mem::member<void*>(platform, offsets::Platform_gameHolder);
    if (!holder) return nullptr;
    void* game = mem::member<void*>(holder, offsets::GameHolder_minecraftGame);
    if (!game) return nullptr;

    const auto& clients = mem::member<std::map<uint8_t, ClientInterface>>(game, offsets::MinecraftGame_clientInstances);
    auto it = clients.find(0);
    if (it == clients.end()) return nullptr;
    cached = it->second.instance.get();
    return cached;
}

Level* g_tickLevel = nullptr;

LocalPlayer* ClientInstance::localPlayer() const {
    static LocalPlayer* cached = nullptr;
    if (cached && mem::isReadable(cached, 0x300) && cached->typeId() == offsets::ActorType_Player) return cached;
    cached = nullptr;
    if (!g_tickLevel) return nullptr;
    for (Actor* actor : g_tickLevel->actors()) {
        if (actor && mem::isReadable(actor, 0x300) && actor->typeId() == offsets::ActorType_Player) {
            cached = static_cast<LocalPlayer*>(actor);
            return cached;
        }
    }
    return nullptr;
}

BlockSource* ClientInstance::region() const {
    auto* player = localPlayer();
    if (!player) return nullptr;
    auto* dim = player->dimension();
    return dim ? mem::member<BlockSource*>(dim, offsets::Dimension_blockSource) : nullptr;
}

void gameFree(void* ptr) {
    if (!ptr) return;
    sigs::GameOperatorDelete.as<void(__fastcall*)(void*)>()(ptr);
}

void* gameAlloc(std::size_t size) {
    // operator delete reads the allocator from a global: mov rcx, [rip+global] at +0x15
    uintptr_t del = sigs::GameOperatorDelete.address;
    auto global = reinterpret_cast<void* const*>(del + 0x1C + *reinterpret_cast<const int32_t*>(del + 0x18));
    void* allocator = *global;
    return allocator ? mem::callVirtual<void*, std::size_t>(allocator, 1, size) : nullptr;
}

namespace {

// ItemStackRequestSlotInfo: FullContainerName {name, optional<uint> dynamicId}, slot, net id
void fillSlotInfo(uint8_t* info, int slot, const ItemStack* stack) {
    std::memset(info, 0, 0x28);
    info[0x0] = slot < 9 ? offsets::ContainerEnumName_Hotbar : offsets::ContainerEnumName_Inventory;
    info[0xC] = static_cast<uint8_t>(slot);
    std::memcpy(info + 0x10, reinterpret_cast<const uint8_t*>(stack) + offsets::ItemStack_netIdVariant, 0x18);
}

// A copy of an ItemStack in caller-provided storage (the game's copy: base copy, vtable, net id).
struct StackCopy {
    alignas(16) uint8_t bytes[offsets::ItemStack_size];
    explicit StackCopy(const ItemStack& src) {
        sigs::ItemStackBase_copy.as<void*(__fastcall*)(void*, const void*)>()(bytes, &src);
        std::memcpy(bytes, &src, sizeof(uintptr_t));  // ItemStack vtable
        std::memcpy(bytes + offsets::ItemStack_netIdVariant,
                    reinterpret_cast<const uint8_t*>(&src) + offsets::ItemStack_netIdVariant, 0x18);
    }
    ~StackCopy() { mem::callVirtual<void*, uint32_t>(bytes, 0, 0u); }  // destructor, no delete
    StackCopy(const StackCopy&) = delete;
    StackCopy& operator=(const StackCopy&) = delete;
    const ItemStack& get() const { return *reinterpret_cast<const ItemStack*>(bytes); }
};

}  // namespace

int sendInventoryMove(LocalPlayer& player, int slotA, int slotB) {
    if (slotA < 0 || slotA >= 36 || slotB < 0 || slotB >= 36 || slotA == slotB) return 0;
    PlayerInventory* supplies = player.supplies();
    Inventory* inv = supplies ? supplies->inventory() : nullptr;
    const ItemStack* a = inv ? inv->getItem(slotA) : nullptr;
    const ItemStack* b = inv ? inv->getItem(slotB) : nullptr;
    if (!a || !b || a->empty()) return 0;
    void* manager = mem::member<void*>(&player, offsets::Player_itemStackNetManager);
    if (!mem::isReadable(manager, 0x70) || !mem::member<bool>(manager, offsets::ItemStackNetManager_enabled)) return 0;
    if (mem::member<void*>(manager, offsets::ItemStackNetManager_currentRequest)) return 0;  // one being built

    auto* action = static_cast<uint8_t*>(gameAlloc(offsets::ItemStackRequestTransfer_size));
    if (!action) return 0;
    std::memset(action, 0, offsets::ItemStackRequestTransfer_size);
    *reinterpret_cast<uintptr_t*>(action) = sigs::ItemStackRequestTransfer_vtable.address;
    action[0x10] = 1;
    if (b->empty()) {
        // the server refuses a swap with an empty slot: place the whole stack there instead
        action[0x8] = 1;  // ItemStackRequestActionType::Place
        action[0x11] = 1;
        action[0x12] = a->count();
    } else {
        action[0x8] = 2;  // ItemStackRequestActionType::Swap
    }
    fillSlotInfo(action + offsets::ItemStackRequestTransfer_src, slotA, a);
    fillSlotInfo(action + offsets::ItemStackRequestTransfer_dst, slotB, b);

    sigs::ItemStackNet_beginRequest.as<void(__fastcall*)(void*, bool)>()(manager, false);
    // ItemStackRequestData: request id (int) at +8
    void* request = mem::member<void*>(manager, offsets::ItemStackNetManager_currentRequest);
    int id = request ? mem::member<int32_t>(request, 8) : 0;
    void* owned = action;  // std::unique_ptr passed by value: the callee keeps or deletes it
    sigs::ItemStackNet_addRequestAction.as<void(__fastcall*)(void*, void**)>()(manager, &owned);
    sigs::ItemStackNet_endRequest.as<void(__fastcall*)(void*)>()(manager);  // queued, sent this tick
    return id;
}

bool applyInventoryMoveLocally(LocalPlayer& player, int slotA, int slotB) {
    if (slotA < 0 || slotA >= 36 || slotB < 0 || slotB >= 36 || slotA == slotB) return false;
    PlayerInventory* supplies = player.supplies();
    Inventory* inv = supplies ? supplies->inventory() : nullptr;
    const ItemStack* a = inv ? inv->getItem(slotA) : nullptr;
    const ItemStack* b = inv ? inv->getItem(slotB) : nullptr;
    if (!a || !b) return false;
    StackCopy copyA(*a), copyB(*b);
    inv->setItem(slotA, copyB.get());
    inv->setItem(slotB, copyA.get());
    return true;
}

std::vector<Actor*> Level::actors() const {
    // The game builds the vector with its own allocator: read it, then free its buffer
    // with the game's operator delete.
    struct RawVector {
        Actor** first = nullptr;
        Actor** last = nullptr;
        Actor** end = nullptr;
    } raw;
    mem::callVirtual<RawVector*, RawVector*>(this, offsets::Level_vt_getRuntimeActorList, &raw);
    std::vector<Actor*> out(raw.first, raw.last);
    gameFree(raw.first);
    return out;
}

std::string Level::name() const {
    void* data = mem::member<std::shared_ptr<void>>(this, offsets::Level_levelData).get();
    if (!mem::isReadable(data, offsets::LevelData_levelName + 0x20)) return {};
    const auto& name = mem::member<std::string>(data, offsets::LevelData_levelName);
    if (name.size() > 256 || !mem::isReadable(name.data(), name.size() + 1)) return {};
    return name;
}

const HitResult* Level::hitResult() const {
    if (!this) return nullptr;
    // The game's getHitResult (vtable 0x14F) is `mov rax, [rcx+disp32]; ret`.
    // Read the member offset from it so game updates that move the field keep working.
    static std::ptrdiff_t offset = [this]() -> std::ptrdiff_t {
        if (!mem::isReadable(this, sizeof(void*))) return 0;
        void** vt = mem::vtable(this);
        constexpr std::size_t slot = offsets::Level_vt_getHitResult;
        if (mem::isReadable(vt, (slot + 1) * sizeof(void*))) {
            const void* fn = vt[slot];
            const auto* code = static_cast<const uint8_t*>(fn);
            if (mem::isReadable(code, 8) && code[0] == 0x48 && code[1] == 0x8B && code[2] == 0x81 && code[7] == 0xC3) {
                int32_t disp = 0;
                std::memcpy(&disp, code + 3, sizeof(disp));
                if (disp > 0 && disp < 0x4000) return disp;
            }
        }
        // Fallback: pick the candidate that currently holds a readable HitResult.
        for (std::ptrdiff_t candidate : {std::ptrdiff_t{0x1E8}, std::ptrdiff_t{0x1F0}}) {
            const void* p = mem::member<const void*>(this, candidate);
            if (mem::isReadable(p, sizeof(HitResult))) return candidate;
        }
        return offsets::Level_hitResult;
    }();
    return mem::member<const HitResult*>(this, offset);
}
std::string Level::id() const {
    if (!this) return {};
    auto readAt = [this](std::ptrdiff_t offset) -> std::string {
        if (!mem::isReadable(this, offset + sizeof(std::string))) return {};
        const auto& value = mem::member<std::string>(this, offset);
        if (value.empty() || value.size() > 128 || value.capacity() < value.size() ||
            !mem::isReadable(value.data(), value.size() + 1)) return {};
        return value;
    };
    static std::ptrdiff_t matched = 0;
    if (matched) {
        std::string value = readAt(matched);
        if (paths::isLocalSaveId(value)) return value;
        matched = 0;
    }
    // 26.70 stores the save id at +0x260, 26.71 at +0x258: recognize the field
    // by matching the actual local save folders.
    for (std::ptrdiff_t candidate : {std::ptrdiff_t{0x260}, std::ptrdiff_t{0x258}}) {
        std::string value = readAt(candidate);
        if (paths::isLocalSaveId(value)) {
            matched = candidate;
            return value;
        }
    }
    return {};
}

Vec4 rotationToQuaternion(float pitch, float yaw) {
    // Euler (pitch, yaw, roll = 0) to quaternion, in the component order the game uses.
    constexpr float kDegToRad = 3.14159265358979f / 180.f;
    float cx = std::cos(pitch * kDegToRad * 0.5f), sx = std::sin(pitch * kDegToRad * 0.5f);
    float cy = std::cos(yaw * kDegToRad * 0.5f), sy = std::sin(yaw * kDegToRad * 0.5f);
    return {-sx * sy, cx * cy, sx * cy, cx * sy};
}

void GuiData::displayClientMessage(const std::string& message) {
    // 26.70: the old displayClientMessage(string, optional, bool) entry is gone.
    // Build the GuiMessage the dispatcher would build and call _addMessage directly.
    // Field layout verified against the 26.70 dispatcher (GuiMessage size 0x118).
    struct GuiMessage {
        uint32_t type = 2;  // GuiMessage::MessageType::ClientMessage
        uint32_t pad0 = 0;
        std::string messageText;
        std::string filteredStorage;
        bool filteredEngaged = false;
        char pad1[7]{};
        std::string ttsMessage;
        std::string username;
        std::string fullString;
        std::string filteredFullStorage;
        bool filteredFullEngaged = false;
        char pad2[7]{};
        std::string xuid;
        bool forceVisible = true;
        bool ttsRequired = false;
        char pad3[2]{};
        float duration = 30.f;
        bool hasBeenSeen = false;
        bool hasEverBeenSeen = false;
        char pad4[2]{};
        uint32_t direction = 0;
        bool isLocalPlayer = true;
        char pad5[0x118 - 0x109]{};
    };
    static_assert(sizeof(GuiMessage) == 0x118);
    static_assert(offsetof(GuiMessage, messageText) == 0x8);
    static_assert(offsetof(GuiMessage, ttsMessage) == 0x50);
    static_assert(offsetof(GuiMessage, fullString) == 0x90);
    static_assert(offsetof(GuiMessage, xuid) == 0xD8);
    static_assert(offsetof(GuiMessage, duration) == 0xFC);
    GuiMessage msg;
    msg.messageText = message;
    msg.ttsMessage = message;
    msg.fullString = message;
    using Fn = void(__fastcall*)(GuiData*, GuiMessage*, uint32_t);
    sigs::GuiData_displayMessage.as<Fn>()(this, &msg, 0);
}

// ---- item durability and enchantments ----
// Pure lookups in the item's user data (a CompoundTag), the same calls the game makes to
// show the durability bar: no allocation, nothing written.
namespace {

struct TagView {
    const void* tag;
    uint8_t id() const { return mem::callVirtual<uint8_t>(tag, 5); }  // Tag::getId (vtable +0x28)
};

const void* compoundGet(const void* compound, std::string_view key) {
    using GetFn = const void*(__fastcall*)(const void* compound, const std::string_view* key);
    auto fn = reinterpret_cast<GetFn>(sigs::CompoundTag_get.address);
    if (!fn || !compound) return nullptr;
    return fn(compound, &key);
}

int shortOrByte(const void* tag) {
    if (!tag) return 0;
    uint8_t id = TagView{tag}.id();
    if (id == 1) return mem::member<int8_t>(tag, 8);   // ByteTag
    if (id == 2) return mem::member<int16_t>(tag, 8);  // ShortTag
    if (id == 3) return mem::member<int32_t>(tag, 8);  // IntTag
    return 0;
}

}  // namespace

int ItemStack::damage() const {
    using DamageFn = int16_t(__fastcall*)(const ItemStack*);
    auto fn = reinterpret_cast<DamageFn>(sigs::ItemStackBase_getDamageValue.address);
    return fn && !empty() ? fn(this) : 0;
}

int ItemStack::maxDamage() const {
    const Item* it = item();
    return it ? mem::member<uint16_t>(it, offsets::Item_maxDamage) : 0;
}

int ItemStack::maxStackSize() const {
    const auto* it = item();
    return it ? std::clamp(int(mem::member<uint8_t>(it, offsets::Item_maxStackSize)), 1, 64) : 1;
}
bool ItemStack::mergeCompatible(const ItemStack& other) const {
    return !empty() && !other.empty() && item() == other.item() && block() == other.block() &&
        !mem::member<const void*>(this, offsets::ItemStack_userData) && !mem::member<const void*>(&other, offsets::ItemStack_userData) &&
        mem::member<uint16_t>(this, 0x20) == mem::member<uint16_t>(&other, 0x20);
}
std::string ItemStack::plainStackKey() const {
    if (empty() || mem::member<const void*>(this, offsets::ItemStack_userData)) return {};
    return std::format("{:x}:{:x}:{}", reinterpret_cast<uintptr_t>(item()), reinterpret_cast<uintptr_t>(block()), mem::member<uint16_t>(this, 0x20));
}

const nbt::CompoundTag* ItemStack::itemData() const {
    return mem::member<const nbt::CompoundTag*>(this, offsets::ItemStack_userData);
}

std::vector<std::pair<int, int>> ItemStack::enchants() const {
    std::vector<std::pair<int, int>> out;
    if (empty()) return out;
    const void* userData = mem::member<const void*>(this, offsets::ItemStack_userData);
    const void* list = compoundGet(userData, "ench");
    if (list && TagView{list}.id() == 9) {  // ListTag
        // ListTag: std::vector<std::unique_ptr<Tag>> at +8
        auto begin = mem::member<const void* const*>(list, 0x8);
        auto end = mem::member<const void* const*>(list, 0x10);
        if (begin && end >= begin && end - begin <= 64) {
            for (auto it = begin; it != end; ++it) {
                const void* entry = *it;
                if (!entry || TagView{entry}.id() != 10) continue;  // CompoundTag
                int id = shortOrByte(compoundGet(entry, "id"));
                int lvl = shortOrByte(compoundGet(entry, "lvl"));
                if (id > 0) out.emplace_back(id, lvl);  // id 0 = a name-keyed entry this reader cannot map; fall through to components below
            }
        }
    }
    if (!out.empty()) return out;
    // 1.26 component items (e.g. /enchant) carry enchantments under
    // components -> minecraft:enchantments -> levels {name: level} instead of
    // the legacy "ench" list. Map the names this project reads to numeric ids.
    const auto* data = itemData();
    if (!data) return out;
    const auto* components = data->compound("components");
    const auto* enchComp = components ? components->compound("minecraft:enchantments") : nullptr;
    const auto* levels = enchComp ? enchComp->compound("levels") : nullptr;
    if (!levels) return out;
    static constexpr std::pair<std::string_view, int> nameToId[] = {
        {"depth_strider", 7}, {"efficiency", 15}, {"silk_touch", 16}, {"frost_walker", 25},
        {"mending", 26}, {"riptide", 30},
    };
    for (const auto& [name, variant] : levels->tags) {
        if (variant.type() != nbt::TagType::Int && variant.type() != nbt::TagType::Short &&
            variant.type() != nbt::TagType::Byte)
            continue;
        std::string_view base = name.starts_with("minecraft:") ? std::string_view(name).substr(10) : name;
        for (auto [enchName, id] : nameToId)
            if (enchName == base) out.emplace_back(id, static_cast<int>(levels->integer(name).value_or(0)));
    }
    return out;
}

int ItemStack::potionData() const {
    if (empty()) return -1;
    const auto* tag = compoundGet(mem::member<const void*>(this, offsets::ItemStack_userData), "Potion");
    if (tag) return shortOrByte(tag);
    // 1.26 component potions may carry the type only as the stack aux value.
    return mem::member<uint16_t>(this, 0x20);
}

std::string ItemStack::customName() const {
    if (empty()) return {};
    const auto* display = compoundGet(mem::member<const void*>(this, offsets::ItemStack_userData), "display");
    if (!display || TagView{display}.id() != 10) return {};
    const auto* name = compoundGet(display, "Name");
    if (!name || TagView{name}.id() != 8 || !mem::isReadable(name, 40)) return {};
    const auto& value = mem::member<std::string>(name, 8);
    return value.size() <= 4096 ? value : std::string{};
}

}  // namespace sdk


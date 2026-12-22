#pragma once
#include <cstddef>
#include <cstdint>

// Shared member offsets and vtable indices for the supported Windows builds.
// Image-relative addresses are selected in core/NativeProfiles.inc.
namespace offsets {

// Platform_GameCore global -> object with Platform_GameCore* at +0x18 (was +0x8 up to 26.65)
inline constexpr std::ptrdiff_t WinMain_platform = 0x18;
inline constexpr std::ptrdiff_t Platform_gameHolder = 0x118;
inline constexpr std::ptrdiff_t GameHolder_minecraftGame = 0x48;
// std::map<uint8_t, {void*, void*, shared_ptr<ClientInstance>}>
inline constexpr std::ptrdiff_t MinecraftGame_clientInstances = 0x9F8;

inline constexpr std::ptrdiff_t MinecraftGame_cursorGrabbed = 0x1F8;  // bool

inline constexpr std::ptrdiff_t ClientInstance_minecraftGame = 0x1D0;
inline constexpr std::size_t ClientInstance_vt_getRegion = 0x1D;
inline constexpr std::size_t ClientInstance_vt_getLocalPlayer = 0x1E;
inline constexpr std::size_t ClientInstance_vt_requestLeaveGameAsync = 0xD;
inline constexpr std::ptrdiff_t ClientInstance_guiData = 0x678;
inline constexpr std::ptrdiff_t ClientInstance_sceneStack = 0x5F8;  // ISceneStack*

inline constexpr std::ptrdiff_t Actor_entityContext = 0x8;
inline constexpr std::ptrdiff_t Actor_dimension = 0x1F0;  // std::shared_ptr<Dimension>
inline constexpr std::ptrdiff_t Actor_stateVector = 0x248;
inline constexpr std::ptrdiff_t Actor_aabbShape = 0x250;
inline constexpr std::ptrdiff_t Actor_rotation = 0x258;

inline constexpr std::ptrdiff_t Player_supplies = 0x5F8;  // PlayerInventory*
inline constexpr std::ptrdiff_t Player_gameMode = 0xAE0;
inline constexpr std::ptrdiff_t Player_name = 0xC00;  // std::string
inline constexpr std::ptrdiff_t Player_containerManager = 0x5E0;  // shared_ptr<ContainerManagerModel>
inline constexpr std::size_t Player_vt_sendNetworkPacket = 0xE4;
inline constexpr std::size_t Player_vt_deleteContainerManager = 0xDC;
inline constexpr std::ptrdiff_t LocalPlayer_containerCloseInfo = 0xEEC;  // {int8 type, bool close}

inline constexpr std::ptrdiff_t PlayerInventory_selectedSlot = 0x10;
inline constexpr std::ptrdiff_t PlayerInventory_inventory = 0xB8;
inline constexpr std::size_t Inventory_vt_getItem = 7;
inline constexpr std::size_t Inventory_vt_setItem = 0xC;  // Container::setItem(int, ItemStack const&)
inline constexpr std::ptrdiff_t MovementAbilities_flags = 0x4;  // bit 0: flying
inline constexpr std::size_t ItemStack_size = 0x98;       // vtable at +0, virtual destructor first

// Server-authoritative inventory (ItemStackRequest), see sdk::sendInventoryMove
inline constexpr std::ptrdiff_t Player_itemStackNetManager = 0xAF8;          // ItemStackNetManagerClient*
inline constexpr std::ptrdiff_t ItemStackNetManager_enabled = 0x9;           // bool
inline constexpr std::ptrdiff_t ItemStackNetManager_currentRequest = 0x68;   // unique_ptr<ItemStackRequestData>
inline constexpr std::ptrdiff_t ItemStackNetManager_requestQueue = 0x70;
inline constexpr std::ptrdiff_t ItemStack_userData = 0x10;     // CompoundTag* (Damage, ench...)
inline constexpr std::ptrdiff_t Item_maxDamage = 0x158;        // short, Item vtable 0x24 getMaxDamage
inline constexpr std::ptrdiff_t Item_maxStackSize = 0xA8;      // byte, getter RVA 0x176E30 / vtable slot 100
inline constexpr std::ptrdiff_t ItemStack_netIdVariant = 0x80;               // ItemStackNetIdVariant (0x18 bytes)
inline constexpr std::size_t ItemStackRequestTransfer_size = 0x68;
inline constexpr std::ptrdiff_t ItemStackRequestTransfer_src = 0x18;         // ItemStackRequestSlotInfo (0x28 bytes)
inline constexpr std::ptrdiff_t ItemStackRequestTransfer_dst = 0x40;
inline constexpr uint8_t ContainerType_Armor = 18;
// AttributesComponent (BaseAttributeMap as a flat map): vector<uint32> ids at +0, vector of
// AttributeInstance (0x88 bytes) at +0x18. AttributeInstance: +0x08 const Attribute*, floats
// default {min, max, value} at +0x68, current {min, max, value} at +0x74. Attribute: +0x08
// HashedString {u64 hash, std::string name}.
inline constexpr std::ptrdiff_t Attributes_instances = 0x18;
// MobEffectsComponent: vector<MobEffectInstance> indexed by effect id (id 0 =
// no effect). MobEffectInstance on 26.71: 0xA8 bytes (was 0x90); +0 u32 id,
// +4 int duration (ticks), +0x20 int amplifier (measured live: haste amp 1
// reads 01 00 00 00 there, amp 5 reads 05 00 00 00).
inline constexpr std::size_t MobEffectInstance_size = 0xA8;
inline constexpr std::ptrdiff_t MobEffectInstance_duration = 0x04;
inline constexpr std::ptrdiff_t MobEffectInstance_amplifier = 0x20;
inline constexpr std::size_t AttributeInstance_size = 0x88;
inline constexpr std::ptrdiff_t AttributeInstance_attribute = 0x08;
inline constexpr std::ptrdiff_t AttributeInstance_current = 0x74;
inline constexpr std::ptrdiff_t Attribute_name = 0x10;
inline constexpr uint8_t ContainerEnumName_Hotbar = 28;                      // network values
inline constexpr uint8_t ContainerEnumName_Inventory = 29;

inline constexpr std::size_t BlockSource_vt_getBlockLayer = 1;  // getBlock(BlockPos const&, uint32 layer)
inline constexpr std::size_t BlockSource_vt_getBlock = 2;       // getBlock(BlockPos const&)
inline constexpr std::size_t BlockSource_vt_getBlockEntity = 3;  // BlockActor* getBlockEntity(BlockPos const&), null without one
// ShulkerBoxBlockActor: the side the lid opens to (FacingID: 0 down 1 up 2 north 3 south 4 west
// 5 east). Found in 26.65 by comparing boxes that only have one free side (#bactor).
inline constexpr std::ptrdiff_t ShulkerBoxBlockActor_facing = 0x380;
inline constexpr std::size_t BlockSource_vt_hasChunksAt = 0x10;  // hasChunksAt(BlockPos const&, int radius, bool)
inline constexpr std::ptrdiff_t BlockSource_maxHeight = 0x38;   // int16
inline constexpr std::ptrdiff_t BlockSource_minHeight = 0x3A;   // int16

inline constexpr std::ptrdiff_t Block_legacy = 0x68;
inline constexpr std::ptrdiff_t Block_serializationId = 0xF8;  // CompoundTag {name, states, version}
inline constexpr std::ptrdiff_t BlockLegacy_namespacedId = 0xE8;  // HashedString

inline constexpr std::ptrdiff_t Item_namespacedId = 0x128;  // HashedString

inline constexpr std::ptrdiff_t Dimension_name = 0x20;
inline constexpr std::ptrdiff_t Dimension_blockSource = 0xF0;  // BlockSource* member (26.70)

inline constexpr std::ptrdiff_t Level_levelData = 0x90;      // std::shared_ptr<LevelData>
inline constexpr std::ptrdiff_t LevelData_levelName = 0x2B0;  // std::string
// 26.70: +0x260. 26.71: +0x258. Resolved at runtime by matching save folders.
inline constexpr std::ptrdiff_t Level_levelId = 0x260;  // fallback

// std::vector<Actor*> Level::getRuntimeActorList() const (returned by hidden pointer)
inline constexpr std::size_t Level_vt_getRuntimeActorList = 0x145;
// HitResult* (what the crosshair points at), returned by Level vtable 0x14F getHitResult.
// 26.70 stores it at +0x1F0, 26.71 at +0x1E8: decode the member offset from the getter.
inline constexpr std::size_t Level_vt_getHitResult = 0x14F;
inline constexpr std::ptrdiff_t Level_hitResult = 0x1F0;  // fallback

inline constexpr std::ptrdiff_t ItemActor_stack = 0x3D8;  // ItemStack of a dropped item entity

inline constexpr uint32_t ActorType_Player = 319;
inline constexpr uint32_t ActorType_ItemEntity = 64;

}  // namespace offsets

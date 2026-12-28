#include "sdk/Recipes.h"
#include "sdk/Containers.h"

#include "core/GameVersion.h"
#include "memory/Signatures.h"
#include "core/Log.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <utility>
#include <atomic>
#include <functional>
#include <memory>
#include <unordered_map>
#include <unordered_set>
namespace sdk {
namespace {
using Models=std::unordered_map<std::string,std::shared_ptr<void>>;
using Controllers=std::unordered_map<const void*,std::function<void(void*)>>;
thread_local std::vector<int>* captured=nullptr;
struct CaptureScope {
    explicit CaptureScope(std::vector<int>& requests) { captured = &requests; }
    ~CaptureScope() { captured = nullptr; }
};
const Models* containerModels(LocalPlayer& player) {
    const auto* manager = static_cast<const uint8_t*>(player.containerManager());
    if (!mem::isReadable(manager, 0xC8 + sizeof(Models))) return nullptr;
    const auto* models = reinterpret_cast<const Models*>(manager + 0xC8);
    return models->size() <= 128 ? models : nullptr;
}
void* controller(LocalPlayer& player) {
    auto* manager=player.containerManager(); if (!mem::isReadable(manager,0x108)) return nullptr;
    auto* callbacks=reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager)+0x60);
    if (callbacks->size()>32) return nullptr;
    const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& [pointer,callback]:*callbacks) {
        if (mem::isReadable(pointer,0x200) && reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer))==base+gameversion::profile().craftingTable &&
            reinterpret_cast<uintptr_t>(mem::vtable(pointer)[16])==base+gameversion::profile().craft) return const_cast<void*>(pointer);
    }
    return nullptr;
}
struct Slot { std::string collection; int index; };
struct AutoPlace { std::string collection; bool stop=false; };
static_assert(sizeof(Slot)==40 && sizeof(AutoPlace)==40);
const ItemStack* takeableStack(const void* control, const Slot& slot) {
    // The controller returns an ItemInstance containing the ItemStackBase.
    const auto* stack = &mem::callVirtual<const ItemStack&, const Slot&>(control, 8, slot);
    return mem::isReadable(stack, 0x80) ? stack : nullptr;
}
struct NativeResults {
    uint8_t* first=nullptr; uint8_t* last=nullptr; uint8_t* capacity=nullptr;
    ~NativeResults() {
        if (!first) return;
        const auto allocated=capacity-first;
        if (allocated<0 || allocated>64*1024 || last<first || last>capacity || (last-first)%40) return;
        for (auto* p=first;p<last;p+=40) {
            auto cap=mem::member<size_t>(p,24);
            if (cap>=16 && cap<4095) gameFree(mem::member<void*>(p,0));
        }
        // MSVC std::allocator overallocates and stores its raw allocation before
        // aligned vectors of at least 4096 bytes.
        gameFree(allocated>=4096 ? mem::member<void*>(first,-8) : first);
    }
};
void* repairController(LocalPlayer& player, bool& anvil) {
    auto* manager = player.containerManager(); if (!mem::isReadable(manager, 0x108)) return nullptr;
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return nullptr;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& [pointer, callback] : *callbacks) {
        if (!mem::isReadable(pointer, 0x208)) continue;
        const auto vt = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer));
        anvil = vt == base + gameversion::profile().anvilTable;
        if (!anvil && vt != base + gameversion::profile().grindstoneTable) continue;
        if (reinterpret_cast<uintptr_t>(mem::vtable(pointer)[8]) != base + (anvil ? gameversion::profile().anvilPreview : gameversion::profile().grindstonePreview) ||
            reinterpret_cast<uintptr_t>(mem::vtable(pointer)[15]) != base + (anvil ? gameversion::profile().anvilTake : gameversion::profile().grindstoneTake)) return nullptr;
        return const_cast<void*>(pointer);
    }
    return nullptr;
}
}
WorkstationPreview workstationPreview(LocalPlayer& player) {
    bool anvil = false; auto* control = repairController(player, anvil); if (!control) return {};
    WorkstationPreview result;
    result.method = anvil ? "anvil" : "grindstone";
    result.collection = anvil ? "anvil_result_items" : "grindstone_result_items";
    Slot slot{result.collection, 0};
    result.output = takeableStack(control, slot);
    if (!result.output) return {};
    result.levels = anvil ? mem::member<int>(control, 0xC8) : 0;
    result.materialCost = anvil ? mem::member<int>(control, 0x1F4) : 1;
    return result;
}
std::vector<int> takeWorkstationOutput(LocalPlayer& player, const WorkstationPreview& expected) {
    std::vector<int> ids; bool anvil = false;
    auto* control = repairController(player, anvil); if (!control || captured) return ids;
    const auto current = workstationPreview(player);
    if (!current.output || current.output->empty() || current.method != expected.method || current.levels != expected.levels ||
        current.materialCost != expected.materialCost || current.levels < 0) return ids;
    Slot slot{current.collection, 0};
    const std::vector<AutoPlace> destinations{{"hotbar_items", false}, {"inventory_items", false}};
    NativeResults results;
    CaptureScope scope(ids);
    // Workstation vt15 owns create-item, consume-input and XP requests. A raw
    // transfer from the result preview would omit those operations.
    mem::callVirtual<int, const Slot&, int, const std::vector<AutoPlace>&, NativeResults&>(control, 15, slot, 1, destinations, results);
    return ids;
}
void* enchantingController(LocalPlayer& player) {
    auto* manager = player.containerManager(); if (!mem::isReadable(manager, 0x108)) return nullptr;
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return nullptr;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& [pointer, callback] : *callbacks) {
        if (mem::isReadable(pointer, 0x200) &&
            reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer)) == base + gameversion::profile().enchantTable)
            return const_cast<void*>(pointer);
    }
    return nullptr;
}
std::vector<int> enchantAtTable(LocalPlayer& player, int option) {
    std::vector<int> ids;
    if (option < 0 || option > 2 || captured) return ids;
    auto* control = enchantingController(player); if (!control) return ids;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    // The model's option list is recomputed by the game when the input slot
    // changes through the UI; a raw transfer bypasses that path, so refresh
    // it here while it is still empty.
    const auto* model = mem::member<const void*>(control, 0xB8);
    const auto countOptions = [&] {
        if (!mem::isReadable(model, 0x1A8)) return -1;
        const auto* begin = mem::member<const uint8_t*>(model, 0x198);
        const auto* end = mem::member<const uint8_t*>(model, 0x1A0);
        if (!begin && !end) return 0;
        return (begin && end && end >= begin) ? static_cast<int>((end - begin) / 128) : -1;
    };
    if (countOptions() == 0) {
        // Fallback only: the normal flow holds the recalculation guards (see
        // setEnchantOptionsHold) so the server-provided list survives until
        // enchantResult below. A locally recomputed list is refused by the
        // server (FailedToEnchant), so do not flip recalc branches here.
        struct RefreshHolder { void* pad; void* controller; };
        RefreshHolder holder{nullptr, control};
        reinterpret_cast<void(*)(void*, void*)>(base + gameversion::profile().enchantRefresh)(&holder, const_cast<void*>(model));
    }
    CaptureScope scope(ids);
    // EnchantingContainerManagerController::enchantResult(int): builds the
    // whole craft/consume/place request for one option from the model's
    // computed options; a raw transfer cannot do this.
    reinterpret_cast<void(*)(void*, int)>(base + gameversion::profile().enchantResult)(control, option);
    return ids;
}
std::vector<int> enchantTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                   const std::string& dstCollection, int dstIndex, int count) {
    std::vector<int> ids;
    if (captured || count < 1) return ids;
    auto* control = enchantingController(player); if (!control) return ids;
    // SelectedSlotInfo { SlotData const& slot; int progressiveTake; }
    Slot source{srcCollection, srcIndex};
    Slot dst{dstCollection, dstIndex};
    struct SelectedSlotInfo { const Slot* slot; int progressiveTake; int padding; };
    SelectedSlotInfo selected{&source, count, 0};
    CaptureScope scope(ids);
    // EnchantingContainerManagerController::handlePlaceAll override (vtable
    // slot 11 on 26.71): routes the enchanting-input collection through the
    // special place path, everything else through the base implementation.
    mem::callVirtual<bool, const SelectedSlotInfo&, const Slot&>(control, 11, selected, dst);
    return ids;
}

// Trade2 controller identification and entry points (26.71): the controller
// vtable (0x105F6410) and the non-virtual helpers getRecipeByTierIndex
// (0x7E62E90), selectTrade (0x7E63480) and performAutoTrade (0x7E67680) were
// measured live/in the dump; every entry point revalidates the vtable.
void* trade2Controller(LocalPlayer& player) {
    auto* manager = player.containerManager(); if (!mem::isReadable(manager, 0x108)) return nullptr;
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return nullptr;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& [pointer, callback] : *callbacks) {
        if (mem::isReadable(pointer, 0x200) &&
            reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer)) == base + 0x105F6410)
            return const_cast<void*>(pointer);
    }
    return nullptr;
}
namespace {
std::string tradeRecipeItemName(const uint8_t* instance, int& count) {
    count = 0;
    if (!instance || !mem::isReadable(instance, 0x23)) return {};
    const auto* stack = reinterpret_cast<const ItemStack*>(instance);
    const auto* item = stack->item();
    if (!item) return {};
    const auto& name = item->name();
    if (name.empty() || name.size() > 128 || !mem::isReadable(name.data(), name.size())) return {};
    count = stack->count();
    return name;
}
}  // namespace

bool findTradeOffer(LocalPlayer& player, const std::string& giveItem, TradeOfferInfo& out) {
    auto* control = trade2Controller(player); if (!control) return false;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    using GetRecipe = const void*(*)(void*, int, int);
    const auto getRecipe = reinterpret_cast<GetRecipe>(base + 0x7E62E90);
    for (int tier = 0; tier < 5; ++tier) {
        for (int index = 0; index < 16; ++index) {
            const auto* recipe = static_cast<const uint8_t*>(getRecipe(control, tier, index));
            if (!recipe || !mem::isReadable(recipe, 0x190)) continue;
            TradeOfferInfo info;
            info.tier = tier; info.index = index;
            info.buyA = tradeRecipeItemName(recipe, info.buyACount);
            info.buyB = tradeRecipeItemName(recipe + 0x80, info.buyBCount);
            info.sell = tradeRecipeItemName(recipe + 0x100, info.sellCount);
            if (info.buyA == giveItem && info.buyB.empty()) {
                out = std::move(info);
                return true;
            }
        }
    }
    return false;
}

bool selectTradeOffer(LocalPlayer& player, int tier, int index) {
    auto* control = trade2Controller(player); if (!control) return false;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* model = mem::member<const void*>(control, 0xB8);
    if (!model || !mem::isReadable(model, 0x1AC)) return false;
    using GetRecipe = const void*(*)(void*, int, int);
    const auto getRecipe = reinterpret_cast<GetRecipe>(base + 0x7E62E90);
    // The flat selected-trade index lives at model+0x1A8 (compared against
    // the computed flat position by the query at 0x7E63480). Count recipes
    // tier-major until the target to get that flat index.
    int flat = 0;
    const void* target = nullptr;
    for (int t = 0; t < 5 && !target; ++t) {
        for (int i = 0; i < 16; ++i) {
            const void* recipe = getRecipe(control, t, i);
            if (!recipe || !mem::isReadable(recipe, 0x190)) continue;
            if (t == tier && i == index) { target = recipe; break; }
            ++flat;
        }
    }
    if (!target) return false;
    mem::member<int>(model, 0x1A8) = flat;
    // Build the result preview for the newly selected recipe.
    using CreateResult = bool(*)(void*, const void*);
    reinterpret_cast<CreateResult>(base + 0x7E659C0)(control, target);
    return true;
}

std::vector<int> tradeTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                 const std::string& dstCollection, int dstIndex, int count) {
    std::vector<int> ids;
    if (captured || count < 1) return ids;
    auto* control = trade2Controller(player); if (!control) return ids;
    Slot source{srcCollection, srcIndex};
    Slot dst{dstCollection, dstIndex};
    struct SelectedSlotInfo { const Slot* slot; int progressiveTake; int padding; };
    SelectedSlotInfo selected{&source, count, 0};
    CaptureScope scope(ids);
    // Trade2ContainerManagerController::handlePlaceAll (vtable slot 11).
    mem::callVirtual<bool, const SelectedSlotInfo&, const Slot&>(control, 11, selected, dst);
    return ids;
}

bool tradeCreateResult(LocalPlayer& player, const ItemStack& item) {
    auto* control = trade2Controller(player); if (!control) return false;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    using CreateResult = bool(*)(void*, const void*, bool, bool);
    return reinterpret_cast<CreateResult>(base + 0x7E67280)(control, &item, true, true);
}

std::vector<int> performTrade(LocalPlayer& player, int tier, int index) {
    std::vector<int> ids;
    if (captured) return ids;
    auto* control = trade2Controller(player); if (!control) return ids;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    using PerformAutoTrade = void(*)(void*, int, int, void*);
    uint8_t out[24] = {};
    CaptureScope scope(ids);
    reinterpret_cast<PerformAutoTrade>(base + 0x7E67680)(control, tier, index, out);
    return ids;
}

int enchantOptionCount(LocalPlayer& player) {
    auto* control = enchantingController(player); if (!control) return -1;
    const auto* model = mem::member<const void*>(control, 0xB8);
    if (!mem::isReadable(model, 0x1A8)) return -1;
    const auto* begin = mem::member<const uint8_t*>(model, 0x198);
    const auto* end = mem::member<const uint8_t*>(model, 0x1A0);
    if (!begin && !end) return 0;
    if (!begin || !end || end < begin || (end - begin) % 128) return -1;
    return static_cast<int>((end - begin) / 128);
}

namespace {
bool __fastcall enchantAuthStub(void*) { return false; }

std::atomic<bool> g_enchantPreserve{false};

bool patchVtableSlot20(void** vt, void* fn) {
    DWORD oldProtection = 0;
    if (!VirtualProtect(&vt[20], sizeof(void*), PAGE_READWRITE, &oldProtection)) return false;
    vt[20] = fn;
    DWORD ignored = 0;
    VirtualProtect(&vt[20], sizeof(void*), oldProtection, &ignored);
    return true;
}
}  // namespace

bool setEnchantOptionsHold(LocalPlayer&, bool hold) {
    g_enchantPreserve.store(hold, std::memory_order_release);
    return true;
}

bool enchantOptionsPreserve() { return g_enchantPreserve.load(std::memory_order_acquire); }

EnchantRecalcGuard::EnchantRecalcGuard(const void* model) {
    if (!model || !mem::isReadable(model, 0x31)) return;
    const auto* playerObj = mem::member<const void*>(model, 0x30);
    if (!playerObj || !mem::isReadable(playerObj, 0x208)) return;
    const auto* gateObj = mem::member<const void*>(playerObj, 0x200);
    if (!gateObj || !mem::isReadable(gateObj, 0x239) || !mem::isReadable(model, sizeof(void*))) return;
    void** vt = mem::vtable(model);
    if (!vt || !mem::isReadable(vt, 21 * sizeof(void*))) return;
    // 26.71 measured: model vtable slot 20 is the recalculation guard that
    // forwards to ItemStackNetManager::isEnabled (RVA 0x7E74520). The guard
    // bytes must only be flipped for the duration of the recalculateOptions
    // call itself: holding the gate byte at 0 across ticks crashes the game
    // in an unrelated tick path, and holding the net-manager byte breaks
    // request handling. Verify the original target before patching.
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (reinterpret_cast<uintptr_t>(vt[20]) != base + 0x7E74520) return;
    gate = reinterpret_cast<uint8_t*>(const_cast<uint8_t*>(static_cast<const uint8_t*>(gateObj)) + 0x238);
    gateSaved = *gate;
    *gate = 0;
    this->vt = vt;
    origSlot20 = vt[20];
    if (!patchVtableSlot20(vt, reinterpret_cast<void*>(&enchantAuthStub))) {
        *gate = gateSaved;
        gate = nullptr;
        this->vt = nullptr;
        origSlot20 = nullptr;
        return;
    }
    active = true;
}

EnchantRecalcGuard::~EnchantRecalcGuard() {
    if (!active) return;
    if (vt && origSlot20) patchVtableSlot20(vt, origSlot20);
    if (gate) *gate = gateSaved;
}

std::vector<RecipeChoice> visibleRecipes(LocalPlayer& player,std::string_view item) {
    std::vector<RecipeChoice> result;
    std::unordered_set<std::string> seen;
    const auto* models = containerModels(player);
    if (!models || !controller(player)) return result;
    for (const auto& [name,model]:*models) {
        if (!name.starts_with("recipe_") || !mem::isReadable(model.get(),0x110)) continue;
        int size=mem::callVirtual<int>(model.get(),4); if (size<0 || size>4096) continue;
        for (int i=0;i<size;++i) {
            // Filtered recipe models use ItemInstance (vt11 forwards to vt10),
            // not ItemStack (vt8 returns the static empty stack).
            const auto& base=mem::callVirtual<const ItemStack&,int>(model.get(),11,i);
            if (base.empty()) continue;
            const auto& output=base.item()->name();
            if ((!item.empty() && output!=item) || !seen.insert(output).second) continue;
            result.push_back({name,output,i,base.count()});
            if (result.size()>=2048 || (!item.empty() && !result.empty())) return result;
        }
    }
    return result;
}
namespace {
constexpr std::ptrdiff_t kRecipeSelectionFlag = 0x13B7;
constexpr int kInventorySize = 36;
constexpr int kHotbarSize = 9;
constexpr std::string_view kNoCraftSpace = "Free inventory space before crafting";
const Slot kCraftOutput{"crafting_output_items", 0};
const Slot kCursor{"cursor_items", 0};
const std::string kCraftInput = "crafting_input_items";

const void* collectionModel(const Models& models, const std::string& name) {
    const auto found = models.find(name);
    if (found == models.end() || !mem::isReadable(found->second.get(), 0x110)) return nullptr;
    return found->second.get();
}

const ItemStack* modelStack(const void* model, int index) {
    const auto* stack = &mem::callVirtual<const ItemStack&, int>(model, 8, index);
    return mem::isReadable(stack, 0x23) ? stack : nullptr;
}

const ItemStack* craftSlot(const Models& models, const Slot& slot) {
    const auto* model = collectionModel(models, slot.collection);
    if (!model || mem::callVirtual<int>(model, 4) != 1) return nullptr;
    return modelStack(model, slot.index);
}

bool matchesItem(const ItemStack* stack, std::string_view item) {
    return stack && !stack->empty() && stack->item()->name() == item;
}

int craftDestination(const Inventory& inventory, const ItemStack& output) {
    int empty = -1;
    for (int i = 0; i < kInventorySize; ++i) {
        const auto* stack = inventory.getItem(i);
        if (!stack) continue;
        if (stack->empty()) {
            if (empty < 0) empty = i;
        } else if (stack->mergeCompatible(output) && stack->count() + output.count() <= stack->maxStackSize()) {
            return i;
        }
    }
    return empty;
}

bool hasCraftSpace(const Inventory& inventory, std::string_view item) {
    for (int i = 0; i < kInventorySize; ++i) {
        const auto* stack = inventory.getItem(i);
        if (stack && (stack->empty() || (matchesItem(stack, item) && !stack->itemData() &&
                                        stack->count() < stack->maxStackSize()))) return true;
    }
    return false;
}

bool canReturnCraftGrid(const Models& models, const Inventory& inventory) {
    const auto* grid = collectionModel(models, kCraftInput);
    if (!grid) return false;
    const int size = mem::callVirtual<int>(grid, 4);
    if (size != 4 && size != 9) return false;

    struct Capacity { const ItemStack* stack = nullptr; int remaining = 0; };
    std::array<Capacity, kInventorySize> slots{};
    for (int i = 0; i < kInventorySize; ++i) {
        const auto* stack = inventory.getItem(i);
        if (stack) slots[i] = {stack, stack->empty() ? 64 : stack->maxStackSize() - stack->count()};
    }
    for (int i = 0; i < size; ++i) {
        const auto* ingredient = modelStack(grid, i);
        if (!ingredient) return false;
        if (ingredient->empty()) continue;
        int remaining = ingredient->count();
        for (auto& slot : slots) {
            if (slot.remaining <= 0 || !slot.stack->mergeCompatible(*ingredient)) continue;
            const int stored = std::min(remaining, slot.remaining);
            slot.remaining -= stored;
            remaining -= stored;
            if (!remaining) break;
        }
        if (!remaining) continue;
        const auto empty = std::ranges::find_if(slots, [](const Capacity& slot) {
            return slot.stack && slot.stack->empty();
        });
        if (empty == slots.end() || remaining > ingredient->maxStackSize()) return false;
        *empty = {ingredient, ingredient->maxStackSize() - remaining};
    }
    return true;
}

void* craftingScreenController(void* manager) {
    if (!manager || !mem::isReadable(manager, sizeof(void*))) return nullptr;
    auto* client = ClientInstance::get();
    auto* stack = client ? mem::member<void*>(client, offsets::ClientInstance_sceneStack) : nullptr;
    if (!mem::isReadable(stack, 0x90)) return nullptr;

    const auto isScreenController = [manager](const void* control) {
        return control && mem::isReadable(control, 0x12E0 + sizeof(void*)) &&
               mem::member<void*>(control, 0x12E0) == manager &&
               mem::isReadable(control, kRecipeSelectionFlag + 1);
    };

    struct Layout {
        std::ptrdiff_t vector = 0x20, elementScene = 8, sceneView = 0x40, viewController = 0x40;
        std::size_t stride = 32;
        bool valid = false;
    };
    static Layout cached;

    const auto probe = [&stack, &isScreenController](const Layout& layout) -> void* {
        const auto begin = mem::member<uintptr_t>(stack, layout.vector);
        const auto end = mem::member<uintptr_t>(stack, layout.vector + sizeof(void*));
        if (!begin || end <= begin) return nullptr;
        const auto bytes = end - begin;
        if (bytes % layout.stride || bytes > layout.stride * 32 ||
            !mem::isReadable(reinterpret_cast<const void*>(begin), bytes)) return nullptr;
        for (auto element = end; element != begin;) {
            element -= layout.stride;
            const auto* entry = reinterpret_cast<const void*>(element);
            auto* scene = mem::member<void*>(entry, layout.elementScene);
            struct Scene { const void* object; std::ptrdiff_t viewOffset; };
            const Scene candidates[] = {{entry, layout.elementScene}, {scene, layout.sceneView}};
            for (const auto& [object, viewOffset] : candidates) {
                if (!object || !isScreenController(object)) continue;
                if (viewOffset == layout.elementScene && object == entry) continue;
                return const_cast<void*>(object);
            }
            if (!mem::isReadable(scene, layout.sceneView + sizeof(void*))) continue;
            auto* view = mem::member<void*>(scene, layout.sceneView);
            if (isScreenController(view)) return view;
            if (!mem::isReadable(view, layout.viewController + sizeof(void*))) continue;
            auto* control = mem::member<void*>(view, layout.viewController);
            if (isScreenController(control)) return control;
        }
        return nullptr;
    };

    if (cached.valid) {
        if (auto* found = probe(cached)) return found;
        cached.valid = false;
    }

    // 26.71 kept the SceneStack vector (begin/end at +0x20/+0x28, 32-byte
    // entries, scene at +8), but the scene->view and view->controller
    // offsets moved. Walk the actual pointers stored in those objects and
    // validate each candidate strictly: the crafting screen controller is
    // the object that references this container manager at +0x12E0.
    static constexpr std::ptrdiff_t vectorOffsets[] = {0x20, 0x28, 0x18, 0x30, 0x10, 0x38, 0x40};
    static constexpr std::size_t strides[] = {32, 40, 24, 16, 48, 56, 64, 8};
    static constexpr std::ptrdiff_t elementScenes[] = {8, 0, 16, 24};
    static constexpr std::ptrdiff_t sceneViews[] = {0x40, 0x48, 0x50, 0x58, 0x38, 0x30, 0x28, 0x20, 0x18, 0x10, 0x08, 0x00};
    static constexpr std::ptrdiff_t viewControllers[] = {0x40, 0x48, 0x50, 0x58, 0x38, 0x30, 0x28, 0x20, 0x18, 0x10, 0x08, 0x00};

    for (const auto vector : vectorOffsets) {
        if (!mem::isReadable(static_cast<const uint8_t*>(stack) + vector, 2 * sizeof(void*))) continue;
        const auto begin = mem::member<uintptr_t>(stack, vector);
        const auto end = mem::member<uintptr_t>(stack, vector + sizeof(void*));
        if (!begin || end <= begin) continue;
        const auto bytes = end - begin;
        if (bytes > 32 * 64 || !mem::isReadable(reinterpret_cast<const void*>(begin), bytes)) continue;
        for (const auto stride : strides) {
            if (bytes % stride || bytes / stride > 32) continue;
            for (const auto elementScene : elementScenes) {
                if (elementScene + sizeof(void*) > static_cast<std::ptrdiff_t>(stride)) continue;
                Layout layout{vector, elementScene, 0x40, 0x40, stride, true};
                for (auto element = end; element != begin;) {
                    element -= stride;
                    const auto* entry = reinterpret_cast<const void*>(element);
                    auto* scene = mem::member<void*>(entry, elementScene);
                    if (isScreenController(entry)) { cached = layout; return const_cast<void*>(entry); }
                    if (isScreenController(scene)) { cached = layout; return scene; }
                    if (!mem::isReadable(scene, 0x60)) continue;
                    for (const auto sceneView : sceneViews) {
                        auto* view = mem::member<void*>(scene, sceneView);
                        if (isScreenController(view)) { layout.sceneView = sceneView; cached = layout; return view; }
                        if (!mem::isReadable(view, 0x60)) continue;
                        if (isScreenController(view)) return view;
                        for (const auto viewController : viewControllers) {
                            auto* control = mem::member<void*>(view, viewController);
                            if (!isScreenController(control)) continue;
                            layout.sceneView = sceneView;
                            layout.viewController = viewController;
                            cached = layout;
                            static bool logged = false;
                            if (!logged) {
                                logged = true;
                                logger::debug("recipe screen layout: vector=0x{:X} stride={} elementScene=0x{:X} sceneView=0x{:X} viewController=0x{:X}",
                                              vector, stride, elementScene, sceneView, viewController);
                            }
                            return control;
                        }
                    }
                }
            }
        }
    }
    return nullptr;
}

CraftDispatch craftTap(void* control, const Slot& target, const Slot& source, std::string_view error) {
    CraftDispatch result;
    CaptureScope capture(result.requests);
    mem::callVirtual<bool, const Slot&, const Slot&>(control, 10, target, source);
    if (result.requests.empty()) result.error = error;
    return result;
}
}

// Stonecutter controller: selected by vtable from the manager callback map
// (0x105F80E0 on 26.71, measured live; vt11 handlePlaceAll 0x7E97F40).
void* stonecutterController(LocalPlayer& player) {
    auto* manager = player.containerManager();
    if (!manager || !mem::isReadable(manager, 0x108)) return nullptr;
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return nullptr;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& [pointer, callback] : *callbacks) {
        if (!mem::isReadable(pointer, 0x200)) continue;
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer)) != base + 0x105F80E0) continue;
        if (reinterpret_cast<uintptr_t>(mem::vtable(pointer)[11]) != base + 0x7E97F40) return nullptr;
        return const_cast<void*>(pointer);
    }
    return nullptr;
}

std::vector<int> stonecutterTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                       const std::string& dstCollection, int dstIndex, int count) {
    std::vector<int> ids;
    if (captured || count < 1) return ids;
    auto* control = stonecutterController(player);
    if (!control) return ids;
    Slot source{srcCollection, srcIndex};
    Slot dst{dstCollection, dstIndex};
    struct SelectedSlotInfo { const Slot* slot; int progressiveTake; int padding; };
    SelectedSlotInfo selected{&source, count, 0};
    CaptureScope scope(ids);
    mem::callVirtual<bool, const SelectedSlotInfo&, const Slot&>(control, 11, selected, dst);
    return ids;
}

// Recipe selection goes through the model vtable slot 11 (measured live:
// model vtable 0x105F8FA0, slot 11 at 0x7EB3D40 stores the index at
// model+0x1A0 when called with (index, true)). The recipe list order is not
// mapped yet, so successive calls trial indices 0..80 in order (the process
// polls the result preview between calls and stops when it matches).
bool selectStonecutterRecipe(LocalPlayer& player, const std::string& outputItem) {
    auto* control = stonecutterController(player);
    if (!control) return false;
    const auto* model = mem::member<const void*>(control, 0xB8);
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!mem::isReadable(model, 8)) return false;
    if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(model)) != base + 0x105F8FA0) return false;
    if (reinterpret_cast<uintptr_t>(mem::vtable(model)[11]) != base + 0x7EB3D40) return false;
    static std::string lastOutput;
    static int nextIndex = 0;
    if (outputItem != lastOutput) {
        lastOutput = outputItem;
        nextIndex = 0;
    }
    const int index = nextIndex;
    nextIndex = nextIndex >= 80 ? 0 : nextIndex + 1;
    mem::callVirtual<void, int, bool>(const_cast<void*>(model), 11, index, true);
    logger::debug("stonecutter select trial index {} for {}", index, outputItem);
    return true;
}

const ItemStack* stonecutterPreviewStack(LocalPlayer& player) {
    auto* control = stonecutterController(player);
    if (!control || !mem::isReadable(static_cast<const uint8_t*>(control) + 0x100, 0xA0)) return nullptr;
    return reinterpret_cast<const ItemStack*>(static_cast<const uint8_t*>(control) + 0x100);
}

std::vector<int> stonecutterTake(LocalPlayer& player, const std::string& dstCollection, int dstIndex) {
    std::vector<int> ids;
    if (captured) return ids;
    auto* control = stonecutterController(player);
    logger::debug("stonecutterTake: control {} dst {}:{}", control, dstCollection, dstIndex);
    if (!control) return ids;
    Slot dst{dstCollection, dstIndex};
    Slot src{"stonecutter_result_items", 0};
    CaptureScope scope(ids);
    const bool handled = mem::callVirtual<bool, const Slot&, const Slot&>(control, 10, dst, src);
    logger::debug("stonecutterTake: handleTakeAll -> {} captured {}", handled, ids.size());
    return ids;
}

// Loom controller: identified live by dumping the manager callback map
// vtables on first use (vt11 handlePlaceAll is then validated before calls).
void* loomController(LocalPlayer& player) {
    auto* manager = player.containerManager();
    if (!manager || !mem::isReadable(manager, 0x108)) return nullptr;
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return nullptr;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    // Pinned from the live diag dump with the loom screen open (single
    // candidate in the callback map; deposits confirmed by server receipts).
    static constexpr std::uintptr_t loomVt = 0x105F5A30, loomVt11 = 0x7E2FE30;
    for (const auto& [pointer, callback] : *callbacks) {
        if (!mem::isReadable(pointer, 0x200)) continue;
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer)) != base + loomVt) continue;
        if (loomVt11 && reinterpret_cast<uintptr_t>(mem::vtable(pointer)[11]) != base + loomVt11) return nullptr;
        return const_cast<void*>(pointer);
    }
    return nullptr;
}

std::vector<int> loomTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                const std::string& dstCollection, int dstIndex, int count) {
    std::vector<int> ids;
    if (captured || count < 1) return ids;
    auto* control = loomController(player);
    logger::debug("loomTapDeposit: control {} src {}:{} dst {}:{}", control, srcCollection, srcIndex, dstCollection, dstIndex);
    if (!control) return ids;
    Slot source{srcCollection, srcIndex};
    Slot dst{dstCollection, dstIndex};
    struct SelectedSlotInfo { const Slot* slot; int progressiveTake; int padding; };
    SelectedSlotInfo selected{&source, count, 0};
    CaptureScope scope(ids);
    const bool handled = mem::callVirtual<bool, const SelectedSlotInfo&, const Slot&>(control, 11, selected, dst);
    logger::debug("loomTapDeposit: handlePlaceAll -> {} captured {}", handled, ids.size());
    return ids;
}

void loomDump(LocalPlayer& player, const std::string& tag) {
    const std::string pfx = "loomdump" + (tag.empty() ? std::string{} : "<" + tag + ">");
    auto* control = loomController(player);
    logger::info("{} control {}", pfx, control);
    if (!control) return;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto vtText = [&](const void* obj, int count) {
        std::string out;
        if (!mem::isReadable(obj, 8)) return out;
        const auto* vt = mem::vtable(obj);
        if (!mem::isReadable(vt, count * 8)) return out;
        for (int i = 0; i < count; ++i) {
            const auto fn = reinterpret_cast<uintptr_t>(vt[i]);
            out += std::format(" {}:{:+x}", i, static_cast<int64_t>(fn - base));
        }
        return out;
    };
    logger::info("{} control vt{}", pfx, vtText(control, 48));
    if (mem::isReadable(control, 0x2C0)) {
        const auto* cb = static_cast<const uint8_t*>(control);
        for (int off = 0; off < 0x2C0; off += 16) {
            std::string hex;
            for (int i = 0; i < 16; ++i) hex += std::format(" {:02x}", cb[off + i]);
            logger::info("{} control+0x{:03X}:{}", pfx, off, hex);
        }
    }
    if (mem::isReadable(control, 0x2C0)) {
        for (int off = 8; off < 0x2C0; off += 8) {
            const auto* sub = mem::member<const void*>(control, off);
            if (!sub || !mem::isReadable(sub, 8)) continue;
            const auto vt = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(sub));
            if (vt < base || vt >= base + 0x12000000) continue;
            logger::info("{} sub +0x{:X} {} vt+0x{:X} vt11+0x{:X}", pfx, off, sub, vt - base,
                         reinterpret_cast<uintptr_t>(mem::vtable(sub)[11]) - base);
        }
    }
    const auto* model = mem::member<const void*>(control, 0xB8);
    logger::info("{} model {}", pfx, model);
    if (!mem::isReadable(model, 0x400)) return;
    logger::info("{} model vt{}", pfx, vtText(model, 48));
    const auto* bytes = static_cast<const uint8_t*>(model);
    for (int off = 0; off < 0x400; off += 16) {
        std::string hex;
        for (int i = 0; i < 16; ++i) hex += std::format(" {:02x}", bytes[off + i]);
        logger::info("{} model+0x{:03X}:{}", pfx, off, hex);
    }
    // Screen controller via the scene stack (layout: vector +0x20, stride 32,
    // scene at +8, view at +0x40, controller at +0x40); find which screen
    // object references the loom controller.
    {
        auto* client = ClientInstance::get();
        auto* stack = client ? mem::member<void*>(client, offsets::ClientInstance_sceneStack) : nullptr;
        if (mem::isReadable(stack, 0x30)) {
            const auto begin = mem::member<uintptr_t>(stack, 0x20);
            const auto end = mem::member<uintptr_t>(stack, 0x28);
            if (begin && end > begin && (end - begin) % 32 == 0 && end - begin <= 32 * 32 &&
                mem::isReadable(reinterpret_cast<const void*>(begin), end - begin)) {
                for (auto element = end; element != begin;) {
                    element -= 32;
                    const auto* entry = reinterpret_cast<const void*>(element);
                    auto* scene = mem::member<void*>(entry, 8);
                    auto* view = mem::isReadable(scene, 0x48) ? mem::member<void*>(scene, 0x40) : nullptr;
                    auto* sctrl = mem::isReadable(view, 0x48) ? mem::member<void*>(view, 0x40) : nullptr;
                    logger::info("{} screen entry={} scene={} view={} sctrl={}", pfx, entry, scene, view, sctrl);
                    const void* objs[] = {scene, view, sctrl};
                    const char* names[] = {"scene", "view", "sctrl"};
                    for (int oi = 0; oi < 3; ++oi) {
                        const auto* obj = objs[oi];
                        if (!obj || !mem::isReadable(obj, 8)) continue;
                        const auto vt = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(obj));
                        if (vt >= base && vt < base + 0x12000000)
                            logger::info("{} {} vt+0x{:X} entries{}", pfx, names[oi], vt - base, vtText(obj, 64));
                        if (mem::isReadable(obj, 0x1400)) {
                            const auto* q = static_cast<const uint8_t*>(obj);
                            for (int off = 0; off < 0x1400; off += 8)
                                if (mem::member<void*>(obj, off) == control)
                                    logger::info("{} {} references loom control at +0x{:X}", pfx, names[oi], off);
                            (void)q;
                        }
                    }
                }
            }
        }
    }
    // Preview ItemStackBase embedded at controller+0x110 (getTakeableItemStackBase fallback).
    const auto* preview = reinterpret_cast<const ItemStack*>(static_cast<const uint8_t*>(control) + 0x110);
    if (mem::isReadable(preview, 0xA0)) {
        logger::info("{} preview name={} count={} damage={} custom={} empty={}", pfx,
                     preview->item() ? preview->item()->name() : std::string{"<null>"},
                     preview->count(), preview->damage(), preview->customName(), preview->empty());
        const auto* pb = reinterpret_cast<const uint8_t*>(preview);
        for (int off = 0; off < 0xA0; off += 16) {
            std::string hex;
            for (int i = 0; i < 16; ++i) hex += std::format(" {:02x}", pb[off + i]);
            logger::info("{} preview+0x{:03X}:{}", pfx, off, hex);
        }
    }
}

void stationDump(LocalPlayer& player, const std::string& tag) {
    const std::string pfx = "stationdump" + (tag.empty() ? std::string{} : "<" + tag + ">");
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& view : openContainerViews(player))
        logger::info("{} view {} network {} slots {}", pfx, view.name, view.networkName, view.size);
    auto* manager = player.containerManager();
    if (!manager || !mem::isReadable(manager, 0x108)) {
        logger::info("{} no container manager", pfx);
        return;
    }
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) {
        logger::info("{} callbacks too large", pfx);
        return;
    }
    for (const auto& [pointer, callback] : *callbacks) {
        if (!mem::isReadable(pointer, 0x200)) continue;
        const auto vt = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer));
        if (vt < base || vt >= base + 0x12000000) continue;
        logger::info("{} controller {} vt +0x{:X} vt8 +0x{:X} vt10 +0x{:X} vt11 +0x{:X} vt15 +0x{:X} vt30 +0x{:X}",
                     pfx, pointer, vt - base,
                     reinterpret_cast<uintptr_t>(mem::vtable(pointer)[8]) - base,
                     reinterpret_cast<uintptr_t>(mem::vtable(pointer)[10]) - base,
                     reinterpret_cast<uintptr_t>(mem::vtable(pointer)[11]) - base,
                     reinterpret_cast<uintptr_t>(mem::vtable(pointer)[15]) - base,
                     reinterpret_cast<uintptr_t>(mem::vtable(pointer)[30]) - base);
        const auto* model = mem::member<const void*>(pointer, 0xB8);
        if (mem::isReadable(model, 8)) {
            const auto mvt = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(model));
            if (mvt >= base && mvt < base + 0x12000000 && mem::isReadable(model, 8)) {
                std::string entries;
                const auto* mtable = mem::vtable(model);
                if (mem::isReadable(mtable, 24 * 8))
                    for (int i = 0; i < 24; ++i) {
                        const auto fn = reinterpret_cast<uintptr_t>(mtable[i]);
                        entries += std::format(" {}:{:+x}", i, static_cast<int64_t>(fn - base));
                    }
                logger::info("{} model {} vt+0x{:X} entries{}", pfx, model, mvt - base, entries);
            }
        }
        // Preview probe: ItemStackBase candidates embedded in the controller.
        for (const int off : {0xF0, 0x100, 0x110, 0x1A8}) {
            const auto* cand = reinterpret_cast<const ItemStack*>(static_cast<const uint8_t*>(pointer) + off);
            if (!mem::isReadable(cand, 0xA0) || cand->empty()) continue;
            logger::info("{} previewcand +0x{:X} name={} count={} damage={}", pfx, off,
                         cand->item() ? cand->item()->name() : std::string{"<null>"}, cand->count(), cand->damage());
        }
    }
    // Top screen controller via the scene stack (same walk as loomDump).
    {
        auto* client = ClientInstance::get();
        auto* stack = client ? mem::member<void*>(client, offsets::ClientInstance_sceneStack) : nullptr;
        if (mem::isReadable(stack, 0x30)) {
            const auto begin = mem::member<uintptr_t>(stack, 0x20);
            const auto end = mem::member<uintptr_t>(stack, 0x28);
            if (begin && end > begin && (end - begin) % 32 == 0 && end - begin <= 32 * 32 &&
                mem::isReadable(reinterpret_cast<const void*>(begin), end - begin)) {
                const auto* entry = reinterpret_cast<const void*>(end - 32);
                auto* scene = mem::member<void*>(entry, 8);
                auto* view = mem::isReadable(scene, 0x48) ? mem::member<void*>(scene, 0x40) : nullptr;
                auto* sctrl = mem::isReadable(view, 0x48) ? mem::member<void*>(view, 0x40) : nullptr;
                logger::info("{} topscreen sctrl={}", pfx, sctrl);
                if (sctrl && mem::isReadable(sctrl, 8)) {
                    const auto vt = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(sctrl));
                    if (vt >= base && vt < base + 0x12000000 && mem::isReadable(sctrl, 8)) {
                        std::string entries;
                        const auto* stable = mem::vtable(sctrl);
                        if (mem::isReadable(stable, 64 * 8))
                            for (int i = 0; i < 64; ++i) {
                                const auto fn = reinterpret_cast<uintptr_t>(stable[i]);
                                entries += std::format(" {}:{:+x}", i, static_cast<int64_t>(fn - base));
                            }
                        logger::info("{} sctrl vt+0x{:X} entries{}", pfx, vt - base, entries);
                    }
                }
            }
        }
    }
}

bool screenSelectTrial(LocalPlayer& player, const std::string& name, int index) {
    (void)player;
    auto* client = ClientInstance::get();
    auto* stack = client ? mem::member<void*>(client, offsets::ClientInstance_sceneStack) : nullptr;
    if (!mem::isReadable(stack, 0x30)) return false;
    const auto begin = mem::member<uintptr_t>(stack, 0x20);
    const auto end = mem::member<uintptr_t>(stack, 0x28);
    if (!begin || end <= begin || (end - begin) % 32 != 0 || end - begin > 32 * 32 ||
        !mem::isReadable(reinterpret_cast<const void*>(begin), end - begin))
        return false;
    const auto* entry = reinterpret_cast<const void*>(end - 32);
    auto* scene = mem::member<void*>(entry, 8);
    auto* view = mem::isReadable(scene, 0x48) ? mem::member<void*>(scene, 0x40) : nullptr;
    auto* sctrl = mem::isReadable(view, 0x48) ? mem::member<void*>(view, 0x40) : nullptr;
    if (!sctrl || !mem::isReadable(sctrl, 8)) return false;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto vt = reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(sctrl));
    if (vt < base || vt >= base + 0x12000000) return false;
    const auto* stable = mem::vtable(sctrl);
    if (!mem::isReadable(stable, 64 * 8) || !mem::isReadable(sctrl, 0x1400)) return false;
    const auto slot57 = reinterpret_cast<uintptr_t>(stable[57]) - base;
    const auto slot53 = reinterpret_cast<uintptr_t>(stable[53]) - base;
    logger::info("seltest sctrl vt+0x{:X} slot57 +0x{:X} slot53 +0x{:X} name={} index={}", vt - base, slot57, slot53, name, index);
    // Only the loom/cartography screen controllers are known-safe here; the
    // smithing screen controller faults inside slot57/53 with guessed names.
    if (vt - base != 0x1035DA10 && vt - base != 0x10364090) return false;
    // NOTE: calling slots 57+53 with a guessed collection name faults inside
    // the game's selection lookup (bot disabled by the watchdog). Disabled
    // until the loom pattern binding name is identified from the UI files;
    // keep this a dry-run so the dev command can never crash the bot again.
    return false;
}

// Built-in pattern selection: LoomContainerManagerController::setSelectedPattern
// (non-virtual, RVA 0x7E31F70 on 26.71). It bounds-checks the index against
// mFilteredPatterns (controller+0xC8 vector), stores the registry id at
// controller+0xE0, rebuilds the result preview (mResultItemPreview at +0x110,
// mResultPatternNameId at +0x190) and refreshes the result container. The
// loom screen's _updateVisualPatternItem (0x14FE5D0) calls it exactly this
// way (rcx = [sctrl+0x12D0], edx = collection index), so calling it with the
// pinned controller (vtable + vt11 already validated by loomController) and
// the GUI/filtered index reproduces a pattern-button click.
bool selectLoomPattern(LocalPlayer& player, int patternId) {
    if (patternId < 0) return false;
    auto* control = loomController(player);
    logger::debug("selectLoomPattern: control {} pattern {}", control, patternId);
    if (!control) return false;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto fnAddr = base + 0x7E31F70;
    static constexpr uint8_t expected[12] = {0x55, 0x56, 0x57, 0x53, 0x48, 0x81, 0xEC, 0xB8, 0x00, 0x00, 0x00, 0x48};
    if (!mem::isReadable(reinterpret_cast<const void*>(fnAddr), sizeof(expected)) ||
        memcmp(reinterpret_cast<const void*>(fnAddr), expected, sizeof(expected)) != 0) {
        logger::debug("selectLoomPattern: setSelectedPattern prologue mismatch, refusing call");
        return false;
    }
    using Fn = void(__fastcall*)(void*, int);
    reinterpret_cast<Fn>(fnAddr)(control, patternId);
    return true;
}

namespace {
// Smithing controller (vtable 0x105F7FC0 on 26.71), same callback-map search
// as smithingTapDeposit.
void* smithingControllerPtr(LocalPlayer& player) {
    auto* manager = player.containerManager();
    if (!manager || !mem::isReadable(manager, 0x108)) return nullptr;
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return nullptr;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& [pointer, callback] : *callbacks) {
        if (!mem::isReadable(pointer, 0x200)) continue;
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer)) != base + 0x105F7FC0) continue;
        // vt10 handleTakeAll (smithing override at 0x7E94340 on 26.71).
        if (reinterpret_cast<uintptr_t>(mem::vtable(pointer)[10]) != base + 0x7E94340) return nullptr;
        return const_cast<void*>(pointer);
    }
    return nullptr;
}
}  // namespace

const ItemStack* smithPreviewStack(LocalPlayer& player) {
    auto* control = smithingControllerPtr(player);
    if (!control || !mem::isReadable(static_cast<const uint8_t*>(control) + 0xF0, 0xA0)) return nullptr;
    return reinterpret_cast<const ItemStack*>(static_cast<const uint8_t*>(control) + 0xF0);
}

const ItemStack* loomPreviewStack(LocalPlayer& player) {
    auto* control = loomController(player);
    if (!control || !mem::isReadable(static_cast<const uint8_t*>(control) + 0x110, 0xA0)) return nullptr;
    return reinterpret_cast<const ItemStack*>(static_cast<const uint8_t*>(control) + 0x110);
}

std::vector<int> smithTake(LocalPlayer& player, const std::string& dstCollection, int dstIndex) {
    std::vector<int> ids;
    if (captured) return ids;
    auto* control = smithingControllerPtr(player);
    logger::debug("smithTake: control {} dst {}:{}", control, dstCollection, dstIndex);
    if (!control) return ids;
    Slot dst{dstCollection, dstIndex};
    Slot src{"smithing_table_result_items", 0};
    CaptureScope scope(ids);
    const bool handled = mem::callVirtual<bool, const Slot&, const Slot&>(control, 10, dst, src);
    logger::debug("smithTake: handleTakeAll -> {} captured {}", handled, ids.size());
    return ids;
}

namespace {
// Cartography controller (vtable 0x105F5130 on 26.71), vt11 handlePlaceAll
// override at 0x7E1A320, vt10 handleTakeAll at 0x7E1A2D0.
void* cartographyControllerPtr(LocalPlayer& player) {
    auto* manager = player.containerManager();
    if (!manager || !mem::isReadable(manager, 0x108)) return nullptr;
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return nullptr;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    for (const auto& [pointer, callback] : *callbacks) {
        if (!mem::isReadable(pointer, 0x200)) continue;
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer)) != base + 0x105F5130) continue;
        if (reinterpret_cast<uintptr_t>(mem::vtable(pointer)[11]) != base + 0x7E1A320) return nullptr;
        return const_cast<void*>(pointer);
    }
    return nullptr;
}
}  // namespace

std::vector<int> cartoTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                 const std::string& dstCollection, int dstIndex, int count) {
    std::vector<int> ids;
    if (captured || count < 1) return ids;
    auto* control = cartographyControllerPtr(player);
    logger::debug("cartoTapDeposit: control {} src {}:{} dst {}:{}", control, srcCollection, srcIndex, dstCollection, dstIndex);
    if (!control) return ids;
    Slot source{srcCollection, srcIndex};
    Slot dst{dstCollection, dstIndex};
    struct SelectedSlotInfo { const Slot* slot; int progressiveTake; int padding; };
    SelectedSlotInfo selected{&source, count, 0};
    CaptureScope scope(ids);
    const bool handled = mem::callVirtual<bool, const SelectedSlotInfo&, const Slot&>(control, 11, selected, dst);
    logger::debug("cartoTapDeposit: handlePlaceAll -> {} captured {}", handled, ids.size());
    return ids;
}

const ItemStack* cartographyPreviewStack(LocalPlayer& player) {
    auto* control = cartographyControllerPtr(player);
    if (!control || !mem::isReadable(static_cast<const uint8_t*>(control) + 0x1A8, 0xA0)) return nullptr;
    return reinterpret_cast<const ItemStack*>(static_cast<const uint8_t*>(control) + 0x1A8);
}

std::vector<int> cartographyTake(LocalPlayer& player, const std::string& dstCollection, int dstIndex) {
    std::vector<int> ids;
    if (captured) return ids;
    auto* control = cartographyControllerPtr(player);
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    logger::debug("cartographyTake: control {} dst {}:{}", control, dstCollection, dstIndex);
    if (!control) return ids;
    if (reinterpret_cast<uintptr_t>(mem::vtable(control)[10]) != base + 0x7E1A2D0) return ids;
    Slot dst{dstCollection, dstIndex};
    Slot src{"cartography_result_items", 0};
    CaptureScope scope(ids);
    const bool handled = mem::callVirtual<bool, const Slot&, const Slot&>(control, 10, dst, src);
    logger::debug("cartographyTake: handleTakeAll -> {} captured {}", handled, ids.size());
    return ids;
}

std::vector<int> brewTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                const std::string& dstCollection, int dstIndex, int count) {
    std::vector<int> ids;
    if (captured || count < 1) return ids;
    auto* manager = player.containerManager();
    if (!manager || !mem::isReadable(manager, 0x108)) return ids;
    // BrewingStandContainerManagerController (vtable 0x105F5010 on 26.71,
    // measured live in the callback map): vt11 is the base handlePlaceAll.
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return ids;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    void* control = nullptr;
    for (const auto& [pointer, callback] : *callbacks) {
        if (!mem::isReadable(pointer, 0x200)) continue;
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer)) != base + 0x105F5010) continue;
        if (reinterpret_cast<uintptr_t>(mem::vtable(pointer)[11]) != base + 0x65C6200) return ids;
        control = const_cast<void*>(pointer);
        break;
    }
    logger::debug("brewTapDeposit: control {} src {}:{} dst {}:{}", control, srcCollection, srcIndex, dstCollection, dstIndex);
    if (!control) return ids;
    Slot source{srcCollection, srcIndex};
    Slot dst{dstCollection, dstIndex};
    struct SelectedSlotInfo { const Slot* slot; int progressiveTake; int padding; };
    SelectedSlotInfo selected{&source, count, 0};
    CaptureScope scope(ids);
    const bool handled = mem::callVirtual<bool, const SelectedSlotInfo&, const Slot&>(control, 11, selected, dst);
    logger::debug("brewTapDeposit: handlePlaceAll -> {} captured {}", handled, ids.size());
    return ids;
}

std::vector<int> loomTake(LocalPlayer& player, const std::string& dstCollection, int dstIndex) {
    std::vector<int> ids;
    if (captured) return ids;
    auto* control = loomController(player);
    logger::debug("loomTake: control {} dst {}:{}", control, dstCollection, dstIndex);
    if (!control) return ids;
    Slot dst{dstCollection, dstIndex};
    Slot src{"loom_result_items", 0};
    CaptureScope scope(ids);
    const bool handled = mem::callVirtual<bool, const Slot&, const Slot&>(control, 10, dst, src);
    logger::debug("loomTake: handleTakeAll -> {} captured {}", handled, ids.size());
    return ids;
}

std::vector<int> smithingTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                    const std::string& dstCollection, int dstIndex, int count) {
    std::vector<int> ids;
    if (captured || count < 1) return ids;
    auto* manager = player.containerManager();
    if (!manager || !mem::isReadable(manager, 0x108)) return ids;
    // SmithingContainerManagerController (vtable 0x105F7FC0 on 26.71, measured
    // live in the callback map): select it by vtable and validate vt11.
    const auto* callbacks = reinterpret_cast<const Controllers*>(static_cast<const uint8_t*>(manager) + 0x60);
    if (callbacks->size() > 32) return ids;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    void* control = nullptr;
    for (const auto& [pointer, callback] : *callbacks) {
        if (!mem::isReadable(pointer, 0x200)) continue;
        if (reinterpret_cast<uintptr_t>(*reinterpret_cast<void* const*>(pointer)) != base + 0x105F7FC0) continue;
        if (reinterpret_cast<uintptr_t>(mem::vtable(pointer)[11]) != base + 0x65C6200) return ids;
        control = const_cast<void*>(pointer);
        break;
    }
    if (!control) return ids;
    Slot source{srcCollection, srcIndex};
    Slot dst{dstCollection, dstIndex};
    struct SelectedSlotInfo { const Slot* slot; int progressiveTake; int padding; };
    SelectedSlotInfo selected{&source, count, 0};
    CaptureScope scope(ids);
    const bool handled = mem::callVirtual<bool, const SelectedSlotInfo&, const Slot&>(control, 11, selected, dst);
    logger::debug("smithingTapDeposit: control {} src {}:{} dst {}:{} handlePlaceAll -> {} captured {}",
                  control, srcCollection, srcIndex, dstCollection, dstIndex, handled, ids.size());
    return ids;
}

bool selectRecipeTab(LocalPlayer& player, int tab) {
    // The screen controller references the CraftingContainerManagerController
    // (the object controller() finds in the manager callbacks), not the
    // container-manager model itself.
    auto* control = controller(player);
    if (!control || tab < 1 || tab > 5) return false;
    auto* screen = craftingScreenController(control);
    if (!screen) return false;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    reinterpret_cast<void(*)(void*, int, bool)>(base + gameversion::profile().recipeTabSelect)(screen, tab, false);
    return true;
}

CraftDispatch prepareCraftRecipe(LocalPlayer& player, const RecipeChoice& recipe) {
    auto* control = controller(player);
    const auto* models = containerModels(player);
    auto* inventory = player.supplies()->inventory();
    if (!control || !models || !inventory || captured) return {{}, "Crafting interface is unavailable"};
    const auto* cursor = craftSlot(*models, kCursor);
    const auto* output = takeableStack(control, kCraftOutput);
    if (!cursor || !output) return {{}, "Crafting cursor or output slot is unavailable"};
    if (!cursor->empty()) return {{}, "Empty the cursor before crafting"};
    if (matchesItem(output, recipe.item)) {
        if (craftDestination(*inventory, *output) < 0) return {{}, kNoCraftSpace};
        return {};
    }

    // The recipe book clears the current grid and can drop its contents if the
    // inventory cannot take them. Check capacity before invoking that operation.
    if (!hasCraftSpace(*inventory, recipe.item)) return {{}, kNoCraftSpace};
    if (!canReturnCraftGrid(*models, *inventory))
        return {{}, "Empty the crafting grid or free space for its ingredients"};
    auto* screen = craftingScreenController(control);
    if (!screen) return {{}, "Crafting screen is unavailable"};
    // 26.70: the recipe-select handler has not been relocated yet (profile
    // slot is 0). Never call through it; fail cleanly instead.
    if (!gameversion::profile().recipeSelect)
        return {{}, "Recipe-book crafting is not available on this game version yet"};

    CraftDispatch result;
    CaptureScope capture(result.requests);
    auto& flag = mem::member<uint8_t>(screen, kRecipeSelectionFlag);
    struct RestoreFlag { uint8_t& flag; uint8_t original; ~RestoreFlag() { flag = original; } } restore{flag, flag};
    flag = 1;
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    using Select = void(*)(void*, const std::string&, int, bool);
    // Replay the recipe-book selection without taking its output.
    reinterpret_cast<Select>(base + gameversion::profile().recipeSelect)(screen, recipe.collection, recipe.slot, false);
    return result;
}

CraftDispatch takeCraftOutput(LocalPlayer& player, std::string_view item) {
    auto* control = controller(player);
    const auto* models = containerModels(player);
    auto* inventory = player.supplies()->inventory();
    if (!control || !models || !inventory || captured) return {{}, "Crafting interface is unavailable"};
    const auto* cursor = craftSlot(*models, kCursor);
    if (!cursor || !cursor->empty()) return {{}, "Crafting requires an empty cursor"};
    const auto* output = takeableStack(control, kCraftOutput);
    if (!matchesItem(output, item)) return {{}, "The recipe did not produce the requested output; check ingredients and crafting-grid size"};
    if (craftDestination(*inventory, *output) < 0) return {{}, kNoCraftSpace};
    return craftTap(control, kCursor, kCraftOutput, "The game did not send a crafting request");
}

CraftDispatch storeCraftOutput(LocalPlayer& player, std::string_view item) {
    auto* control = controller(player);
    const auto* models = containerModels(player);
    auto* inventory = player.supplies()->inventory();
    if (!control || !models || !inventory || captured) return {{}, "Crafting interface is unavailable"};
    const auto* output = craftSlot(*models, kCursor);
    if (!matchesItem(output, item)) return {{}, "The crafted item is unavailable on the cursor"};
    const int target = craftDestination(*inventory, *output);
    if (target < 0) return {{}, "Inventory changed while crafting; place the crafted item from the cursor manually"};
    const bool hotbar = target < kHotbarSize;
    return craftTap(control, {hotbar ? "hotbar_items" : "inventory_items", hotbar ? target : target - kHotbarSize},
                    kCursor, "The game did not send a request to store the crafted item");
}
bool discardInventoryStack(LocalPlayer& player,int index,int count) {
    auto* control=controller(player);
    const auto base=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    if (!control || index<0 || index>=36 || count<1 || count>64 || reinterpret_cast<uintptr_t>(mem::vtable(control)[23])!=base+gameversion::profile().discard) return false;
    // The SlotData overload is vt23 in this binary (MSVC reverses these
    // overloaded virtual declarations); vt24 takes SelectedSlotInfo instead.
    Slot slot{index<9 ? "hotbar_items" : "inventory_items",index<9 ? index : index-9};
    struct Amount { int type,count; bool useMaxStackSize=false; } amount{0,count};
    static_assert(sizeof(Amount)==12);
    return mem::callVirtual<bool,const Slot&,const Amount&>(control,23,slot,amount);
}

void captureRecipeAction(void* manager,const void* action) {
    if (!mem::isReadable(action,16)) return;
    const auto kind=mem::member<uint8_t>(action,8);
    if (kind <= 2 && mem::isReadable(action, offsets::ItemStackRequestTransfer_size)) {
        const auto* source = static_cast<const uint8_t*>(action) + offsets::ItemStackRequestTransfer_src;
        const auto* target = static_cast<const uint8_t*>(action) + offsets::ItemStackRequestTransfer_dst;
        if (source[0] <= 2 || target[0] <= 2 || (source[0] >= 50 && source[0] <= 52) || (target[0] >= 50 && target[0] <= 52))
            logger::debug("Workstation action {} count {}: {}:{} -> {}:{}", kind, mem::member<uint8_t>(action,0x12),source[0],source[12],target[0],target[12]);
    }
    if (!captured) return;
    auto* request=mem::member<void*>(manager,offsets::ItemStackNetManager_currentRequest);
    if (!mem::isReadable(request,12)) return;
    int id=mem::member<int32_t>(request,8);
    logger::debug("Craft request action {} id {}",kind,id);
    if (id && captured->size() < 64 && std::ranges::find(*captured,id)==captured->end()) captured->push_back(id);
}
}

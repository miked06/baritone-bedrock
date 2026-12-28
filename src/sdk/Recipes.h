#pragma once
#include "sdk/Game.h"
namespace sdk {
struct RecipeChoice { std::string collection,item; int slot=0,count=0; };
struct CraftDispatch { std::vector<int> requests; std::string_view error; };
std::vector<RecipeChoice> visibleRecipes(LocalPlayer& player,std::string_view item = {});
CraftDispatch prepareCraftRecipe(LocalPlayer& player, const RecipeChoice& recipe);
// Selects a recipe-book tab (1=Construction, 2=Equipment, 3=Items, 4=Nature,
// 5=Search) on the open crafting screen so its recipe model populates.
bool selectRecipeTab(LocalPlayer& player, int tab);
CraftDispatch takeCraftOutput(LocalPlayer& player, std::string_view item);
CraftDispatch storeCraftOutput(LocalPlayer& player, std::string_view item);
bool discardInventoryStack(LocalPlayer& player,int slot,int count);
void captureRecipeAction(void* manager,const void* action);
struct WorkstationPreview { std::string method, collection; const ItemStack* output = nullptr; int levels = -1, materialCost = 0; };
WorkstationPreview workstationPreview(LocalPlayer& player);
std::vector<int> takeWorkstationOutput(LocalPlayer& player, const WorkstationPreview& expected);
// Runs the enchanting table's native option handler (0-based option); returns
// the request ids it emitted (empty if the option is unavailable right now).
std::vector<int> enchantAtTable(LocalPlayer& player, int option);
// Number of options in the enchanting model's server-provided list (-1 when
// the model is unavailable). The list is filled by the EnchantOptions packet
// and cleared by the screen tick's recalculation unless held (below).
int enchantOptionCount(LocalPlayer& player);
// While enabled, the recalculateOptions detour flips the recalculation
// guards (gate object byte +0x238 and model vtable slot 20) only for the
// duration of each recalculateOptions call, so it takes its no-op branch and
// preserves the server-provided option list. The bytes are never held across
// ticks (that crashes the game in an unrelated tick path). Release with
// hold=false before calling enchantAtTable. Both calls are idempotent.
bool setEnchantOptionsHold(LocalPlayer& player, bool hold);
// Deposits via the enchanting controller's screen-path handlePlaceAll
// (vtable slot 11) instead of a raw ItemStackRequest transfer. Only the
// screen path makes the server generate and send its EnchantOptions list.
// Returns the captured request ids (empty when no request was sent).
std::vector<int> enchantTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                   const std::string& dstCollection, int dstIndex, int count);
// Trade2: find the (tier, index) whose first buy item matches giveItem,
// select it (building the result preview), tap-deposit through the Trade2
// controller's handlePlaceAll, and execute via performAutoTrade. All entry
// points validate the controller vtable (0x105F6410 on 26.71, measured live)
// before calling. performTrade returns captured request ids.
struct TradeOfferInfo {
    int tier = -1, index = -1;
    std::string buyA, buyB, sell;
    int buyACount = 0, buyBCount = 0, sellCount = 0;
};
bool findTradeOffer(LocalPlayer& player, const std::string& giveItem, TradeOfferInfo& out);
bool selectTradeOffer(LocalPlayer& player, int tier, int index);
std::vector<int> tradeTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                 const std::string& dstCollection, int dstIndex, int count);
std::vector<int> performTrade(LocalPlayer& player, int tier, int index);
// Rebuilds the trade result preview from the item currently in an input
// slot (controller helper at 0x7E67280 on 26.71).
bool tradeCreateResult(LocalPlayer& player, const ItemStack& item);
bool enchantOptionsPreserve();

// Smithing: tap-deposit through the open smithing screen controller's
// handlePlaceAll (vtable slot 11), looked up by its manager back-reference
// (control+0x12E0) so no controller vtable RVA is needed. Raw transfers to
// the smithing inputs are rejected by the server (result 55).
std::vector<int> smithingTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                    const std::string& dstCollection, int dstIndex, int count);
// Stonecutter: tap-deposit into the input collection through the open
// stonecutter controller's handlePlaceAll (vtable slot 11), selected by
// vtable from the manager callback map.
std::vector<int> stonecutterTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                       const std::string& dstCollection, int dstIndex, int count);
// Selects the stonecutter recipe whose output is `outputItem` (result preview
// must then show it). Returns false when no matching recipe was selected.
bool selectStonecutterRecipe(LocalPlayer& player, const std::string& outputItem);
// Loom: tap-deposit through the loom controller's handlePlaceAll (vtable
// slot 11); the controller is identified in the manager callback map.
std::vector<int> loomTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                const std::string& dstCollection, int dstIndex, int count);
// Selects a loom pattern by GUI/filtered index via the controller's
// setSelectedPattern (non-virtual RVA 0x7E31F70 on 26.71, bounds-checked
// against mFilteredPatterns; 0..31 for the built-in grid).
bool selectLoomPattern(LocalPlayer& player, int patternId);
// Dev: log the loom controller/model layout (pattern-selection mapping).
void loomDump(LocalPlayer& player, const std::string& tag);
// Dev: log every controller in the container-manager callback map (vtable
// offsets) plus the open container views, for mapping new stations.
void stationDump(LocalPlayer& player, const std::string& tag);
// Dev: trial a screen-controller selection (slots 57+53) with a raw
// (name, index) pair on the top screen, for mapping loom/cartography picks.
bool screenSelectTrial(LocalPlayer& player, const std::string& name, int index);

// Smithing/loom result preview: an ItemStackBase embedded in the controller
// (smithing +0xF0, loom +0x110; returned by getTakeableItemStackBase slot 8
// for the result collection). The result container model itself stays empty.
const ItemStack* smithPreviewStack(LocalPlayer& player);
const ItemStack* loomPreviewStack(LocalPlayer& player);
// Native take through the controller's handleTakeAll (vtable slot 10): the
// loom/smithing helper intercepts the result slot and builds the craft
// request (CraftLoom / smithing upgrade) instead of a raw transfer.
std::vector<int> smithTake(LocalPlayer& player, const std::string& dstCollection, int dstIndex);
std::vector<int> loomTake(LocalPlayer& player, const std::string& dstCollection, int dstIndex);
// Brewing stand tap deposits through the base handlePlaceAll (controller
// vtable 0x105F5010 on 26.71, vt11 = base 0x65C6200).
std::vector<int> brewTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                const std::string& dstCollection, int dstIndex, int count);
// Stonecutter result preview (ItemStackBase at controller+0x100, returned by
// getTakeableItemStackBase slot 8 for the result collection) and native take
// through handleTakeAll (slot 10).
const ItemStack* stonecutterPreviewStack(LocalPlayer& player);
std::vector<int> stonecutterTake(LocalPlayer& player, const std::string& dstCollection, int dstIndex);
// Cartography table: tap deposits (controller vtable 0x105F5130, vt11
// 0x7E1A320), result preview at controller+0x1A8, native take via vt10.
std::vector<int> cartoTapDeposit(LocalPlayer& player, const std::string& srcCollection, int srcIndex,
                                 const std::string& dstCollection, int dstIndex, int count);
const ItemStack* cartographyPreviewStack(LocalPlayer& player);
std::vector<int> cartographyTake(LocalPlayer& player, const std::string& dstCollection, int dstIndex);

// RAII guard used by the recalculateOptions detour: flips both guards for
// the guarded call and restores them afterwards. Inert when the model chain
// or the vtable slot does not match the 26.71 measurements.
struct EnchantRecalcGuard {
    uint8_t* gate = nullptr;
    uint8_t gateSaved = 0;
    void** vt = nullptr;
    void* origSlot20 = nullptr;
    bool active = false;
    explicit EnchantRecalcGuard(const void* model);
    ~EnchantRecalcGuard();
    EnchantRecalcGuard(const EnchantRecalcGuard&) = delete;
    EnchantRecalcGuard& operator=(const EnchantRecalcGuard&) = delete;
};
}

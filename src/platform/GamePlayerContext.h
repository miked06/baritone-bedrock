#pragma once
#include <mutex>
#include <optional>
#include <map>
#include <vector>
#include <functional>

#include "baritone/api/PlayerContext.h"
#include "sdk/Containers.h"

namespace sdk {
class LocalPlayer;
class BlockSource;
class Level;
}  // namespace sdk

namespace platform {

// PlayerContext over the real game objects. Bound to the local player each tick.
class GamePlayerContext : public baritone::PlayerContext {
public:
    void setToolPolicy(std::function<bool(const baritone::HotbarStack&)> policy) { toolPolicy_ = std::move(policy); }
    void setActionObserver(std::function<void(baritone::BlockPos)> observer) { actionObserver_ = std::move(observer); }
    void pumpInventoryUi(); // frame thread: creates Creative UI outside the level tick
    // Called once per tick.
    void bind(sdk::LocalPlayer* player, sdk::BlockSource* region) {
        if (player != player_) {  // a new (or no) player: nothing is being broken or moved
            breaking_.reset();
            breakingFace_.reset();
            moves_.clear();
            openingMove_.reset();
            creativeInventoryPending_ = false;
            ownedInventory_ = nullptr;
            inventoryClosedAt_ = 0;
            disconnectRequested_ = false;
            ownedContainer_ = nullptr; ownedContainerPos_.reset(); containerOpening_.reset(); transfer_.reset(); containerClosing_ = false; containerCloseRequested_ = false;
            craft_.reset(); craftState_ = baritone::TransferState::Idle; craftError_.clear();
            repair_.reset(); repairState_ = baritone::TransferState::Idle;
            enchant_.reset(); enchantState_ = baritone::TransferState::Idle; enchantError_.clear();
        }
        player_ = player;
        region_ = region;
        ++tick_;
        if (player_ && openingMove_) advanceInventoryOpen();
        if (player_ && !moves_.empty()) applyAnsweredMoves();
        if (player_) advanceContainer();
        if (player_ && !clickRefreshes_.empty()) refreshClickedBlocks();
    }

    // The game tells the server about a new selected slot during the next player tick
    // (MobEquipmentPacket). Using an item before that makes the server reject the
    // transaction and disconnect us, so clicks wait for this to be false.
    bool slotChangePending() const override { return tick_ - slotChangedAt_ < 3; }
    const std::optional<baritone::BlockPos>& breakingPos() const { return breaking_; }
    const std::optional<baritone::Direction>& breakingFace() const { return breakingFace_; }

    bool valid() const override { return player_ != nullptr; }
    bool requestDisconnect() override { disconnectRequested_ = valid(); return disconnectRequested_; }
    bool takeDisconnectRequest() { bool requested = disconnectRequested_; disconnectRequested_ = false; return requested; }
    void cancelDisconnectRequest() { disconnectRequested_ = false; }
    baritone::Vec3d position() const override;
    baritone::Vec3d eyePosition() const override;
    baritone::Vec3d velocity() const override;
    baritone::Rotation rotation() const override;
    bool onGround() const override;
    bool isSneaking() const override;
    bool isInWater() const override;
    double blockReachDistance() const override;

    int selectedSlot() const override;
    void selectSlot(int slot) override;
    baritone::HotbarStack hotbar(int slot) const override;
    baritone::HotbarStack armor(int slot) const override;
    baritone::HotbarStack offhand() const override;
    int foodLevel() const override;
    float health() const override;
    bool holdUseItem(bool held) override;
    std::optional<bool> ridingState() const override;
    std::optional<baritone::Vec3d> entityPosition(uint64_t id) const override;
    std::optional<baritone::PortableShulker> portableShulker(int slot) const override;
    bool interactEntity(uint64_t id) override;
    bool attackEntity(uint64_t id) override;
    bool containerOpen() const override;
    bool ownedContainerReady() const override;
    bool adoptOpenContainer() override;
    bool openContainerAt(baritone::BlockPos pos) override;
    void closeOwnedContainer() override;
    void closeOpenContainer() override;
    std::vector<baritone::ContainerSlot> containerSlots() const override;
    bool transferContainerItem(const baritone::ContainerSlot& source, const baritone::ContainerSlot& target, int count) override;
    baritone::TransferState transferState() const override { return transferState_; }
    std::string transferError() const override { return transferError_; }
    std::vector<baritone::RecipeOption> recipes(std::string_view item = {}) const override;
    bool craftRecipe(const baritone::RecipeOption&) override;
    bool selectRecipeTab(int tab) override;
    baritone::TransferState craftState() const override { return craftState_; }
    std::string craftError() const override { return craftError_; }
    baritone::RepairPreview repairPreview() const override;
    bool takeRepairOutput(const baritone::RepairPreview&) override;
    baritone::TransferState repairState() const override { return repairState_; }
    std::string repairError() const override { return repairError_; }
    bool performEnchant(int option) override;
    int enchantOptionCount() override;
    bool setEnchantOptionHold(bool hold) override;
    bool tapEnchantDeposit(int inventorySlot, const std::string& dstCollection, int count) override;
    bool tapSmithDeposit(int inventorySlot, const std::string& dstCollection, int count, int dstIndex = 0) override;
    bool tapStonecutterDeposit(int inventorySlot, const std::string& dstCollection) override;
    bool selectStonecutterRecipe(const std::string& outputItem) override;
    bool tapLoomDeposit(int inventorySlot, const std::string& dstCollection) override;
    bool selectLoomPattern(int patternId) override;
    baritone::HotbarStack smithPreview() override;
    bool smithTake(int inventorySlot) override;
    baritone::HotbarStack loomPreview() override;
    bool loomTake(int inventorySlot) override;
    bool tapBrewDeposit(int inventorySlot, const std::string& dstCollection, int dstIndex) override;
    baritone::HotbarStack stonecutterPreview() override;
    bool stonecutterTake(int inventorySlot) override;
    bool tapCartoDeposit(int inventorySlot, const std::string& dstCollection) override;
    baritone::HotbarStack cartographyPreview() override;
    bool cartographyTake(int inventorySlot) override;
    bool moveToOffhand(int inventorySlot) override;
    bool selectTradeOffer(const std::string& item, int& tier, int& index, int& buyCount) override;
    bool tapTradeDeposit(int inventorySlot, const std::string& dstCollection, int count) override;
    bool performTrade(int tier, int index) override;
    bool tradeCreateResult(const std::string& collection) override;
    baritone::TransferState tradeState() const override { return tradeState_; }
    std::string tradeError() const override { return tradeError_; }
    baritone::TransferState enchantState() const override { return enchantState_; }
    std::string enchantError() const override { return enchantError_; }
    int effectAmplifier(std::string_view effect) const override;
    int effectDuration(std::string_view effect) const override;
    bool swapSlots(int slotA, int slotB) override;
    bool mergeInventorySlots(int slotA, int slotB, int count);
    bool inventoryMovePending() const override {
        return !moves_.empty() || openingMove_.has_value() || transfer_.has_value() || craft_.has_value() || repair_.has_value() || enchant_.has_value() || trade_.has_value() || tick_ - inventoryClosedAt_ < 4;
    }
    bool inventoryScreenPending() const {
        return openingMove_.has_value() || ownedInventory_ || tick_ - inventoryClosedAt_ < 4;
    }
    bool isGliding() const override;
    bool isFlying() const override;
    bool isCreative() const override;
    bool isAdventure() const override;
    bool useHeldItem() override;
    void useHeldItemWhenTargeting() override;
    // From the response hook: the server's answer to an inventory request.
    void onItemStackResponse(int requestId, int result, const void* response = nullptr);
    int countItem(std::string_view name) const override;
    std::vector<baritone::EntityInfo> entities() const override;
    std::vector<baritone::Vec3d> fallingBlockPositions() const override;
    void setLevel(sdk::Level* level) { level_ = level; }
    sdk::Level* level() const { return level_; }

    bool startOrContinueBreaking(const baritone::BlockPos& pos, baritone::Direction face) override;
    void stopBreaking() override;
    void useItemOn(const baritone::BlockPos& pos, baritone::Direction face, const baritone::Vec3d& hit) override;
    void swingArm() override {}

    void refreshWorld(const baritone::BlockPos& center, int radius) override;

private:
    std::function<bool(const baritone::HotbarStack&)> toolPolicy_;
    std::function<void(baritone::BlockPos)> actionObserver_;
    sdk::LocalPlayer* player_ = nullptr;
    sdk::BlockSource* region_ = nullptr;
    int hitTicks_ = 0;  // ticks spent hitting breaking_
    sdk::Level* level_ = nullptr;
    bool actOnEntity(uint64_t id, bool attack);
    void* ownedContainer_ = nullptr;
    std::optional<baritone::BlockPos> ownedContainerPos_;
    std::optional<std::pair<baritone::BlockPos, uint64_t>> containerOpening_;
    bool containerClosing_ = false;
    bool containerCloseRequested_ = false;
    uint64_t containerCloseRequestedAt_ = 0;
    struct Transfer {
        int id, count, fromCount, toCount, result = -1;
        uint64_t sent;
        sdk::ContainerSlotRef source, target;
        sdk::TransferReceipt receipt;
        sdk::TransferSnapshot snapshot;
    };
    std::optional<Transfer> transfer_;
    enum class CraftPhase { Prepare, Take, Store };
    struct Craft {
        std::map<int, int> responses;
        std::string item;
        void* container = nullptr;
        int before = 0;
        uint64_t sent = 0;
        CraftPhase phase = CraftPhase::Prepare;
    };
    std::optional<Craft> craft_;
    struct Repair { std::map<int,int> responses; baritone::HotbarStack output; int before = 0; uint64_t sent = 0; };
    std::optional<Repair> repair_;
    struct Enchant { std::map<int,int> responses; uint64_t sent = 0; };
    std::optional<Enchant> enchant_;
    enum class OffhandMove { Idle, Opening, Sending };
    OffhandMove offhandMove_ = OffhandMove::Idle;
    uint64_t offhandMoveTick_ = 0;
    struct Trade { std::map<int,int> responses; uint64_t sent = 0; };
    std::optional<Trade> trade_;
    baritone::TransferState tradeState_ = baritone::TransferState::Idle;
    std::string tradeError_;
    baritone::TransferState enchantState_ = baritone::TransferState::Idle;
    std::string enchantError_;
    baritone::TransferState repairState_ = baritone::TransferState::Idle;
    std::string repairError_;
    int matchingRepairOutputs(const baritone::HotbarStack&) const;
    baritone::TransferState craftState_=baritone::TransferState::Idle;
    std::string craftError_;
    baritone::TransferState transferState_ = baritone::TransferState::Idle;
    std::string transferError_;
    void advanceCraft();
    void advanceContainer();
    std::optional<baritone::BlockPos> breaking_;
    std::optional<baritone::Direction> breakingFace_;  // face the held break started on
    uint64_t tick_ = 100;
    uint64_t slotChangedAt_ = 0;

    // The entity list of the current tick. Reading it walks every actor of the level with
    // several memory checks per item, and processes ask for it several times per tick:
    // with the drops left behind by mining, that grew into seconds of work per minute.
    std::vector<baritone::EntityInfo> readEntities() const;
    mutable std::mutex entityCacheMutex_;
    mutable std::vector<baritone::EntityInfo> entityCache_;
    mutable uint64_t entityCacheTick_ = 0;  // tick_ starts at 100: 0 is never current
    mutable const void* entityCacheLevel_ = nullptr;

    // Inventory moves sent to the server, applied to the client's slots once accepted
    struct Move {
        int requestId, slotA, slotB;
        uint64_t sentAt;
        int result = -1;  // -1: no answer yet
        sdk::TransferSnapshot snapshot;
        sdk::TransferReceipt receipt;
        int count = 0, fromCount = 0, toCount = 0;
    };
    std::vector<Move> moves_;
    void applyAnsweredMoves();
    bool inventoryMove(int slotA, int slotB, int count);
    struct OpeningMove {
        int slotA, slotB;
        uint64_t started;
        int count = 0;
        bool triedCreative = false, triedSurvival = false;
    };
    std::optional<OpeningMove> openingMove_;
    bool creativeInventoryPending_ = false;
    void* ownedInventory_ = nullptr;  // close only the screen opened for our request
    uint64_t inventoryClosedAt_ = 0;
    bool disconnectRequested_ = false;
    void advanceInventoryOpen();
    void closeOwnedInventory();

    // Blocks right clicked through the mouse: the game changes them a few ticks later, so the
    // world snapshot reads them again then
    std::vector<std::pair<baritone::BlockPos, uint64_t>> clickRefreshes_;
    void refreshClickedBlocks();
};

}  // namespace platform

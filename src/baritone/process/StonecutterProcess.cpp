#include "baritone/process/StonecutterProcess.h"

#include <format>

#include "baritone/Baritone.h"

namespace baritone {
namespace {
bool sameItem(const HotbarStack& a, const HotbarStack& b) {
    return a.name == b.name && a.damage == b.damage && a.enchantments == b.enchantments &&
           a.customName == b.customName;
}
bool isStonecutterInput(const std::string& name) {
    // Stonecutter inputs (the stone family the cutter accepts).
    static constexpr const char* inputs[] = {
        "minecraft:stone", "minecraft:cobblestone", "minecraft:stone_bricks", "minecraft:cobbled_deepslate",
        "minecraft:deepslate_bricks", "minecraft:deepslate_tiles", "minecraft:blackstone",
        "minecraft:polished_blackstone", "minecraft:polished_blackstone_bricks", "minecraft:quartz_block",
        "minecraft:sandstone", "minecraft:red_sandstone", "minecraft:prismarine", "minecraft:dark_prismarine",
        "minecraft:prismarine_bricks", "minecraft:nether_bricks", "minecraft:red_nether_bricks",
        "minecraft:end_stone_bricks", "minecraft:purpur_block", "minecraft:bricks", "minecraft:mud_bricks",
        "minecraft:resin_bricks", "minecraft:tuff_bricks",
    };
    for (const char* in : inputs)
        if (name == in) return true;
    return false;
}
}  // namespace

void StonecutterProcess::start(BlockPos station, int inputSlot, std::string outputItem, int repeats) {
    auto& p = baritone_.player();
    if (active_ || !p.valid() || p.containerOpen() || p.inventoryMovePending() ||
        inputSlot < 0 || inputSlot >= 36 || repeats < 1 || repeats > 1024)
        throw std::invalid_argument("Choose an input slot 0..35 and repeats 1..1024; close containers first");
    input_ = p.hotbar(inputSlot);
    if (input_.empty() || !isStonecutterInput(input_.name))
        throw std::invalid_argument("The input slot must hold a stonecutter input (stone family)");
    outputItem_ = BlockFilter::normalize(std::move(outputItem));
    if (outputItem_.empty()) throw std::invalid_argument("Specify the output item (e.g. stone_bricks)");
    int free = 0;
    for (int i = 0; i < 36; ++i) free += p.hotbar(i).empty();
    if (free < 1) throw std::invalid_argument("Stonecutting needs a free inventory slot for the result");
    station_ = station;
    origin_ = baritone_.playerFeet();
    inputSlot_ = inputSlot;
    repeats_ = repeats;
    done_ = 0;
    ticks_ = phaseTicks_ = 0;
    phase_ = Phase::Open;
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    expectedOutput_ = {};
    takeSent_ = false;
    takeSlot_ = -1;
}

bool StonecutterProcess::isActive() { return active_ && !baritone_.pauser().paused(); }

void StonecutterProcess::onLostControl() {
    if (active_) baritone_.player().closeOwnedContainer();
    active_ = false;
}

std::optional<ContainerSlot> StonecutterProcess::slotFor(int kind) const {
    const char* collection = kind == 0 ? "stonecutter_input_items" : "stonecutter_result_items";
    for (const auto& slot : baritone_.player().containerSlots())
        if (!slot.playerInventory && slot.collection == collection && slot.slot == 0) return slot;
    return {};
}

std::optional<PathingCommand> StonecutterProcess::onTick(bool failed, bool safe) {
    if (!active_) return {};
    auto& p = baritone_.player();
    ++phaseTicks_;
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    auto fail = [&](std::string reason) -> std::optional<PathingCommand> {
        failure_ = std::move(reason);
        baritone_.logDirect(failure_ + "; inspect any items left in the stonecutter input before retrying", true);
        onLostControl();
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    };
    if (failed || ++ticks_ > 20 * 60 * 10) return fail("Stonecutting stopped: path failure or ten-minute deadline");
    if (phase_ == Phase::Return) {
        if (origin_.distSq(baritone_.playerFeet()) > 1)
            return PathingCommand{std::make_shared<GoalNear>(origin_, 1), PathingCommandType::RevalidateGoalAndPath};
        active_ = false;
        succeeded_ = true;
        baritone_.logDirect(std::format("Stonecutting complete: {} cut(s) confirmed", done_));
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    }
    if (phase_ == Phase::Close) {
        p.closeOwnedContainer();
        if (p.containerOpen() || p.inventoryMovePending()) {
            if (phaseTicks_ > 180) return fail("Stonecutter interface did not close");
            return pause;
        }
        next(Phase::Return);
        return pause;
    }
    if (!p.ownedContainerReady()) {
        if (phase_ != Phase::Open) return fail("The stonecutter interface closed during the operation");
        if (station_.distSq(baritone_.playerFeet()) > 9) {
            phaseTicks_ = 0;
            return PathingCommand{std::make_shared<GoalGetToBlock>(station_), PathingCommandType::RevalidateGoalAndPath};
        }
        if (!safe) return pause;
        if (phaseTicks_ > 200) return fail("Could not open the registered stonecutter");
        p.openContainerAt(station_);
        return pause;
    }
    if (phase_ == Phase::Open) {
        auto inSlot = slotFor(0), resSlot = slotFor(1);
        if (!inSlot || !resSlot) return fail("The registered block is not a supported stonecutter interface");
        if (!inSlot->stack.empty() || !resSlot->stack.empty())
            return fail("Stonecutting requires initially empty input/output");
        next(Phase::Input);
        return pause;
    }
    if (phase_ == Phase::InputReceipt) {
        if (p.transferState() == TransferState::Rejected) return fail(p.transferError());
        if (phaseTicks_ > 160) return fail("Stonecutter input transfer was not confirmed; no repeated transfer was attempted");
        if (p.transferState() != TransferState::Accepted || p.inventoryMovePending()) return pause;
        auto target = slotFor(0);
        if (!target || target->stack.count != 1 || !sameItem(target->stack, input_)) return pause;
        next(Phase::Select);
        return pause;
    }
    if (p.inventoryMovePending() || !safe) return pause;
    if (phase_ == Phase::Input) {
        const HotbarStack current = p.hotbar(inputSlot_);
        auto target = slotFor(0);
        if (!target || !target->stack.empty() || !sameItem(current, input_) || current.count < 1)
            return fail("Stonecutter inventory/input changed before submission");
        // Screen-path tap deposit (raw transfers to the input are unreliable
        // on workstation screens; the tap goes through the controller path).
        if (!p.tapStonecutterDeposit(inputSlot_, target->collection))
            return fail("Could not submit the stonecutter input tap deposit");
        next(Phase::InputReceipt);
        return pause;
    }
    if (phase_ == Phase::Select) {
        // Select the requested output recipe (the result preview must match).
        auto result = slotFor(1);
        if (result && !result->stack.empty() && result->stack.name == outputItem_) {
            expectedOutput_ = result->stack;
            next(Phase::Take);
            return pause;
        }
        if (phaseTicks_ < 6) return pause;
        if (!p.selectStonecutterRecipe(outputItem_)) {
            if (phaseTicks_ > 120) return fail(std::format("Output {} is not available for {} at this stonecutter", outputItem_, input_.name));
            return pause;
        }
        return pause;
    }
    if (phase_ == Phase::Take) {
        if (!takeSent_) {
            auto result = slotFor(1);
            if (!result || result->stack.empty()) {
                if (phaseTicks_ > 120) return fail("Stonecutter result disappeared before it could be taken");
                return pause;
            }
            if (result->stack.name != outputItem_) return fail("Stonecutter result changed before taking");
            int dest = -1;
            for (int i = 0; i < 36 && dest < 0; ++i)
                if (p.hotbar(i).empty()) dest = i;
            if (dest < 0) return fail("No free inventory slot for the stonecutter result");
            if (!p.transferContainerItem(*result, {"player", dest, true, {}}, result->stack.count))
                return fail("Could not submit the stonecutter result take");
            takeSent_ = true;
            takeSlot_ = dest;
            expectedOutput_ = result->stack;
            return pause;
        }
        if (p.transferState() == TransferState::Rejected) return fail(p.transferError());
        if (phaseTicks_ > 180) return fail("Stonecutter result take was not confirmed");
        if (p.inventoryMovePending()) return pause;
        auto after = slotFor(1);
        const HotbarStack landed = p.hotbar(takeSlot_);
        if (!after || !after->stack.empty() || landed.name != outputItem_) return pause;
        ++done_;
        takeSent_ = false;
        takeSlot_ = -1;
        if (done_ >= repeats_) {
            next(Phase::Close);
            return pause;
        }
        // Next cut: refresh the input snapshot (same kind) and deposit again.
        int nextSlot = -1;
        for (int i = 0; i < 36 && nextSlot < 0; ++i) {
            const HotbarStack s = p.hotbar(i);
            if (!s.empty() && sameItem(s, input_)) nextSlot = i;
        }
        if (nextSlot < 0) return fail("Stonecutting stopped early: no further input of the same kind in inventory");
        inputSlot_ = nextSlot;
        input_ = p.hotbar(inputSlot_);
        // The previous input was consumed by the take; the input slot should
        // be empty again unless a fresh deposit is needed.
        if (auto inSlot = slotFor(0); inSlot && !inSlot->stack.empty()) {
            next(Phase::Select);
            return pause;
        }
        next(Phase::Input);
        return pause;
    }
    return pause;
}
}

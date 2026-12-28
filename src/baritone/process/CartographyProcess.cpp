#include "baritone/process/CartographyProcess.h"

#include <format>

#include "baritone/Baritone.h"

namespace baritone {
namespace {
bool sameItem(const HotbarStack& a, const HotbarStack& b) {
    return a.name == b.name && a.damage == b.damage && a.enchantments == b.enchantments &&
           a.customName == b.customName;
}
}  // namespace

void CartographyProcess::start(BlockPos station, int inputSlot, int additionalSlot, int repeats) {
    auto& p = baritone_.player();
    if (active_ || !p.valid() || p.containerOpen() || p.inventoryMovePending() ||
        inputSlot < 0 || inputSlot >= 36 || additionalSlot < 0 || additionalSlot >= 36 ||
        inputSlot == additionalSlot || repeats < 1 || repeats > 1024)
        throw std::invalid_argument("Choose distinct input/additional slots 0..35 and repeats 1..1024; close containers first");
    input_ = p.hotbar(inputSlot);
    additional_ = p.hotbar(additionalSlot);
    if (input_.name != "minecraft:filled_map")
        throw std::invalid_argument("The input slot must hold a filled map");
    if (additional_.empty())
        throw std::invalid_argument("The additional slot must hold an empty map, glass pane or compass");
    int free = 0;
    for (int i = 0; i < 36; ++i) free += p.hotbar(i).empty();
    if (free < 1) throw std::invalid_argument("Cartography needs a free inventory slot for the result");
    station_ = station;
    origin_ = baritone_.playerFeet();
    inputSlot_ = inputSlot;
    additionalSlot_ = additionalSlot;
    repeats_ = repeats;
    done_ = 0;
    takeSlot_ = -1;
    ticks_ = phaseTicks_ = 0;
    phase_ = Phase::Open;
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    expectedOutput_ = {};
}

bool CartographyProcess::isActive() { return active_ && !baritone_.pauser().paused(); }

void CartographyProcess::onLostControl() {
    if (active_) baritone_.player().closeOwnedContainer();
    active_ = false;
}

std::optional<ContainerSlot> CartographyProcess::slotFor(int kind) const {
    // Collections measured live on the cartography screen (1.26.71): input
    // network 55, additional 56, result 57 (matched by name at slot 0).
    const char* collection = kind == 0 ? "cartography_input_items"
                                       : kind == 1   ? "cartography_additional_items"
                                                     : "cartography_result_items";
    for (const auto& slot : baritone_.player().containerSlots())
        if (!slot.playerInventory && slot.collection == collection && slot.slot == 0) return slot;
    return {};
}

std::optional<PathingCommand> CartographyProcess::onTick(bool failed, bool safe) {
    if (!active_) return {};
    auto& p = baritone_.player();
    ++phaseTicks_;
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    auto fail = [&](std::string reason) -> std::optional<PathingCommand> {
        failure_ = std::move(reason);
        baritone_.logDirect(failure_ + "; inspect any items left in the cartography inputs before retrying", true);
        onLostControl();
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    };
    if (failed || ++ticks_ > 20 * 60 * 10) return fail("Cartography stopped: path failure or ten-minute deadline");
    if (phase_ == Phase::Return) {
        if (origin_.distSq(baritone_.playerFeet()) > 1)
            return PathingCommand{std::make_shared<GoalNear>(origin_, 1), PathingCommandType::RevalidateGoalAndPath};
        active_ = false;
        succeeded_ = true;
        baritone_.logDirect(std::format("Cartography complete: {} map operation(s) confirmed", done_));
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    }
    if (phase_ == Phase::Close) {
        p.closeOwnedContainer();
        if (p.containerOpen() || p.inventoryMovePending()) {
            if (phaseTicks_ > 180) return fail("Cartography interface did not close");
            return pause;
        }
        next(Phase::Return);
        return pause;
    }
    if (!p.ownedContainerReady()) {
        if (phase_ != Phase::Open) return fail("The cartography interface closed during the operation");
        if (station_.distSq(baritone_.playerFeet()) > 9) {
            phaseTicks_ = 0;
            return PathingCommand{std::make_shared<GoalGetToBlock>(station_), PathingCommandType::RevalidateGoalAndPath};
        }
        if (!safe) return pause;
        if (phaseTicks_ > 200) return fail("Could not open the registered cartography table");
        p.openContainerAt(station_);
        return pause;
    }
    if (phase_ == Phase::Open) {
        auto inSlot = slotFor(0), addSlot = slotFor(1), resSlot = slotFor(2);
        if (!inSlot || !addSlot || !resSlot)
            return fail("The registered block is not a supported cartography interface");
        if (!inSlot->stack.empty() || !addSlot->stack.empty() || !resSlot->stack.empty())
            return fail("Cartography requires initially empty inputs");
        next(Phase::Input);
        return pause;
    }
    if (phase_ == Phase::InputReceipt || phase_ == Phase::AdditionalReceipt) {
        if (p.transferState() == TransferState::Rejected) return fail(p.transferError());
        if (phaseTicks_ > 160) return fail("Cartography input transfer was not confirmed; no repeated transfer was attempted");
        if (p.transferState() != TransferState::Accepted || p.inventoryMovePending()) return pause;
        next(phase_ == Phase::InputReceipt ? Phase::Additional : Phase::Preview);
        return pause;
    }
    if (p.inventoryMovePending() || !safe) return pause;
    if (phase_ == Phase::Input || phase_ == Phase::Additional) {
        const int kind = phase_ == Phase::Input ? 0 : 1;
        const int invSlot = kind == 0 ? inputSlot_ : additionalSlot_;
        const HotbarStack& expected = kind == 0 ? input_ : additional_;
        const HotbarStack current = p.hotbar(invSlot);
        auto target = slotFor(kind);
        if (!target || !target->stack.empty() || !sameItem(current, expected) || current.count < 1)
            return fail("Cartography inventory/input changed before submission");
        // Screen-path tap deposit (raw workstation transfers are unreliable).
        if (!p.tapCartoDeposit(invSlot, target->collection)) {
            if (phaseTicks_ < 200) return pause;
            return fail("Could not submit the cartography input tap deposit");
        }
        next(kind == 0 ? Phase::InputReceipt : Phase::AdditionalReceipt);
        return pause;
    }
    if (phase_ == Phase::Preview) {
        if (phaseTicks_ < 6) return pause;
        // The result preview lives in the controller (getTakeable fallback at
        // controller+0x1A8); the result container model may stay empty.
        const HotbarStack preview = p.cartographyPreview();
        if (preview.empty()) {
            if (phaseTicks_ < 200) return pause;
            return fail("No cartography result appeared; check map/additional-item combination");
        }
        expectedOutput_ = preview;
        baritone_.logDirect(std::format("Cartography preview: {} + {} -> {}", input_.name, additional_.name, preview.name));
        next(Phase::Take);
        return pause;
    }
    if (phase_ == Phase::Take) {
        if (takeSlot_ < 0) {
            const HotbarStack preview = p.cartographyPreview();
            if (preview.empty()) {
                if (phaseTicks_ > 120) return fail("Cartography result disappeared before it could be taken");
                return pause;
            }
            if (!sameItem(preview, expectedOutput_)) return fail("Cartography result changed before taking");
            int dest = -1;
            for (int i = 0; i < 36 && dest < 0; ++i)
                if (p.hotbar(i).empty()) dest = i;
            if (dest < 0) return fail("No free inventory slot for the cartography result");
            if (!p.cartographyTake(dest))
                return fail("Could not submit the cartography result take");
            takeSlot_ = dest;
            return pause;
        }
        if (phaseTicks_ > 200) return fail("Cartography result take was not confirmed");
        const HotbarStack landed = p.hotbar(takeSlot_);
        if (!sameItem(landed, expectedOutput_) || landed.count != expectedOutput_.count) return pause;
        if (!p.cartographyPreview().empty()) return pause;
        ++done_;
        takeSlot_ = -1;
        if (done_ >= repeats_) {
            next(Phase::Close);
            return pause;
        }
        const auto findKind = [&](const HotbarStack& proto) {
            for (int i = 0; i < 36; ++i) {
                const HotbarStack s = p.hotbar(i);
                if (!s.empty() && sameItem(s, proto)) return i;
            }
            return -1;
        };
        const int nextInput = findKind(input_);
        const int nextAdditional = findKind(additional_);
        if (nextInput < 0 || nextAdditional < 0)
            return fail("Cartography stopped early: no further map/additional item of the same kinds in inventory");
        inputSlot_ = nextInput;
        additionalSlot_ = nextAdditional;
        input_ = p.hotbar(inputSlot_);
        additional_ = p.hotbar(additionalSlot_);
        next(Phase::Input);
        return pause;
    }
    return pause;
}
}

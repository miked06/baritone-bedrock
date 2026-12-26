#include "baritone/process/LoomProcess.h"

#include <format>

#include "baritone/Baritone.h"

namespace baritone {
namespace {
bool sameItem(const HotbarStack& a, const HotbarStack& b) {
    return a.name == b.name && a.damage == b.damage && a.enchantments == b.enchantments &&
           a.customName == b.customName;
}
bool isBanner(const std::string& name) { return name.ends_with("_banner") || name.ends_with(":banner"); }
bool isDye(const std::string& name) { return name.ends_with("_dye"); }
}  // namespace

void LoomProcess::start(BlockPos station, int bannerSlot, int dyeSlot, int patternSlot, int patternId, int repeats) {
    auto& p = baritone_.player();
    if (active_ || !p.valid() || p.containerOpen() || p.inventoryMovePending() ||
        bannerSlot < 0 || bannerSlot >= 36 || dyeSlot < 0 || dyeSlot >= 36 ||
        patternSlot < -1 || patternSlot >= 36 || bannerSlot == dyeSlot ||
        patternSlot == bannerSlot || patternSlot == dyeSlot ||
        patternId < -1 || patternId > 63 || repeats < 1 || repeats > 1024)
        throw std::invalid_argument("Choose distinct banner/dye(/pattern) slots 0..35, pattern id -1..63 and repeats 1..1024; close containers first");
    banner_ = p.hotbar(bannerSlot);
    dye_ = p.hotbar(dyeSlot);
    pattern_ = patternSlot >= 0 ? p.hotbar(patternSlot) : HotbarStack{};
    if (!isBanner(banner_.name))
        throw std::invalid_argument("The banner slot must hold a banner (e.g. white_banner)");
    if (!isDye(dye_.name))
        throw std::invalid_argument("The dye slot must hold a dye (e.g. red_dye)");
    if (patternSlot >= 0 && pattern_.empty())
        throw std::invalid_argument("The pattern slot must hold a pattern item");
    int free = 0;
    for (int i = 0; i < 36; ++i) free += p.hotbar(i).empty();
    if (free < 1) throw std::invalid_argument("Looming needs a free inventory slot for the result");
    station_ = station;
    origin_ = baritone_.playerFeet();
    bannerSlot_ = bannerSlot;
    dyeSlot_ = dyeSlot;
    patternSlot_ = patternSlot;
    patternId_ = patternId;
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

bool LoomProcess::isActive() { return active_ && !baritone_.pauser().paused(); }

void LoomProcess::onLostControl() {
    if (active_) baritone_.player().closeOwnedContainer();
    active_ = false;
}

std::optional<ContainerSlot> LoomProcess::slotFor(int kind) const {
    // Collections measured live on the loom screen (1.26.71): banner input
    // network 41, dye 42, pattern item 43, result 44 (matched by name).
    const char* collection = kind == 0 ? "loom_input_items"
                                       : kind == 1   ? "loom_dye_items"
                                       : kind == 2   ? "loom_material_items"
                                                     : "loom_result_items";
    for (const auto& slot : baritone_.player().containerSlots())
        if (!slot.playerInventory && slot.collection == collection && slot.slot == 0) return slot;
    return {};
}

std::optional<PathingCommand> LoomProcess::onTick(bool failed, bool safe) {
    if (!active_) return {};
    auto& p = baritone_.player();
    ++phaseTicks_;
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    auto fail = [&](std::string reason) -> std::optional<PathingCommand> {
        failure_ = std::move(reason);
        baritone_.logDirect(failure_ + "; inspect any items left in the loom inputs before retrying", true);
        onLostControl();
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    };
    if (failed || ++ticks_ > 20 * 60 * 10) return fail("Looming stopped: path failure or ten-minute deadline");
    if (phase_ == Phase::Return) {
        if (origin_.distSq(baritone_.playerFeet()) > 1)
            return PathingCommand{std::make_shared<GoalNear>(origin_, 1), PathingCommandType::RevalidateGoalAndPath};
        active_ = false;
        succeeded_ = true;
        baritone_.logDirect(std::format("Looming complete: {} pattern(s) applied", done_));
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    }
    if (phase_ == Phase::Close) {
        p.closeOwnedContainer();
        if (p.containerOpen() || p.inventoryMovePending()) {
            if (phaseTicks_ > 180) return fail("Loom interface did not close");
            return pause;
        }
        next(Phase::Return);
        return pause;
    }
    if (!p.ownedContainerReady()) {
        if (phase_ != Phase::Open) return fail("The loom interface closed during the operation");
        if (station_.distSq(baritone_.playerFeet()) > 9) {
            phaseTicks_ = 0;
            return PathingCommand{std::make_shared<GoalGetToBlock>(station_), PathingCommandType::RevalidateGoalAndPath};
        }
        if (!safe) return pause;
        if (phaseTicks_ > 200) return fail("Could not open the registered loom");
        p.openContainerAt(station_);
        return pause;
    }
    if (phase_ == Phase::Open) {
        auto banner = slotFor(0), dye = slotFor(1), result = slotFor(3);
        if (!banner || !dye || !result || (patternSlot_ >= 0 && !slotFor(2)))
            return fail("The registered block is not a supported loom interface");
        if (!banner->stack.empty() || !dye->stack.empty() || !result->stack.empty() ||
            (patternSlot_ >= 0 && !slotFor(2)->stack.empty()))
            return fail("Looming requires initially empty inputs");
        next(Phase::Banner);
        return pause;
    }
    if (phase_ == Phase::BannerReceipt || phase_ == Phase::DyeReceipt || phase_ == Phase::PatternReceipt) {
        if (p.transferState() == TransferState::Rejected) return fail(p.transferError());
        if (phaseTicks_ > 160) return fail("Loom input transfer was not confirmed; no repeated transfer was attempted");
        if (p.transferState() != TransferState::Accepted || p.inventoryMovePending()) return pause;
        const int kind = phase_ == Phase::BannerReceipt ? 0 : phase_ == Phase::DyeReceipt ? 1 : 2;
        auto target = slotFor(kind);
        const HotbarStack& expected = kind == 0 ? banner_ : kind == 1 ? dye_ : pattern_;
        if (!target || target->stack.count != 1 || !sameItem(target->stack, expected)) return pause;
        next(kind == 0 ? Phase::Dye : kind == 1 ? (patternSlot_ >= 0 ? Phase::Pattern : Phase::Select) : Phase::Select);
        return pause;
    }
    if (p.inventoryMovePending() || !safe) return pause;
    if (phase_ == Phase::Banner || phase_ == Phase::Dye || phase_ == Phase::Pattern) {
        const int kind = phase_ == Phase::Banner ? 0 : phase_ == Phase::Dye ? 1 : 2;
        const int invSlot = kind == 0 ? bannerSlot_ : kind == 1 ? dyeSlot_ : patternSlot_;
        const HotbarStack& expected = kind == 0 ? banner_ : kind == 1 ? dye_ : pattern_;
        const HotbarStack current = p.hotbar(invSlot);
        auto target = slotFor(kind);
        if (!target || !target->stack.empty() || !sameItem(current, expected) || current.count < 1)
            return fail("Loom inventory/input changed before submission");
        // Screen-path tap deposit (raw workstation transfers are unreliable).
        if (!p.tapLoomDeposit(invSlot, target->collection)) {
            if (phaseTicks_ < 200) return pause;
            return fail("Could not submit the loom input tap deposit");
        }
        next(kind == 0 ? Phase::BannerReceipt : kind == 1 ? Phase::DyeReceipt : Phase::PatternReceipt);
        return pause;
    }
    if (phase_ == Phase::Select) {
        // Built-in pattern selection is still being mapped; when a pattern id
        // was requested, select it, then wait for the result preview.
        if (patternId_ >= 0 && phaseTicks_ >= 6 && !p.selectLoomPattern(patternId_)) {
            if (phaseTicks_ > 120) return fail(std::format("Loom pattern {} could not be selected", patternId_));
            return pause;
        }
        auto result = slotFor(3);
        if (result && !result->stack.empty()) {
            expectedOutput_ = result->stack;
            next(Phase::Take);
            return pause;
        }
        if (phaseTicks_ > 160) return fail("No loom result appeared; check banner/dye/pattern combination");
        return pause;
    }
    if (phase_ == Phase::Take) {
        if (!takeSent_) {
            auto result = slotFor(3);
            if (!result || result->stack.empty()) {
                if (phaseTicks_ > 120) return fail("Loom result disappeared before it could be taken");
                return pause;
            }
            if (result->stack.name != expectedOutput_.name) return fail("Loom result changed before taking");
            int dest = -1;
            for (int i = 0; i < 36 && dest < 0; ++i)
                if (p.hotbar(i).empty()) dest = i;
            if (dest < 0) return fail("No free inventory slot for the loom result");
            if (!p.transferContainerItem(*result, {"player", dest, true, {}}, 1))
                return fail("Could not submit the loom result take");
            takeSent_ = true;
            takeSlot_ = dest;
            return pause;
        }
        if (p.transferState() == TransferState::Rejected) return fail(p.transferError());
        if (phaseTicks_ > 180) return fail("Loom result take was not confirmed");
        if (p.inventoryMovePending()) return pause;
        auto after = slotFor(3);
        const HotbarStack landed = p.hotbar(takeSlot_);
        if (!after || !after->stack.empty() || landed.name != expectedOutput_.name) return pause;
        ++done_;
        takeSent_ = false;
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
        const int nextBanner = findKind(banner_);
        const int nextDye = findKind(dye_);
        const int nextPattern = patternSlot_ >= 0 ? findKind(pattern_) : -1;
        if (nextBanner < 0 || nextDye < 0 || (patternSlot_ >= 0 && nextPattern < 0))
            return fail("Looming stopped early: no further banner/dye(/pattern) of the same kind in inventory");
        bannerSlot_ = nextBanner;
        dyeSlot_ = nextDye;
        patternSlot_ = patternSlot_ >= 0 ? nextPattern : -1;
        banner_ = p.hotbar(bannerSlot_);
        dye_ = p.hotbar(dyeSlot_);
        if (patternSlot_ >= 0) pattern_ = p.hotbar(patternSlot_);
        // A fresh deposit is needed only when the corresponding input emptied.
        if (auto b = slotFor(0); b && !b->stack.empty()) {
            if (auto d = slotFor(1); d && d->stack.empty()) next(Phase::Dye);
            else if (patternSlot_ >= 0 && slotFor(2)->stack.empty()) next(Phase::Pattern);
            else next(Phase::Select);
        } else {
            next(Phase::Banner);
        }
        return pause;
    }
    return pause;
}
}

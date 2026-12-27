#include "baritone/process/BrewProcess.h"

#include <format>

#include "baritone/Baritone.h"

namespace baritone {
namespace {
bool sameItem(const HotbarStack& a, const HotbarStack& b) {
    return a.name == b.name && a.damage == b.damage && a.enchantments == b.enchantments &&
           a.customName == b.customName;
}
// Any drinkable potion can be a brewing bottle (water -> effect -> splash...).
bool isBrewBottle(const HotbarStack& s) { return s.name == "minecraft:potion" || s.name == "minecraft:water_bottle"; }
bool isPotion(const HotbarStack& s) {
    return s.name == "minecraft:potion" || s.name == "minecraft:splash_potion" ||
           s.name == "minecraft:lingering_potion";
}
}  // namespace

void BrewProcess::start(BlockPos station, int fuelSlot, int ingredientSlot, int bottleSlot, int repeats) {
    auto& p = baritone_.player();
    if (active_ || !p.valid() || p.containerOpen() || p.inventoryMovePending() ||
        fuelSlot < 0 || fuelSlot >= 36 || ingredientSlot < 0 || ingredientSlot >= 36 ||
        bottleSlot < 0 || bottleSlot >= 36 || fuelSlot == ingredientSlot || bottleSlot == fuelSlot ||
        bottleSlot == ingredientSlot || repeats < 1 || repeats > 1024)
        throw std::invalid_argument("Choose distinct fuel/ingredient/bottle slots 0..35 and repeats 1..1024; close containers first");
    fuel_ = p.hotbar(fuelSlot);
    ingredient_ = p.hotbar(ingredientSlot);
    if (fuel_.name != "minecraft:blaze_powder")
        throw std::invalid_argument("The fuel slot must hold blaze powder");
    if (ingredient_.empty())
        throw std::invalid_argument("The ingredient slot must hold an item");
    // Bottles may be spread over several x1 stacks: queue up to 3 of the
    // first potion kind found (water bottles, or a drinkable potion for
    // later brewing stages such as weakness -> splash weakness).
    bottleQueue_.clear();
    int firstPotionData = 0;
    for (int i = 0; i < 36 && bottleQueue_.size() < 3; ++i) {
        const HotbarStack s = p.hotbar(i);
        if (!isBrewBottle(s)) continue;
        if (!bottleQueue_.empty() && s.potionData != firstPotionData) continue;
        if (bottleQueue_.empty()) firstPotionData = s.potionData;
        const int take = s.count < 3 - static_cast<int>(bottleQueue_.size()) ? s.count : 3 - static_cast<int>(bottleQueue_.size());
        for (int k = 0; k < take; ++k) bottleQueue_.push_back(i);
    }
    if (bottleQueue_.empty())
        throw std::invalid_argument("At least one inventory slot must hold water bottles");
    bottle_ = p.hotbar(bottleQueue_[0]);
    int free = 0;
    for (int i = 0; i < 36; ++i) free += p.hotbar(i).empty();
    if (free < 1) throw std::invalid_argument("Brewing needs a free inventory slot for the result");
    station_ = station;
    origin_ = baritone_.playerFeet();
    fuelSlot_ = fuelSlot;
    ingredientSlot_ = ingredientSlot;
    repeats_ = repeats;
    done_ = 0;
    ticks_ = phaseTicks_ = 0;
    bottleIndex_ = 0;
    bottleCount_ = 0;
    bottlesToTake_ = 0;
    takeIndex_ = 0;
    takeSlot_ = -1;
    takeSent_ = false;
    phase_ = Phase::Open;
    active_ = true;
    succeeded_ = false;
    failure_.clear();
}

bool BrewProcess::isActive() { return active_ && !baritone_.pauser().paused(); }

void BrewProcess::onLostControl() {
    if (active_) baritone_.player().closeOwnedContainer();
    active_ = false;
}

std::optional<ContainerSlot> BrewProcess::slotFor(int kind, int index) const {
    // Collections measured live on the brewing screen (1.26.71): fuel network
    // 11 slot 0, ingredient network 9 slot 0, bottles network 10 slots 0..2.
    const char* collection = kind == 0 ? "brewing_fuel_item" : kind == 1 ? "brewing_input_item" : "brewing_result_items";
    for (const auto& slot : baritone_.player().containerSlots())
        if (!slot.playerInventory && slot.collection == collection && slot.slot == index) return slot;
    return {};
}

std::optional<PathingCommand> BrewProcess::onTick(bool failed, bool safe) {
    if (!active_) return {};
    auto& p = baritone_.player();
    ++phaseTicks_;
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    auto fail = [&](std::string reason) -> std::optional<PathingCommand> {
        failure_ = std::move(reason);
        baritone_.logDirect(failure_ + "; inspect any items left in the brewing stand before retrying", true);
        onLostControl();
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    };
    if (failed || ++ticks_ > 20 * 60 * 10) return fail("Brewing stopped: path failure or ten-minute deadline");
    if (phase_ == Phase::Return) {
        if (origin_.distSq(baritone_.playerFeet()) > 1)
            return PathingCommand{std::make_shared<GoalNear>(origin_, 1), PathingCommandType::RevalidateGoalAndPath};
        active_ = false;
        succeeded_ = true;
        baritone_.logDirect(std::format("Brewing complete: {} batch(es) brewed", done_));
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    }
    if (phase_ == Phase::Close) {
        p.closeOwnedContainer();
        if (p.containerOpen() || p.inventoryMovePending()) {
            if (phaseTicks_ > 180) return fail("Brewing interface did not close");
            return pause;
        }
        next(Phase::Return);
        return pause;
    }
    if (!p.ownedContainerReady()) {
        if (phase_ != Phase::Open) return fail("The brewing interface closed during the operation");
        if (station_.distSq(baritone_.playerFeet()) > 9) {
            phaseTicks_ = 0;
            return PathingCommand{std::make_shared<GoalGetToBlock>(station_), PathingCommandType::RevalidateGoalAndPath};
        }
        if (!safe) return pause;
        if (phaseTicks_ > 200) return fail("Could not open the registered brewing stand");
        p.openContainerAt(station_);
        return pause;
    }
    if (phase_ == Phase::Open) {
        auto fuel = slotFor(0), ing = slotFor(1), b0 = slotFor(2, 0);
        if (!fuel || !ing || !b0 || !slotFor(2, 1) || !slotFor(2, 2))
            return fail("The registered block is not a supported brewing interface");
        if (!fuel->stack.empty() || !ing->stack.empty() || !b0->stack.empty() ||
            !slotFor(2, 1)->stack.empty() || !slotFor(2, 2)->stack.empty()) {
            // Container models can lag a few ticks after a previous batch;
            // give the reads a moment to settle before failing.
            if (phaseTicks_ < 200) return pause;
            return fail("Brewing requires initially empty inputs");
        }
        bottleCount_ = static_cast<int>(bottleQueue_.size());
        bottleIndex_ = 0;
        next(Phase::Fuel);
        return pause;
    }
    if (phase_ == Phase::FuelReceipt || phase_ == Phase::IngredientReceipt || phase_ == Phase::BottlesReceipt) {
        if (p.transferState() == TransferState::Rejected) return fail(p.transferError());
        if (phaseTicks_ > 160) return fail("Brewing input transfer was not confirmed; no repeated transfer was attempted");
        if (p.transferState() != TransferState::Accepted || p.inventoryMovePending()) return pause;
        // The server receipt has already reconciled the counts; the brewing
        // fuel/ingredient container models can read empty client-side right
        // after deposit, so acceptance is based on the receipt alone.
        if (phase_ == Phase::FuelReceipt) {
            next(Phase::Ingredient);
        } else if (phase_ == Phase::IngredientReceipt) {
            next(Phase::Bottles);
        } else {
            ++bottleIndex_;
            next(bottleIndex_ >= bottleCount_ ? Phase::WaitBrew : Phase::Bottles);
        }
        return pause;
    }
    if (p.inventoryMovePending() || !safe) return pause;
    if (phase_ == Phase::Fuel || phase_ == Phase::Ingredient || phase_ == Phase::Bottles) {
        const int kind = phase_ == Phase::Fuel ? 0 : phase_ == Phase::Ingredient ? 1 : 2;
        const int invSlot = kind == 0 ? fuelSlot_ : kind == 1 ? ingredientSlot_ : bottleQueue_[bottleIndex_];
        const HotbarStack& expected = kind == 0 ? fuel_ : kind == 1 ? ingredient_ : bottle_;
        const HotbarStack current = p.hotbar(invSlot);
        auto target = slotFor(kind, kind == 2 ? bottleIndex_ : 0);
        if (!target || !target->stack.empty() || !sameItem(current, expected) || current.count < 1)
            return fail("Brewing inventory/input changed before submission");
        // Screen-path tap deposit (raw workstation transfers are unreliable).
        if (!p.tapBrewDeposit(invSlot, target->collection, kind == 2 ? bottleIndex_ : 0)) {
            if (phaseTicks_ < 200) return pause;
            return fail("Could not submit the brewing input tap deposit");
        }
        next(kind == 0 ? Phase::FuelReceipt : kind == 1 ? Phase::IngredientReceipt : Phase::BottlesReceipt);
        return pause;
    }
    if (phase_ == Phase::WaitBrew) {
        bool allBrewed = bottleCount_ > 0;
        for (int i = 0; i < bottleCount_; ++i) {
            auto s = slotFor(2, i);
            // Brewed when the stack changed from the deposited bottle kind
            // (water data 0 -> effect, or drinkable -> splash by gunpowder).
            if (!s || s->stack.empty() || !isPotion(s->stack) ||
                (s->stack.name == bottle_.name && s->stack.potionData == bottle_.potionData))
                allBrewed = false;
        }
        if (allBrewed) {
            bottlesToTake_ = bottleCount_;
            takeIndex_ = 0;
            next(Phase::Take);
            return pause;
        }
        if (phaseTicks_ > 20 * 180) return fail("Brewing did not finish; check fuel/ingredient/bottle combination");
        return pause;
    }
    if (phase_ == Phase::Take) {
        if (takeIndex_ >= bottleCount_) {
            ++done_;
            bottlesToTake_ = 0;
            if (done_ >= repeats_) {
                next(Phase::Close);
                return pause;
            }
            const auto findKind = [&](const HotbarStack& proto, bool bottles) {
                for (int i = 0; i < 36; ++i) {
                    const HotbarStack s = p.hotbar(i);
                    if (s.empty()) continue;
                    if (bottles ? sameItem(s, proto) && isBrewBottle(s) && s.potionData == proto.potionData
                                : sameItem(s, proto))
                        return i;
                }
                return -1;
            };
            const int nextFuel = findKind(fuel_, false);
            const int nextIng = findKind(ingredient_, false);
            std::vector<int> nextQueue;
            for (int i = 0; i < 36 && nextQueue.size() < 3; ++i) {
                const HotbarStack s = p.hotbar(i);
                if (!isBrewBottle(s) || s.potionData != bottle_.potionData || !sameItem(s, bottle_)) continue;
                const int take = s.count < 3 - static_cast<int>(nextQueue.size()) ? s.count
                                                                                     : 3 - static_cast<int>(nextQueue.size());
                for (int k = 0; k < take; ++k) nextQueue.push_back(i);
            }
            if (nextFuel < 0 || nextIng < 0 || nextQueue.empty())
                return fail("Brewing stopped early: no further fuel/ingredient/bottles of the same kinds in inventory");
            fuelSlot_ = nextFuel;
            ingredientSlot_ = nextIng;
            bottleQueue_ = nextQueue;
            fuel_ = p.hotbar(fuelSlot_);
            ingredient_ = p.hotbar(ingredientSlot_);
            bottle_ = p.hotbar(bottleQueue_[0]);
            bottleCount_ = static_cast<int>(bottleQueue_.size());
            bottleIndex_ = 0;
            next(Phase::Fuel);
            return pause;
        }
        if (!takeSent_) {
            auto result = slotFor(2, takeIndex_);
            if (!result) return pause;
            // The result model can read empty for a few ticks after the
            // previous take; wait for the brewed potion to become readable
            // instead of skipping the slot.
            if (result->stack.empty()) {
                if (phaseTicks_ > 180) return fail("Potion disappeared before it could be taken");
                return pause;
            }
            int dest = -1;
            for (int i = 0; i < 36 && dest < 0; ++i)
                if (p.hotbar(i).empty()) dest = i;
            if (dest < 0) return fail("No free inventory slot for the brewed potion");
            if (!p.transferContainerItem(*result, {"player", dest, true, {}}, 1))
                return fail("Could not submit the potion take");
            takeSent_ = true;
            takeSlot_ = dest;
            return pause;
        }
        if (p.transferState() == TransferState::Rejected) return fail(p.transferError());
        if (phaseTicks_ > 180) return fail("Potion take was not confirmed");
        if (p.inventoryMovePending()) return pause;
        // The brewing result model can keep reading the taken stack briefly;
        // the reconciled receipt plus the landed potion confirm the take.
        const HotbarStack landed = p.hotbar(takeSlot_);
        if (p.transferState() != TransferState::Accepted || !isPotion(landed)) return pause;
        takeSent_ = false;
        takeSlot_ = -1;
        ++takeIndex_;
        phaseTicks_ = 0;
        return pause;
    }
    return pause;
}
}

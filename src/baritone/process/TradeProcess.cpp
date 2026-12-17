#include "baritone/process/TradeProcess.h"

#include <algorithm>
#include <format>

#include "baritone/Baritone.h"

namespace baritone {

void TradeProcess::start(int giveSlot, int giveCount, int maxTrades) {
    auto& player = baritone_.player();
    if (active_ || !player.valid() || player.containerOpen() || player.inventoryMovePending() || giveSlot < 0 ||
        giveSlot >= 36 || giveCount < 1 || giveCount > 64 || maxTrades < 1 || maxTrades > 512)
        throw std::invalid_argument("Choose an inventory slot with items, a count 1..64 and max trades 1..512; close containers first");
    giveItem_ = player.hotbar(giveSlot);
    if (giveItem_.empty()) throw std::invalid_argument("The give slot is empty");
    giveSlot_ = giveSlot;
    giveCount_ = std::min(giveCount, giveItem_.count);
    maxTrades_ = maxTrades;
    trades_ = 0;
    villagerId_ = 0;
    origin_ = baritone_.playerFeet();
    ticks_ = phaseTicks_ = 0;
    restoreSent_ = false;
    next(Phase::Interact);
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    inputSlot_.reset();
    outputSlot_.reset();
}

bool TradeProcess::isActive() { return active_ && !baritone_.pauser().paused(); }

void TradeProcess::onLostControl() {
    if (active_) baritone_.player().closeOwnedContainer();
    active_ = false;
}

std::string TradeProcess::displayName() const {
    return std::format("Trading: {} trade(s)", trades_);
}

std::string TradeProcess::slotListing() const {
    std::string out;
    for (const auto& slot : baritone_.player().containerSlots()) {
        if (slot.playerInventory) continue;
        if (!out.empty()) out += ", ";
        out += std::format("{}#{}({} x{})", slot.collection, slot.slot, slot.stack.name, slot.stack.count);
    }
    return out.empty() ? std::string("(no container slots)") : out;
}

bool TradeProcess::discoverSlots() {
    auto& player = baritone_.player();
    std::vector<ContainerSlot> trade;
    for (const auto& slot : player.containerSlots())
        if (!slot.playerInventory && slot.collection.find("trade") != std::string::npos) trade.push_back(slot);
    if (trade.empty()) return false;
    std::ranges::sort(trade, [](const ContainerSlot& a, const ContainerSlot& b) {
        return a.slot != b.slot ? a.slot < b.slot : a.collection < b.collection;
    });
    inputSlot_ = trade.front();
    for (const auto& slot : trade)
        if (!(slot.collection == inputSlot_->collection && slot.slot == inputSlot_->slot)) outputSlot_ = slot;
    return inputSlot_.has_value();
}

std::optional<ContainerSlot> TradeProcess::findTradeSlot(const ContainerSlot& wanted) const {
    for (const auto& slot : baritone_.player().containerSlots())
        if (!slot.playerInventory && slot.collection == wanted.collection && slot.slot == wanted.slot) return slot;
    return std::nullopt;
}

std::optional<PathingCommand> TradeProcess::onTick(bool failed, bool safe) {
    if (!active_) return {};
    auto& player = baritone_.player();
    ++phaseTicks_;
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    auto finish = [&](bool ok, std::string message) -> std::optional<PathingCommand> {
        if (!message.empty()) baritone_.logDirect(message, !ok);
        if (!ok) failure_ = message;
        succeeded_ = ok;
        active_ = false;
        player.closeOwnedContainer();
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    };
    if (failed || ++ticks_ > 20 * 60 * 10) return finish(false, "Trading stopped: path failure or ten-minute deadline");

    if (phase_ == Phase::Return) {
        if (origin_.distSq(baritone_.playerFeet()) > 1)
            return PathingCommand{std::make_shared<GoalNear>(origin_, 1), PathingCommandType::RevalidateGoalAndPath};
        return finish(trades_ > 0, std::format("Trading complete: {} trade(s) made", trades_));
    }
    if (phase_ == Phase::Close) {
        player.closeOwnedContainer();
        if (player.containerOpen() || player.inventoryMovePending()) {
            if (phaseTicks_ > 180) return finish(false, "The trade screen did not close");
            return pause;
        }
        next(Phase::Return);
        return pause;
    }
    if (phase_ == Phase::Interact) {
        if (player.ownedContainerReady()) {
            if (phaseTicks_ < 4) return pause;
            if (!discoverSlots()) return finish(false, "Unrecognized trade screen layout. Container slots: " + slotListing());
            next(Phase::Give);
            return pause;
        }
        const EntityInfo* villager = nullptr;
        double best = 1e18;
        for (const auto& entity : player.entities()) {
            if (entity.isItem || entity.isPlayer || entity.baby.value_or(false)) continue;
            if (entity.type.find("villager") == std::string::npos) continue;
            const double distance = (entity.position - player.position()).lengthSq();
            if (distance < best) {
                best = distance;
                villager = &entity;
            }
        }
        if (!villager) {
            if (phaseTicks_ > 200) return finish(false, "No villager found nearby; stand next to one and retry");
            return pause;
        }
        villagerId_ = villager->id;
        if (best > 9.0) {
            const BlockPos target{static_cast<int>(std::floor(villager->position.x)),
                                  static_cast<int>(std::floor(villager->position.y)),
                                  static_cast<int>(std::floor(villager->position.z))};
            return PathingCommand{std::make_shared<GoalNear>(target, 2), PathingCommandType::RevalidateGoalAndPath};
        }
        if (!safe) return pause;
        if (phaseTicks_ > 400) return finish(false, "The villager trade screen never opened; face the villager and retry");
        player.interactEntity(villagerId_);
        return pause;
    }
    if (phase_ == Phase::GiveReceipt || phase_ == Phase::TakeReceipt) {
        if (player.transferState() == TransferState::Rejected) return finish(false, player.transferError());
        if (phaseTicks_ > 160) return finish(false, "Trade transfer was not confirmed");
        if (player.transferState() != TransferState::Accepted || player.inventoryMovePending()) return pause;
        if (phase_ == Phase::GiveReceipt) {
            const auto input = inputSlot_ ? findTradeSlot(*inputSlot_) : std::nullopt;
            if (!input || input->stack.count != sentCount_) return pause;
            next(Phase::WaitOutput);
            return pause;
        }
        // TakeReceipt: the output slot must be empty now.
        const auto output = outputSlot_ ? findTradeSlot(*outputSlot_) : std::nullopt;
        if (!output || !output->stack.empty()) return pause;
        ++trades_;
        baritone_.logDirect(std::format("Trade {} complete ({} so far)", trades_, trades_));
        if (trades_ >= maxTrades_ || player.countItem(giveItem_.name) <= 0) {
            next(Phase::Close);
            return pause;
        }
        next(Phase::Give);
        return pause;
    }
    if (phase_ == Phase::WaitOutput) {
        // Refine the output slot: any trade slot (not the input) holding a new item.
        if (inputSlot_) {
            for (const auto& slot : player.containerSlots()) {
                if (slot.playerInventory || slot.collection.find("trade") == std::string::npos) continue;
                if (slot.collection == inputSlot_->collection && slot.slot == inputSlot_->slot) continue;
                if (!slot.stack.empty() && slot.stack.name != giveItem_.name) {
                    outputSlot_ = slot;
                    next(Phase::Take);
                    return pause;
                }
            }
        }
        if (phaseTicks_ > 140) {  // offer exhausted or needs a second input: take inputs back and stop
            restoreSent_ = false;
            next(Phase::Restore);
            return pause;
        }
        return pause;
    }
    if (phase_ == Phase::Restore) {
        const auto input = inputSlot_ ? findTradeSlot(*inputSlot_) : std::nullopt;
        if (!input || input->stack.empty()) {
            next(Phase::Close);
            return pause;
        }
        if (player.transferState() == TransferState::Rejected) return finish(false, player.transferError());
        if (phaseTicks_ > 180) return finish(false, "Taking the trade inputs back was not confirmed");
        if (!restoreSent_) {
            if (player.inventoryMovePending() || !safe) return pause;
            takeSlot_ = player.hotbar(giveSlot_).empty() ? giveSlot_ : -1;
            if (takeSlot_ < 0)
                for (int slot = 0; slot < 36; ++slot)
                    if (player.hotbar(slot).empty()) { takeSlot_ = slot; break; }
            if (takeSlot_ < 0) return finish(false, "No empty slot to take the trade inputs back into");
            const HotbarStack targetStack = player.hotbar(takeSlot_);
            if (!player.transferContainerItem(*input, {"player", takeSlot_, true, targetStack}, input->stack.count))
                return finish(false, "Could not take the trade inputs back");
            restoreSent_ = true;
        }
        return pause;
    }
    if (player.inventoryMovePending() || !safe) return pause;
    if (phase_ == Phase::Give) {
        const HotbarStack current = player.hotbar(giveSlot_);
        if (current.name != giveItem_.name || current.empty()) {
            next(Phase::Close);
            return pause;
        }
        const auto input = inputSlot_ ? findTradeSlot(*inputSlot_) : std::nullopt;
        if (!input) return finish(false, "Trade input slot disappeared; inspect the open screen");
        inputSlot_ = input;
        sentCount_ = std::min(giveCount_, current.count);
        if (!input->stack.empty() && input->stack.name == giveItem_.name)
            sentCount_ = std::min(sentCount_, 64 - input->stack.count);
        if (sentCount_ <= 0 || (!input->stack.empty() && input->stack.name != giveItem_.name)) {
            restoreSent_ = false;
            next(Phase::Restore);
            return pause;
        }
        if (!player.transferContainerItem({"player", giveSlot_, true, current}, *input, sentCount_))
            return finish(false, "Could not submit the trade input");
        next(Phase::GiveReceipt);
        return pause;
    }
    if (phase_ == Phase::Take) {
        takeSlot_ = -1;
        for (int slot = 0; slot < 36; ++slot)
            if (player.hotbar(slot).empty()) { takeSlot_ = slot; break; }
        if (takeSlot_ < 0) return finish(false, "No empty inventory slot for the trade output");
        const auto output = outputSlot_ ? findTradeSlot(*outputSlot_) : std::nullopt;
        if (!output || output->stack.empty()) return finish(false, "Trade output disappeared before taking it");
        outputSlot_ = output;
        const HotbarStack targetStack = player.hotbar(takeSlot_);
        if (!player.transferContainerItem(*output, {"player", takeSlot_, true, targetStack}, output->stack.count))
            return finish(false, "Could not submit taking the trade output");
        next(Phase::TakeReceipt);
        return pause;
    }
    return pause;
}

}  // namespace baritone

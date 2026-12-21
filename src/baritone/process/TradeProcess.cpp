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
    attemptStart_ = -1;
    triedVillagers_.clear();
    origin_ = baritone_.playerFeet();
    ticks_ = phaseTicks_ = 0;
    tier_ = index_ = -1;
    buyCount_ = 0;
    createResultTried_ = false;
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
    for (const auto& slot : trade) {
        if (slot.collection == "trade2_ingredient1_item") inputSlot_ = slot;
        else if (slot.collection == "trade2_result_item") outputSlot_ = slot;
    }
    if (inputSlot_ && outputSlot_) return true;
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
            next(Phase::Select);
            return pause;
        }
        if (player.containerOpen()) {  // opened by our interact: adopt it so transfers/navigation treat it as ours
            player.adoptOpenContainer();
            return pause;
        }
        // Villager identifiers are unreliable on this build (empty for most
        // actors); the numeric type id 16778099 is the villager_v2 template
        // measured in game. Try candidates nearest-first and blacklist any
        // that does not open a trade screen.
        const EntityInfo* villager = nullptr;
        double best = 1e18;
        for (const auto& entity : player.entities()) {
            if (entity.isItem || entity.isPlayer || entity.baby.value_or(false)) continue;
            const bool isVillager = entity.type.find("villager") != std::string::npos || entity.typeId == 16778099;
            if (!isVillager) continue;
            if (std::ranges::find(triedVillagers_, entity.id) != triedVillagers_.end()) continue;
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
        if (villagerId_ != villager->id) {
            villagerId_ = villager->id;
            attemptStart_ = phaseTicks_;
        }
        if (best > 9.0) {
            const BlockPos target{static_cast<int>(std::floor(villager->position.x)),
                                  static_cast<int>(std::floor(villager->position.y)),
                                  static_cast<int>(std::floor(villager->position.z))};
            return PathingCommand{std::make_shared<GoalNear>(target, 2), PathingCommandType::RevalidateGoalAndPath};
        }
        if (!safe) return pause;
        if (phaseTicks_ > 600) return finish(false, "The villager trade screen never opened; face the villager and retry");
        if (attemptStart_ >= 0 && phaseTicks_ - attemptStart_ > 120) {
            triedVillagers_.push_back(villagerId_);
            villagerId_ = 0;
            attemptStart_ = -1;
            return pause;
        }
        player.interactEntity(villagerId_);
        return pause;
    }
    if (phase_ == Phase::Select) {
        if (!safe) return pause;
        if (player.selectTradeOffer(giveItem_.name, tier_, index_, buyCount_)) {
            baritone_.logDirect(std::format("Selected trade offer tier {} index {} (buy {} x{})", tier_, index_, giveItem_.name, buyCount_));
            next(Phase::Give);
            return pause;
        }
        if (phaseTicks_ > 100)
            return finish(false, std::format("No trade offer buys {} (single-ingredient offers only); slots: {}", giveItem_.name, slotListing()));
        return pause;  // controller/models may still be populating
    }
    if (phase_ == Phase::PerformReceipt) {
        if (player.tradeState() == TransferState::Rejected) return finish(false, player.tradeError());
        if (phaseTicks_ > 180) return finish(false, "Trade execution was not confirmed by the server");
        if (player.tradeState() != TransferState::Accepted) return pause;
        const auto output = outputSlot_ ? findTradeSlot(*outputSlot_) : std::nullopt;
        if (output && !output->stack.empty()) {
            outputSlot_ = output;
            next(Phase::Take);
            return pause;
        }
        // The created output may land directly in the inventory predictive
        // container instead of the result model slot; inputs being consumed
        // after an accepted trade request means the trade happened.
        const auto input = inputSlot_ ? findTradeSlot(*inputSlot_) : std::nullopt;
        if (input && input->stack.empty()) {
            ++trades_;
            baritone_.logDirect(std::format("Trade {} complete ({} so far)", trades_, trades_));
            if (trades_ >= maxTrades_ || player.countItem(giveItem_.name) <= 0) {
                next(Phase::Close);
                return pause;
            }
            next(Phase::Give);
            return pause;
        }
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
        if (phaseTicks_ == 30 && !createResultTried_ && inputSlot_) {
            // Rebuild the result preview from the deposited ingredient.
            player.tradeCreateResult(inputSlot_->collection);
            createResultTried_ = true;
        }
        // Refine the output slot: any trade slot (not the input) holding a new item.
        if (inputSlot_) {
            for (const auto& slot : player.containerSlots()) {
                if (slot.playerInventory || slot.collection.find("trade") == std::string::npos) continue;
                if (slot.collection == inputSlot_->collection && slot.slot == inputSlot_->slot) continue;
                if (!slot.stack.empty() && slot.stack.name != giveItem_.name) {
                    outputSlot_ = slot;
                    next(Phase::Perform);
                    return pause;
                }
            }
        }
        if (phaseTicks_ > 60) {  // attempt execution even without a visible preview
            next(Phase::Perform);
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
    if (phase_ == Phase::Perform) {
        if (!player.performTrade(tier_, index_))
            return finish(false, player.tradeError().empty() ? "The trade screen produced no trade request (offer unavailable or inputs missing)" : player.tradeError());
        next(Phase::PerformReceipt);
        return pause;
    }
    if (phase_ == Phase::Give) {
        const HotbarStack current = player.hotbar(giveSlot_);
        if (current.name != giveItem_.name || current.empty()) {
            next(Phase::Close);
            return pause;
        }
        const auto input = inputSlot_ ? findTradeSlot(*inputSlot_) : std::nullopt;
        if (!input) return finish(false, "Trade input slot disappeared; inspect the open screen");
        inputSlot_ = input;
        const int desired = buyCount_ > 0 ? buyCount_ : giveCount_;
        sentCount_ = std::min(desired, current.count);
        if (!input->stack.empty() && input->stack.name == giveItem_.name)
            sentCount_ = std::min(sentCount_, desired - input->stack.count);
        if (sentCount_ <= 0 || (!input->stack.empty() && input->stack.name != giveItem_.name)) {
            if (sentCount_ <= 0 && !input->stack.empty() && input->stack.name == giveItem_.name && input->stack.count >= desired) {
                next(Phase::WaitOutput);
                return pause;
            }
            restoreSent_ = false;
            next(Phase::Restore);
            return pause;
        }
        createResultTried_ = false;
        // Screen-path tap deposit: a raw transfer reaches the slot but the
        // server never builds the offer preview / accepts execution from it.
        if (!player.tapTradeDeposit(giveSlot_, input->collection, sentCount_))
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

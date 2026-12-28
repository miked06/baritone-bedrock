#include "baritone/process/EnchantProcess.h"

#include <algorithm>
#include <format>

#include "baritone/Baritone.h"

namespace baritone {

void EnchantProcess::start(BlockPos station, int itemSlot, int lapisSlot, int option) {
    auto& player = baritone_.player();
    if (active_ || !player.valid() || player.containerOpen() || player.inventoryMovePending() || itemSlot < 0 ||
        itemSlot >= 36 || lapisSlot < 0 || lapisSlot >= 36 || itemSlot == lapisSlot || option < 1 || option > 3)
        throw std::invalid_argument("Choose two distinct inventory slots 0..35 and an option 1..3; close containers first");
    item_ = player.hotbar(itemSlot);
    lapis_ = player.hotbar(lapisSlot);
    if (item_.empty()) throw std::invalid_argument("The item slot is empty");
    if (lapis_.name != "minecraft:lapis_lazuli" || lapis_.count < option)
        throw std::invalid_argument("The lapis slot must hold lapis lazuli for the chosen option");
    int freeSlots = 0;
    for (int slot = 0; slot < 36; ++slot) freeSlots += player.hotbar(slot).empty();
    if (freeSlots < 1) throw std::invalid_argument("Enchanting needs an empty inventory slot to take the result into");
    station_ = station;
    origin_ = baritone_.playerFeet();
    itemSlot_ = itemSlot;
    lapisSlot_ = lapisSlot;
    option_ = option;
    lapisCount_ = option;
    ticks_ = phaseTicks_ = 0;
    optionsHeld_ = false;
    next(Phase::Open);
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    itemInput_.reset();
    lapisInput_.reset();
}

bool EnchantProcess::isActive() { return active_ && !baritone_.pauser().paused(); }

void EnchantProcess::onLostControl() {
    if (optionsHeld_) {
        baritone_.player().setEnchantOptionHold(false);
        optionsHeld_ = false;
    }
    if (active_) baritone_.player().closeOwnedContainer();
    active_ = false;
}

std::string EnchantProcess::slotListing() const {
    std::string out;
    for (const auto& slot : baritone_.player().containerSlots()) {
        if (slot.playerInventory) continue;
        if (!out.empty()) out += ", ";
        out += std::format("{}#{}({} x{})", slot.collection, slot.slot, slot.stack.name, slot.stack.count);
    }
    return out.empty() ? std::string("(no container slots)") : out;
}

bool EnchantProcess::discoverInputs() {
    itemInput_.reset();
    lapisInput_.reset();
    const auto slots = baritone_.player().containerSlots();
    for (const auto& slot : slots) {
        if (slot.playerInventory) continue;
        if (!itemInput_ && slot.collection == "enchanting_input_items") itemInput_ = slot;
        else if (!lapisInput_ && slot.collection == "enchanting_lapis_items") lapisInput_ = slot;
    }
    if (!itemInput_ || !lapisInput_) {
        for (const auto& slot : slots) {
            if (slot.playerInventory || slot.slot != 0) continue;
            if (!itemInput_ && slot.collection.find("enchant") != std::string::npos &&
                slot.collection.find("input") != std::string::npos)
                itemInput_ = slot;
            else if (!lapisInput_ && slot.collection.find("lapis") != std::string::npos)
                lapisInput_ = slot;
        }
    }
    return itemInput_.has_value() && lapisInput_.has_value();
}

std::optional<ContainerSlot> EnchantProcess::findSlot(const ContainerSlot& wanted) const {
    for (const auto& slot : baritone_.player().containerSlots())
        if (!slot.playerInventory && slot.collection == wanted.collection && slot.slot == wanted.slot) return slot;
    return std::nullopt;
}

std::optional<PathingCommand> EnchantProcess::onTick(bool failed, bool safe) {
    if (!active_) return {};
    auto& player = baritone_.player();
    ++phaseTicks_;
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    auto fail = [&](std::string reason) -> std::optional<PathingCommand> {
        failure_ = std::move(reason);
        baritone_.logDirect(failure_, true);
        onLostControl();
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    };
    if (failed || ++ticks_ > 20 * 60 * 10) return fail("Enchanting stopped: path failure or ten-minute deadline");

    if (phase_ == Phase::Return) {
        if (origin_.distSq(baritone_.playerFeet()) > 1)
            return PathingCommand{std::make_shared<GoalNear>(origin_, 1), PathingCommandType::RevalidateGoalAndPath};
        active_ = false;
        succeeded_ = true;
        baritone_.logDirect("Enchanting complete");
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    }
    if (phase_ == Phase::Close) {
        player.closeOwnedContainer();
        if (player.containerOpen() || player.inventoryMovePending()) {
            if (phaseTicks_ > 180) return fail("The enchanting table did not close; inspect the open screen");
            return pause;
        }
        next(Phase::Return);
        return pause;
    }
    if (!player.ownedContainerReady()) {
        if (phase_ != Phase::Open) return fail("The enchanting table interface closed during the operation");
        if (station_.distSq(baritone_.playerFeet()) > 9) {
            phaseTicks_ = 0;
            return PathingCommand{std::make_shared<GoalGetToBlock>(station_), PathingCommandType::RevalidateGoalAndPath};
        }
        if (!safe) return pause;
        if (phaseTicks_ > 200) {
            const std::string& reason = player.transferError();
            return fail("Could not open the enchanting table" +
                        (reason.empty() ? std::string("; check reach and line of sight") : ": " + reason));
        }
        player.openContainerAt(station_);
        return pause;
    }
    if (phase_ == Phase::Open) {
        if (phaseTicks_ < 4) return pause;
        if (!discoverInputs()) {
            if (phaseTicks_ > 140)
                return fail("Unrecognized enchanting table layout. Container slots: " + slotListing());
            return pause;  // models may still be populating
        }
        if (!itemInput_->stack.empty() || !lapisInput_->stack.empty())
            return fail("Enchanting table inputs are not empty; take the items out first");
        next(Phase::Item);
        return pause;
    }
    if (phase_ == Phase::ItemReceipt || phase_ == Phase::LapisReceipt) {
        if (player.transferState() == TransferState::Rejected) return fail(player.transferError());
        if (phaseTicks_ > 160) return fail("Enchanting input transfer was not confirmed");
        if (player.transferState() != TransferState::Accepted || player.inventoryMovePending()) return pause;
        const bool lapisPhase = phase_ == Phase::LapisReceipt;
        const auto current = findSlot(lapisPhase ? *lapisInput_ : *itemInput_);
        if (!current) return pause;
        const int expected = lapisPhase ? lapisCount_ : 1;
        const std::string& expectedName = lapisPhase ? lapis_.name : item_.name;
        if (current->stack.count != expected || current->stack.name != expectedName) return pause;
        if (lapisPhase) {
            // Arm the recalculateOptions guard: the server's EnchantOptions
            // packet fills the model next, and the guard makes every
            // recalculation preserve that list until we consume it.
            optionsHeld_ = player.setEnchantOptionHold(true);
        }
        next(lapisPhase ? Phase::Choose : Phase::Lapis);
        return pause;
    }
    if (player.inventoryMovePending() || !safe) return pause;
    if (phase_ == Phase::Item || phase_ == Phase::Lapis) {
        if (phaseTicks_ < 12) return pause;  // let the screen models sync before the first transfer
        const bool lapisPhase = phase_ == Phase::Lapis;
        const int slotIndex = lapisPhase ? lapisSlot_ : itemSlot_;
        const HotbarStack current = player.hotbar(slotIndex);
        const auto& targetBase = lapisPhase ? *lapisInput_ : *itemInput_;
        ContainerSlot target = targetBase;
        if (current.name != (lapisPhase ? lapis_.name : item_.name) || !targetBase.stack.empty())
            return fail("Inventory or enchanting input changed before submission");
        bool sent = false;
        try {
            // Screen-path deposit (handlePlaceAll tap): a raw transfer makes
            // the server accept the item but never generate its EnchantOptions
            // list, so the option choice below would have nothing to pick.
            sent = player.tapEnchantDeposit(slotIndex, target.collection, lapisPhase ? lapisCount_ : 1);
        } catch (const std::exception&) {
            sent = false;
        }
        if (!sent) return fail("Could not submit the enchanting input transfer");
        next(lapisPhase ? Phase::LapisReceipt : Phase::ItemReceipt);
        return pause;
    }
    if (phase_ == Phase::Choose) {
        if (player.enchantState() == TransferState::Rejected) return fail(player.enchantError());
        // Poll the server-provided option list every tick: the bot tick runs
        // before the screen tick inside the level tick, so acting the moment
        // the EnchantOptions packet has filled the model wins the race
        // against the screen tick's recalculation, which would clear it.
        // (Holding the recalculation guard bytes across ticks crashes the
        // game; a locally recomputed list is refused by the server.)
        if (player.enchantOptionCount() >= option_) {
            if (optionsHeld_) {
                player.setEnchantOptionHold(false);
                optionsHeld_ = false;
            }
            if (!player.performEnchant(option_))
                return fail("The enchanting table produced no enchantment request (the option may lack lapis or XP). Slots: " + slotListing());
            next(Phase::Result);
            return pause;
        }
        if (phaseTicks_ > 200)
            return fail("The enchanting table never offered the requested option (server options packet not received); inspect lapis, XP level and bookshelves. Slots: " + slotListing());
        return pause;
    }
    if (phase_ == Phase::Result) {
        if (player.enchantState() == TransferState::Rejected) return fail(player.enchantError());
        if (phaseTicks_ > 180) return fail("Enchanting was not confirmed");
        if (player.enchantState() != TransferState::Accepted) return pause;
        const auto current = findSlot(*itemInput_);
        if (!current || current->stack.empty()) return pause;
        const bool enchanted = !current->stack.enchantments.empty() || current->stack.efficiency > 0;
        if (!enchanted && phaseTicks_ < 60) return pause;  // updated input may still be arriving; empty options leave it unchanged
        takeSlot_ = player.hotbar(itemSlot_).empty() ? itemSlot_ : -1;
        if (takeSlot_ < 0)
            for (int slot = 0; slot < 36; ++slot)
                if (player.hotbar(slot).empty()) { takeSlot_ = slot; break; }
        if (takeSlot_ < 0) return fail("No empty inventory slot to take the enchanted item into");
        if (!player.transferContainerItem(*current, {"player", takeSlot_, true, player.hotbar(takeSlot_)}, current->stack.count))
            return fail("Could not submit taking the enchanted item");
        next(Phase::TakeReceipt);
        return pause;
    }
    if (phase_ == Phase::TakeReceipt) {
        if (player.transferState() == TransferState::Rejected) return fail(player.transferError());
        if (phaseTicks_ > 180) return fail("Taking the enchanted item was not confirmed");
        if (player.transferState() != TransferState::Accepted || player.inventoryMovePending()) return pause;
        const HotbarStack taken = player.hotbar(takeSlot_);
        if (taken.name != item_.name || taken.empty()) return pause;
        baritone_.logDirect(std::format("Enchanted {} (option {}): {} enchantment(s)", taken.name, option_, taken.enchantments.size()));
        next(Phase::Close);
        return pause;
    }
    return pause;
}

}  // namespace baritone

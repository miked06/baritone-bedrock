#include "baritone/process/SmithProcess.h"

#include <format>

#include "baritone/Baritone.h"

namespace baritone {
namespace {
// Smithing result preview (the server-computed output shown in the result
// slot): it must consume exactly one material and one input (and template).
bool sameItem(const HotbarStack& a, const HotbarStack& b) {
    return a.name == b.name && a.damage == b.damage && a.enchantments == b.enchantments &&
           a.customName == b.customName;
}
}  // namespace

void SmithProcess::start(BlockPos station, int inputSlot, int materialSlot, int templateSlot, int repeats) {
    auto& p = baritone_.player();
    if (active_ || !p.valid() || p.containerOpen() || p.inventoryMovePending() ||
        inputSlot < 0 || inputSlot >= 36 || materialSlot < 0 || materialSlot >= 36 ||
        templateSlot < -1 || templateSlot >= 36 || inputSlot == materialSlot ||
        templateSlot == inputSlot || templateSlot == materialSlot || repeats < 1 || repeats > 64)
        throw std::invalid_argument("Choose distinct input/material(/template) slots 0..35 and repeats 1..64; close containers first");
    input_ = p.hotbar(inputSlot);
    material_ = p.hotbar(materialSlot);
    template_ = templateSlot >= 0 ? p.hotbar(templateSlot) : HotbarStack{};
    if (input_.empty() || material_.empty() || (templateSlot >= 0 && template_.empty()))
        throw std::invalid_argument("Input, material (and template) slots must all hold an item");
    int free = 0;
    for (int i = 0; i < 36; ++i) free += p.hotbar(i).empty();
    if (free < 1) throw std::invalid_argument("Smithing needs a free inventory slot for the result");
    station_ = station;
    origin_ = baritone_.playerFeet();
    inputSlot_ = inputSlot;
    materialSlot_ = materialSlot;
    templateSlot_ = templateSlot;
    repeats_ = repeats;
    done_ = 0;
    takeSlot_ = -1;
    ticks_ = phaseTicks_ = 0;
    phase_ = Phase::Open;
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    expectedOutput_ = {};
    expectedResultName_.clear();
}

bool SmithProcess::isActive() { return active_ && !baritone_.pauser().paused(); }

void SmithProcess::onLostControl() {
    if (active_) baritone_.player().closeOwnedContainer();
    active_ = false;
}

std::optional<ContainerSlot> SmithProcess::slotFor(int kind) const {
    // Collections measured live on the smithing screen (1.26.71), matched by
    // name: the containerSlots() view lists each collection separately at
    // slot 0 (input network 3, material 4, template 61, result 5), while the
    // server receipts report shared-UI slots 51/52/... handled in
    // Containers.cpp. The tap deposits target the dedicated collections.
    const char* collection = kind == 0 ? "smithing_table_input_items"
                                       : kind == 1   ? "smithing_table_material_items"
                                       : kind == 2   ? "smithing_table_template_items"
                                                     : "smithing_table_result_items";
    for (const auto& slot : baritone_.player().containerSlots())
        if (!slot.playerInventory && slot.collection == collection && slot.slot == 0) return slot;
    return {};
}



std::optional<PathingCommand> SmithProcess::onTick(bool failed, bool safe) {
    if (!active_) return {};
    auto& p = baritone_.player();
    ++phaseTicks_;
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    auto fail = [&](std::string reason) -> std::optional<PathingCommand> {
        failure_ = std::move(reason);
        baritone_.logDirect(failure_ + "; inspect any items left in the smithing inputs before retrying", true);
        onLostControl();
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    };
    if (failed || ++ticks_ > 20 * 60 * 10) return fail("Smithing stopped: path failure or ten-minute deadline");
    if (phase_ == Phase::Return) {
        if (origin_.distSq(baritone_.playerFeet()) > 1)
            return PathingCommand{std::make_shared<GoalNear>(origin_, 1), PathingCommandType::RevalidateGoalAndPath};
        active_ = false;
        succeeded_ = true;
        baritone_.logDirect(std::format("Smithing complete: {} upgrade(s) confirmed", done_));
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    }
    if (phase_ == Phase::Close) {
        p.closeOwnedContainer();
        if (p.containerOpen() || p.inventoryMovePending()) {
            if (phaseTicks_ > 180) return fail("Smithing interface did not close");
            return pause;
        }
        next(Phase::Return);
        return pause;
    }
    if (!p.ownedContainerReady()) {
        if (phase_ != Phase::Open) return fail("The smithing interface closed during the operation");
        if (station_.distSq(baritone_.playerFeet()) > 9) {
            phaseTicks_ = 0;
            return PathingCommand{std::make_shared<GoalGetToBlock>(station_), PathingCommandType::RevalidateGoalAndPath};
        }
        if (!safe) return pause;
        if (phaseTicks_ > 200) return fail("Could not open the registered smithing table");
        p.openContainerAt(station_);
        return pause;
    }
    if (phase_ == Phase::Open) {
        auto inSlot = slotFor(0), matSlot = slotFor(1), resSlot = slotFor(3);
        if (!inSlot || !matSlot || !resSlot || (templateSlot_ >= 0 && !slotFor(2)))
            return fail("The registered block is not a supported smithing interface");
        if (!inSlot->stack.empty() || !matSlot->stack.empty() || !resSlot->stack.empty() ||
            (templateSlot_ >= 0 && !slotFor(2)->stack.empty()))
            return fail("Smithing requires initially empty inputs");
        next(Phase::Input);
        return pause;
    }
    if (phase_ == Phase::InputReceipt || phase_ == Phase::MaterialReceipt || phase_ == Phase::TemplateReceipt) {
        if (p.transferState() == TransferState::Rejected) return fail(p.transferError());
        if (phaseTicks_ > 160) return fail("Smithing input transfer was not confirmed; no repeated transfer was attempted");
        if (p.transferState() != TransferState::Accepted || p.inventoryMovePending()) return pause;
        const int kind = phase_ == Phase::InputReceipt ? 0 : phase_ == Phase::MaterialReceipt ? 1 : 2;
        auto target = slotFor(kind);
        const HotbarStack& expected = kind == 0 ? input_ : kind == 1 ? material_ : template_;
        if (!target || target->stack.count != 1 || !sameItem(target->stack, expected)) return pause;
        next(kind == 0 ? Phase::Material : kind == 1 ? (templateSlot_ >= 0 ? Phase::Template : Phase::Preview)
                                                     : Phase::Preview);
        return pause;
    }
    if (p.inventoryMovePending() || !safe) return pause;
    if (phase_ == Phase::Input || phase_ == Phase::Material || phase_ == Phase::Template) {
        const int kind = phase_ == Phase::Input ? 0 : phase_ == Phase::Material ? 1 : 2;
        const int invSlot = kind == 0 ? inputSlot_ : kind == 1 ? materialSlot_ : templateSlot_;
        const HotbarStack& expected = kind == 0 ? input_ : kind == 1 ? material_ : template_;
        const HotbarStack current = p.hotbar(invSlot);
        auto target = slotFor(kind);
        if (!target || !target->stack.empty() || !sameItem(current, expected) || current.count < 1)
            return fail("Smithing inventory/input changed before submission");
        // Screen-path tap deposit: raw transfers to the smithing inputs are
        // rejected by the server (result 55, measured live). Taps target the
        // dedicated collections (slot 0 of each).
        if (!p.tapSmithDeposit(invSlot, target->collection, 1, 0)) {
            // The controller may lag the first container views by a few ticks
            // right after opening; retry briefly before giving up.
            if (phaseTicks_ < 200) return pause;
            return fail("Could not submit the smithing input tap deposit");
        }
        next(kind == 0 ? Phase::InputReceipt : kind == 1 ? Phase::MaterialReceipt : Phase::TemplateReceipt);
        return pause;
    }
    if (phase_ == Phase::Preview) {
        if (phaseTicks_ < 6) return pause;
        // The result preview lives in the controller (getTakeableItemStackBase
        // fallback at controller+0xF0); the result container model stays empty.
        const HotbarStack preview = p.smithPreview();
        if (preview.empty()) {
            if (phaseTicks_ < 120) return pause;
            return fail("No smithing result appeared; check inputs (upgrade material/template combination)");
        }
        expectedOutput_ = preview;
        expectedResultName_ = preview.name;
        auto inSlot = slotFor(0);
        auto matSlot = slotFor(1);
        if (!inSlot || !matSlot || inSlot->stack.count != 1 || matSlot->stack.count != 1 ||
            !sameItem(inSlot->stack, input_) || !sameItem(matSlot->stack, material_))
            return fail("Smithing inputs changed after the result appeared");
        if (templateSlot_ >= 0) {
            auto tpl = slotFor(2);
            if (!tpl || tpl->stack.count != 1 || !sameItem(tpl->stack, template_))
                return fail("Smithing template changed after the result appeared");
        }
        baritone_.logDirect(std::format("Smithing preview: {} ({}), consumes 1 input + 1 material{}", expectedOutput_.name,
                                        input_.name, templateSlot_ >= 0 ? " + 1 template" : ""));
        next(Phase::Take);
        return pause;
    }
    if (phase_ == Phase::Take) {
        if (takeSlot_ < 0) {
            const HotbarStack preview = p.smithPreview();
            if (preview.empty()) {
                if (phaseTicks_ > 120) return fail("Smithing result disappeared before it could be taken");
                return pause;
            }
            if (!sameItem(preview, expectedOutput_)) return fail("Smithing result changed before taking");
            int dest = -1;
            for (int i = 0; i < 36 && dest < 0; ++i)
                if (p.hotbar(i).empty()) dest = i;
            if (dest < 0) return fail("No free inventory slot for the smithing result");
            // Native take through handleTakeAll: the smithing helper builds
            // the upgrade request from the preview; raw transfers are refused.
            if (!p.smithTake(dest))
                return fail("Could not submit the smithing result take");
            takeSlot_ = dest;
            return pause;
        }
        if (phaseTicks_ > 200) return fail("Smithing result take was not confirmed");
        const HotbarStack landed = p.hotbar(takeSlot_);
        if (!sameItem(landed, expectedOutput_) || landed.count != 1) return pause;
        if (!p.smithPreview().empty()) return pause;
        takeSlot_ = -1;
        ++done_;
        if (done_ >= repeats_) {
            next(Phase::Close);
            return pause;
        }
        // Re-read the next input/material(/template) of the same kinds.
        const auto findKind = [&](const HotbarStack& proto) {
            for (int i = 0; i < 36; ++i) {
                const HotbarStack s = p.hotbar(i);
                if (!s.empty() && sameItem(s, proto)) return i;
            }
            return -1;
        };
        const int nextInput = findKind(input_);
        const int nextMaterial = findKind(material_);
        const int nextTemplate = templateSlot_ >= 0 ? findKind(template_) : -1;
        if (nextInput < 0 || nextMaterial < 0 || (templateSlot_ >= 0 && nextTemplate < 0))
            return fail("Smithing stopped early: no further input/material/template of the same kind in inventory");
        inputSlot_ = nextInput;
        materialSlot_ = nextMaterial;
        templateSlot_ = templateSlot_ >= 0 ? nextTemplate : -1;
        input_ = p.hotbar(inputSlot_);
        material_ = p.hotbar(materialSlot_);
        if (templateSlot_ >= 0) template_ = p.hotbar(templateSlot_);
        next(Phase::Input);
        return pause;
    }
    return pause;
}
}

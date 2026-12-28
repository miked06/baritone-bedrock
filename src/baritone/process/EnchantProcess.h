#pragma once
#include <optional>
#include <string>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {

// #enchant <station> <itemSlot> <lapisSlot> <option 1-3>: enchant the item in a
// registered enchanting table, following the same confirmed-transfer flow as
// #repair. Container slot discovery is by collection name ("enchant..."); if
// the table's layout is not recognized the process fails with a slot listing.
class EnchantProcess : public Process {
public:
    using Process::Process;

    void start(BlockPos station, int itemSlot, int lapisSlot, int option);
    bool isActive() override;
    bool isTemporary() const override { return true; }
    double priority() const override { return 4.0; }
    void onLostControl() override;
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override { return "Enchanting"; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }

private:
    enum class Phase { Open, Item, ItemReceipt, Lapis, LapisReceipt, Choose, Result, TakeReceipt, Close, Return };
    Phase phase_ = Phase::Open;
    bool active_ = false, succeeded_ = false, optionsHeld_ = false;
    std::string failure_;
    BlockPos station_{}, origin_{};
    int itemSlot_ = 0, lapisSlot_ = 0, option_ = 1, ticks_ = 0, phaseTicks_ = 0;
    int lapisCount_ = 0;
    HotbarStack item_, lapis_;
    std::optional<ContainerSlot> itemInput_, lapisInput_;
    int takeSlot_ = -1;

    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; }
    bool discoverInputs();
    std::optional<ContainerSlot> findSlot(const ContainerSlot& wanted) const;
    std::string slotListing() const;
};

}  // namespace baritone

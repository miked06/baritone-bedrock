#pragma once
#include <optional>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {
// #stonecut: cut stone-family blocks at a registered stonecutter through the
// screen-path tap deposit (input -> stonecutter_input_items), a recipe
// selection, and a server-confirmed result take.
class StonecutterProcess : public Process {
public:
    using Process::Process;
    void start(BlockPos station, int inputSlot, std::string outputItem, int repeats);
    bool isActive() override;
    bool isTemporary() const override { return true; }
    double priority() const override { return 4.1; }
    void onLostControl() override;
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override { return "Stonecutting at the registered cutter"; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    int done() const { return done_; }
private:
    enum class Phase { Open, Input, InputReceipt, Select, Take, Close, Return };
    Phase phase_ = Phase::Open;
    bool active_ = false, succeeded_ = false, takeSent_ = false;
    std::string failure_, outputItem_;
    BlockPos station_{}, origin_{};
    int inputSlot_ = 0, repeats_ = 1, done_ = 0, ticks_ = 0, phaseTicks_ = 0, takeSlot_ = -1;
    HotbarStack input_, expectedOutput_;
    std::optional<ContainerSlot> slotFor(int kind) const;  // 0 input, 1 result
    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; takeSent_ = false; takeSlot_ = -1; }
};
}

#pragma once
#include <optional>
#include <string>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {
// #cartography: clone/zoom/lock a filled map at a registered cartography
// table (filled map + empty map/glass pane/compass -> result preview), with
// server-confirmed tap deposits and a native handleTakeAll take.
class CartographyProcess : public Process {
public:
    using Process::Process;
    void start(BlockPos station, int inputSlot, int additionalSlot, int repeats);
    bool isActive() override;
    bool isTemporary() const override { return true; }
    double priority() const override { return 4.1; }
    void onLostControl() override;
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override { return "Cartography at the registered table"; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    int done() const { return done_; }
private:
    enum class Phase { Open, Input, InputReceipt, Additional, AdditionalReceipt, Preview, Take, Close, Return };
    Phase phase_ = Phase::Open;
    bool active_ = false, succeeded_ = false;
    std::string failure_;
    BlockPos station_{}, origin_{};
    int inputSlot_ = 0, additionalSlot_ = 0, repeats_ = 1, done_ = 0;
    int ticks_ = 0, phaseTicks_ = 0, takeSlot_ = -1;
    HotbarStack input_, additional_, expectedOutput_;
    std::optional<ContainerSlot> slotFor(int kind) const;  // 0 input, 1 additional, 2 result
    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; takeSlot_ = -1; }
};
}

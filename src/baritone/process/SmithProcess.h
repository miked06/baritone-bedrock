#pragma once
#include <optional>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"
namespace baritone {
// #smith: upgrade/trim an item at a registered smithing table through
// server-confirmed container transfers (template/input/material -> result).
class SmithProcess : public Process {
public:
    using Process::Process;
    // templateSlot -1 = no template (plain material upgrade).
    void start(BlockPos station, int inputSlot, int materialSlot, int templateSlot, int repeats);
    bool isActive() override;
    bool isTemporary() const override { return true; }
    double priority() const override { return 4.1; }
    void onLostControl() override;
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override { return "Smithing at the registered table"; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    int done() const { return done_; }
private:
    enum class Phase { Open, Input, InputReceipt, Material, MaterialReceipt, Template, TemplateReceipt,
                       Preview, Take, Close, Return };
    Phase phase_ = Phase::Open;
    bool active_ = false, succeeded_ = false;
    std::string failure_;
    BlockPos station_{}, origin_{};
    int inputSlot_ = 0, materialSlot_ = 0, templateSlot_ = -1, repeats_ = 1, done_ = 0, takeSlot_ = -1;
    int ticks_ = 0, phaseTicks_ = 0;
    HotbarStack input_, material_, template_, expectedOutput_;
    std::string expectedResultName_;
    std::optional<ContainerSlot> slotFor(int kind) const;  // 0 input, 1 material, 2 template, 3 result
    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; }
};
}

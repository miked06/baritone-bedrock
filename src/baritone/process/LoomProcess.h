#pragma once
#include <optional>
#include <string>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {
// #loom: apply a banner pattern at a registered loom (banner + dye +
// optional pattern item -> patterned banner), with server-confirmed
// deposit receipts and result takes.
class LoomProcess : public Process {
public:
    using Process::Process;
    // patternSlot -1 = no pattern item (dye only). patternId selects a
    // built-in loom pattern by GUI entry name when >= 0; -1 = no selection.
    void start(BlockPos station, int bannerSlot, int dyeSlot, int patternSlot, int patternId, int repeats);
    bool isActive() override;
    bool isTemporary() const override { return true; }
    double priority() const override { return 4.1; }
    void onLostControl() override;
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override { return "Looming at the registered loom"; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    int done() const { return done_; }
private:
    enum class Phase { Open, Banner, BannerReceipt, Dye, DyeReceipt, Pattern, PatternReceipt,
                       Select, Take, Close, Return };
    Phase phase_ = Phase::Open;
    bool active_ = false, succeeded_ = false, takeSent_ = false, selectSent_ = false;
    std::string failure_;
    BlockPos station_{}, origin_{};
    int bannerSlot_ = 0, dyeSlot_ = 0, patternSlot_ = -1, patternId_ = -1, repeats_ = 1, done_ = 0;
    int ticks_ = 0, phaseTicks_ = 0, takeSlot_ = -1;
    HotbarStack banner_, dye_, pattern_, expectedOutput_;
    std::optional<ContainerSlot> slotFor(int kind) const;  // 0 banner, 1 dye, 2 pattern item, 3 result
    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; takeSent_ = false; selectSent_ = false; takeSlot_ = -1; }
};
}

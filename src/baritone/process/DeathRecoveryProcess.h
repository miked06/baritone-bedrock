#pragma once
#include <optional>
#include <string>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {

// Death recovery (setting deathRecovery): after a respawn, walk back to the
// death location, pick up the dropped items, then equip the active loadout
// profile if one is set. Started automatically by Bot on respawn.
class DeathRecoveryProcess : public Process {
public:
    using Process::Process;

    void start(BlockPos deathPos);
    bool isActive() override { return active_; }
    bool isTemporary() const override { return true; }
    double priority() const override { return 3.5; }
    void onLostControl() override { active_ = false; }
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override;
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }

private:
    enum class Phase { Goto, Pickup, Equip };
    Phase phase_ = Phase::Goto;
    bool active_ = false, succeeded_ = false;
    std::string failure_;
    BlockPos deathPos_{};
    int ticks_ = 0, phaseTicks_ = 0, idleTicks_ = 0;
    uint64_t pickupTarget_ = 0;

    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; }
    std::optional<PathingCommand> fail(std::string reason);
};

}  // namespace baritone

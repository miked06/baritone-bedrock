#pragma once
#include <optional>
#include <string>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {

// #cure: cure the nearest zombie villager. Throws a splash weakness potion
// at it, feeds a golden apple, then waits (keeping distance) until the
// entity's type flips to a regular villager. Both items must be in the
// inventory (main-inventory stacks are swapped into the hotbar).
class CureProcess : public Process {
public:
    using Process::Process;

    void start();
    bool isActive() override { return active_; }
    bool isTemporary() const override { return true; }
    double priority() const override { return 2.6; }
    void onLostControl() override;
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override;
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }

private:
    enum class Phase { Find, Prepare, Throw, WaitWeakness, Feed, WaitFeed, WaitCure };
    Phase phase_ = Phase::Find;
    bool active_ = false, succeeded_ = false;
    std::string failure_;
    int ticks_ = 0, phaseTicks_ = 0;
    uint64_t targetId_ = 0;
    Vec3d targetPos_{};
    int splashSlot_ = -1, appleSlot_ = -1;
    int splashCountBefore_ = 0, appleCountBefore_ = 0, splashClicks_ = 0;
    bool holdStarted_ = false, thrown_ = false;
    int attempts_ = 0;

    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; }
    std::optional<PathingCommand> fail(std::string reason);
    std::optional<PathingCommand> succeed(std::string reason);
    const EntityInfo* findTarget(const PlayerContext& player) const;
    bool aimAt(const Vec3d& point, bool safe, double tolerance = 15.0);
    Vec3d splashAimPoint() const;
};

}  // namespace baritone

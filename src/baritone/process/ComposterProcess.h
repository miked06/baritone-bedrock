#pragma once
#include <optional>
#include <string>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {

// #composter <loc>: turn inventory crops/seeds into bone meal at a
// registered composter. Clicks the composter with a compostable item
// (seeds first) on a steady cadence; on this build a click on a full
// composter yields the bone meal and resets it, so production is tracked
// by bone-meal count deltas rather than the fill_level block state
// (whose snapshot read is unreliable here). Runs until no compostable
// items remain in the inventory.
class ComposterProcess : public Process {
public:
    using Process::Process;

    void start(BlockPos station);
    bool isActive() override { return active_; }
    bool isTemporary() const override { return true; }
    double priority() const override { return 2.5; }
    void onLostControl() override { active_ = false; }
    std::optional<PathingCommand> onTick(bool calcFailed, bool safe) override;
    std::string displayName() const override;
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    int produced() const { return produced_; }

private:
    std::optional<PathingCommand> fail(std::string reason);

    bool active_ = false, succeeded_ = false;
    std::string failure_;
    BlockPos station_{};
    int ticks_ = 0, idleTicks_ = 0;
    int produced_ = 0, boneMealSeen_ = 0;
};

}  // namespace baritone

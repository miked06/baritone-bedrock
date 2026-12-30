#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {

// #collect [radius] [items...]: pickup loop over dropped items around a
// centre point. Walks to each matching drop inside the radius, returns to
// the centre when nothing is left, and keeps scanning (new drops included)
// until stopped. Unlike #pickup (FollowProcess) it stays active while the
// zone is empty and constrains targets to the collection radius.
class CollectProcess : public Process {
public:
    using Process::Process;

    // radius 0 = unlimited distance from the centre. items empty = all drops.
    // pickedTarget > 0 stops the loop (succeeded) once that many drops were picked.
    void collect(BlockPos center, int radius, std::vector<std::string> items, bool returnToStart, int pickedTarget = 0);
    bool isActive() override { return active_; }
    std::optional<PathingCommand> onTick(bool calcFailed, bool isSafeToCancel) override;
    void onLostControl() override { active_ = false; }
    std::string displayName() const override { return "Collecting drops"; }
    int picked() const { return picked_; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    BlockPos center() const { return center_; }

private:
    bool active_ = false;
    BlockPos center_{};
    int radius_ = 0;
    std::unordered_set<std::string> items_;
    bool returnToStart_ = true;
    int pickedTarget_ = 0;
    bool succeeded_ = false;
    std::string failure_;
    uint64_t ticks_ = 0;
    int picked_ = 0;
    uint64_t targetId_ = 0;
    BlockPos targetBlock_{};
    bool waitedLogged_ = false;
    std::unordered_map<uint64_t, uint64_t> ignoredUntil_;
};

}  // namespace baritone

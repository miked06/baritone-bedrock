#pragma once
#include <optional>
#include <unordered_set>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {

// #fish: cast a fishing rod into nearby water, reel in when the bobber dips
// (or after a timeout), walk over the drops and recast.
class FishingProcess : public Process {
public:
    using Process::Process;

    void start();
    bool isActive() override { return active_; }
    bool isTemporary() const override { return true; }
    double priority() const override { return 2.5; }
    void onLostControl() override { active_ = false; }
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override;
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }

    // Hotbar slot of a usable rod (enchanted rods first), or -1.
    static int rodSlotFor(const PlayerContext& player);
    // Runtime id of the tracked bobber while waiting (0 = none yet).
    uint64_t bobberId() const { return bobberId_; }

private:
    enum class Phase { Spot, Cast, Wait, Reel };
    Phase phase_ = Phase::Spot;
    bool active_ = false, succeeded_ = false;
    std::string failure_;
    int ticks_ = 0, phaseTicks_ = 0;
    int rodSlot_ = -1;
    BlockPos waterPos_{};
    bool haveWater_ = false;
    bool hookSeen_ = false;
    int failedCasts_ = 0;
    std::unordered_set<uint64_t> entitiesBeforeCast_;
    uint64_t bobberId_ = 0;
    float bobberRestY_ = 0, bobberPrevY_ = 0, bobberRestSum_ = 0;
    int bobberFoundTicks_ = 0, bobberGoneTicks_ = 0, bobberRestCount_ = 0, bobberBelowTicks_ = 0;
    uint64_t reelTargetId_ = 0;

    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; }
    std::optional<PathingCommand> fail(std::string reason);
    bool findWater(CalculationContext& ctx);
};

}  // namespace baritone

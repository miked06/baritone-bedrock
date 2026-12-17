#pragma once
#include <optional>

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

private:
    enum class Phase { Spot, Cast, Wait, Reel, Pickup };
    Phase phase_ = Phase::Spot;
    bool active_ = false, succeeded_ = false;
    std::string failure_;
    int ticks_ = 0, phaseTicks_ = 0;
    int rodSlot_ = -1;
    BlockPos waterPos_{};
    bool haveWater_ = false;
    bool hookSeen_ = false;
    float hookMinY_ = 0;
    std::optional<BlockPos> pickupPos_;
    int pickupWaitTicks_ = 0;

    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; }
    std::optional<PathingCommand> fail(std::string reason);
    bool findWater(CalculationContext& ctx);
};

}  // namespace baritone

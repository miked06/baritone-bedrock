#include "baritone/process/DeathRecoveryProcess.h"

#include <cmath>
#include <format>

#include "baritone/Baritone.h"

namespace baritone {

void DeathRecoveryProcess::start(BlockPos deathPos) {
    onLostControl();
    deathPos_ = deathPos;
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    ticks_ = phaseTicks_ = idleTicks_ = 0;
    pickupTarget_ = 0;
    next(Phase::Goto);
}

std::string DeathRecoveryProcess::displayName() const {
    static constexpr const char* names[] = {"returning to death location", "picking up dropped items", "re-equipping loadout"};
    return std::format("Death recovery ({})", names[static_cast<int>(phase_)]);
}

std::optional<PathingCommand> DeathRecoveryProcess::fail(std::string reason) {
    failure_ = std::move(reason);
    baritone_.logDirect(failure_, true);
    onLostControl();
    return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
}

std::optional<PathingCommand> DeathRecoveryProcess::onTick(bool failed, bool safe) {
    if (!active_) return std::nullopt;
    auto& player = baritone_.player();
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    ++ticks_;
    ++phaseTicks_;
    if (failed) return fail("Death recovery stopped: path failure");
    if (ticks_ > 20 * 60 * 6) return fail("Death recovery stopped: six-minute deadline");

    if (phase_ == Phase::Goto) {
        const Vec3d feet = player.position();
        const double dx = feet.x - (deathPos_.x + 0.5), dy = feet.y - deathPos_.y, dz = feet.z - (deathPos_.z + 0.5);
        // Require a few ticks in this phase before accepting arrival: on the
        // first tick after respawn the reported position can still be the
        // pre-death one, which would falsely complete the walk instantly.
        if (phaseTicks_ > 20 && dx * dx + dy * dy + dz * dz <= 9.0) {
            next(Phase::Pickup);
            return pause;
        }
        return PathingCommand{std::make_shared<GoalNear>(deathPos_, 1), PathingCommandType::RevalidateGoalAndPath};
    }

    if (phase_ == Phase::Pickup) {
        const EntityInfo* nearest = nullptr;
        double best = 1e18;
        for (const auto& entity : player.entities()) {
            if (!entity.isItem) continue;
            const double dist = (entity.position - player.position()).lengthSq();
            if (dist < best) {
                best = dist;
                nearest = &entity;
            }
        }
        if (!nearest || best > 144.0) {
            // Still far from the death spot: the Goto arrival was premature
            // (stale respawn position); go back and actually walk there.
            const Vec3d feet = player.position();
            const double dx = feet.x - (deathPos_.x + 0.5), dy = feet.y - deathPos_.y, dz = feet.z - (deathPos_.z + 0.5);
            if (dx * dx + dy * dy + dz * dz > 36.0) {
                next(Phase::Goto);
                return pause;
            }
            if (++idleTicks_ > 40) {
                next(Phase::Equip);
                return pause;
            }
            return pause;
        }
        idleTicks_ = 0;
        if (best <= 2.25) return pause;  // walking over it picks it up
        const BlockPos goal{static_cast<int>(std::floor(nearest->position.x)),
                            static_cast<int>(std::floor(nearest->position.y)),
                            static_cast<int>(std::floor(nearest->position.z))};
        if (nearest->id != pickupTarget_) pickupTarget_ = nearest->id;
        return PathingCommand{std::make_shared<GoalNear>(goal, 0), PathingCommandType::RevalidateGoalAndPath};
    }

    // Equip: hand over to the loadout process when a profile is active.
    const std::string& active = baritone_.loadouts().active();
    if (!active.empty()) {
        const auto rules = baritone_.loadouts().profile(active);
        baritone_.logDirect(std::format("Death recovery: items recovered, equipping loadout {}", active));
        baritone_.loadout().start(active, rules);
    } else {
        baritone_.logDirect("Death recovery: items recovered");
    }
    succeeded_ = true;
    onLostControl();
    return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
}

}  // namespace baritone

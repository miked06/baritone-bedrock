#include "baritone/process/CollectProcess.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "baritone/Baritone.h"

namespace baritone {

void CollectProcess::collect(BlockPos center, int radius, std::vector<std::string> items, bool returnToStart, int pickedTarget) {
    onLostControl();
    center_ = center;
    radius_ = radius;
    returnToStart_ = returnToStart;
    pickedTarget_ = pickedTarget;
    succeeded_ = false;
    failure_.clear();
    items_.clear();
    for (auto& item : items) items_.insert(BlockFilter::normalize(item));
    ignoredUntil_.clear();
    ticks_ = 0;
    picked_ = 0;
    targetId_ = 0;
    waitedLogged_ = false;
    active_ = true;
    baritone_.logDirect(std::format("Collection started: radius {}, {}returning to {} {}",
                                    radius_ == 0 ? "unlimited" : std::format("{} blocks", radius_),
                                    returnToStart_ ? "" : "not ", center_.x, center_.z));
}

std::optional<PathingCommand> CollectProcess::onTick(bool calcFailed, bool) {
    if (!active_) return std::nullopt;
    ++ticks_;
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    auto& player = baritone_.player();
    const Vec3d centerW = Vec3d::center(center_);
    const double radiusSq = radius_ == 0 ? 1e18 : static_cast<double>(radius_) * radius_;

    // Nearest matching drop inside the radius (blacklisting unreachable
    // targets for a few minutes after a pathing failure).
    const EntityInfo* best = nullptr;
    double bestDist = 1e18;
    bool targetLive = false;
    for (const auto& e : player.entities()) {
        if (!e.isItem) continue;  // item actors can carry the dead flag; despawned items leave the actor list anyway
        if (!items_.empty() && !items_.contains(e.itemName)) continue;
        if ((e.position - centerW).lengthSq() > radiusSq) continue;
        const auto ignored = ignoredUntil_.find(e.id);
        if (ignored != ignoredUntil_.end()) {
            if (ticks_ < ignored->second) continue;
            ignoredUntil_.erase(ignored);
        }
        if (e.id == targetId_) targetLive = true;
        const double d = (e.position - player.position()).lengthSq();
        if (d < bestDist) {
            bestDist = d;
            best = &e;
        }
    }
    if (targetId_ && !targetLive) {
        // The drop we were chasing vanished: either picked up on the way
        // past or despawned. Count it only when we actually reached it.
        if (baritone_.playerFeet().distSq(targetBlock_) <= 4) ++picked_;
        targetId_ = 0;
        if (pickedTarget_ > 0 && picked_ >= pickedTarget_) {
            succeeded_ = true;
            baritone_.logDirect(std::format("Collection complete: {} drop(s) picked up", picked_));
            onLostControl();
            return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
        }
    }
    if (calcFailed && targetId_) {
        ignoredUntil_[targetId_] = ticks_ + 20 * 180;
        targetId_ = 0;
    }

    if (best) {
        BlockPos goal{static_cast<int>(std::floor(best->position.x)),
                      static_cast<int>(std::floor(best->position.y + 0.1)),
                      static_cast<int>(std::floor(best->position.z))};
        if (best->id != targetId_) {
            targetId_ = best->id;
            targetBlock_ = goal;
            waitedLogged_ = false;
        }
        return PathingCommand{std::make_shared<GoalBlock>(goal), PathingCommandType::RevalidateGoalAndPath};
    }

    // Nothing to collect: head back to the centre and wait for more drops.
    targetId_ = 0;
    if (returnToStart_ && baritone_.playerFeet().distSq(center_) > 4)
        return PathingCommand{std::make_shared<GoalNear>(center_, 1), PathingCommandType::RevalidateGoalAndPath};
    if (!waitedLogged_) {
        waitedLogged_ = true;
        baritone_.logDirect(std::format("Collection: nothing to pick up ({} collected); waiting for drops", picked_));
    }
    return pause;
}

}  // namespace baritone

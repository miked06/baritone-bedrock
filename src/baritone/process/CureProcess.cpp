#include "baritone/process/CureProcess.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "baritone/Baritone.h"
#include "baritone/utils/RayTrace.h"

namespace baritone {

void CureProcess::start() {
    onLostControl();
    holdStarted_ = false;
    const auto& player = baritone_.player();
    bool hasSplash = false, hasApple = false;
    for (int slot = 0; slot < 36; ++slot) {
        const HotbarStack stack = player.hotbar(slot);
        if (stack.empty()) continue;
        if (stack.name == "minecraft:splash_potion") hasSplash = true;
        if (stack.name == "minecraft:golden_apple") hasApple = true;
    }
    if (!hasSplash) throw std::invalid_argument("Curing needs a splash weakness potion in the inventory");
    if (!hasApple) throw std::invalid_argument("Curing needs a golden apple in the inventory");
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    ticks_ = phaseTicks_ = 0;
    targetId_ = 0;
    splashSlot_ = appleSlot_ = -1;
    splashCountBefore_ = appleCountBefore_ = splashClicks_ = 0;
    thrown_ = false;
    attempts_ = 0;
    next(Phase::Find);
}

void CureProcess::onLostControl() {
    if (holdStarted_) {
        baritone_.player().holdUseItem(false);
        holdStarted_ = false;
    }
    active_ = false;
}

std::string CureProcess::displayName() const {
    static constexpr const char* names[] = {"finding zombie villager", "preparing items", "throwing weakness",
                                            "waiting for weakness", "feeding golden apple", "waiting for apple",
                                            "waiting for cure"};
    return std::format("Curing villager ({})", names[static_cast<int>(phase_)]);
}

std::optional<PathingCommand> CureProcess::fail(std::string reason) {
    failure_ = std::move(reason);
    baritone_.logDirect(failure_, true);
    onLostControl();
    return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
}

std::optional<PathingCommand> CureProcess::succeed(std::string reason) {
    baritone_.logDirect(std::move(reason));
    succeeded_ = true;
    onLostControl();
    return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
}

const EntityInfo* CureProcess::findTarget(const PlayerContext& player) const {
    const EntityInfo* best = nullptr;
    double bestDist = 1e18;
    for (const auto& entity : player.entities()) {
        if (entity.isItem || entity.isPlayer || entity.dead) continue;
        const bool zombieVillager = entity.type.find("zombie_villager") != std::string::npos;
        if (targetId_) {
            if (entity.id == targetId_) return &entity;
            continue;
        }
        if (!zombieVillager) continue;
        const double dist = (entity.position - player.position()).lengthSq();
        if (dist < bestDist) {
            bestDist = dist;
            best = &entity;
        }
    }
    return best;
}

bool CureProcess::aimAt(const Vec3d& point, bool safe) {
    if (!safe) return false;
    auto& player = baritone_.player();
    const Vec3d head = player.eyePosition();
    const Rotation desired = rotation_utils::calcRotationFromVec3d(head, point, player.rotation());
    baritone_.controls().setTarget({desired, true});
    const Rotation current = player.rotation();
    const double yawDiff = std::fabs(Rotation::normalizeYaw(desired.yaw - current.yaw));
    const double pitchDiff = std::fabs(desired.pitch - current.pitch);
    return yawDiff < 15.0 && pitchDiff < 15.0;
}

std::optional<PathingCommand> CureProcess::onTick(bool failed, bool safe) {
    if (!active_) return std::nullopt;
    auto& player = baritone_.player();
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    ++ticks_;
    ++phaseTicks_;
    if (failed) return fail("Curing stopped: path failure");
    if (ticks_ > 20 * 60 * 8) return fail("Curing stopped: eight-minute deadline");

    const EntityInfo* target = findTarget(player);
    if (phase_ != Phase::Find && phase_ != Phase::WaitCure && (!target || target->dead))
        return fail("The zombie villager was lost (killed or unloaded)");
    if (target) targetPos_ = target->position;

    if (phase_ == Phase::Find) {
        if (!target) {
            if (phaseTicks_ > 200) return fail("No zombie villager nearby; stand next to one (or summon one) and retry");
            return pause;
        }
        targetId_ = target->id;
        const double dist = (target->position - player.position()).lengthSq();
        if (dist > 16.0) {
            const BlockPos goal{static_cast<int>(std::floor(target->position.x)),
                                static_cast<int>(std::floor(target->position.y)),
                                static_cast<int>(std::floor(target->position.z))};
            return PathingCommand{std::make_shared<GoalNear>(goal, 2), PathingCommandType::RevalidateGoalAndPath};
        }
        next(Phase::Prepare);
        return pause;
    }

    if (phase_ == Phase::Prepare) {
        const auto findIn = [&](const char* name, int hotbarFrom, int hotbarTo) {
            for (int slot = hotbarFrom; slot < hotbarTo; ++slot) {
                const HotbarStack stack = player.hotbar(slot);
                if (!stack.empty() && stack.name == name) return slot;
            }
            return -1;
        };
        splashSlot_ = findIn("minecraft:splash_potion", 0, 9);
        appleSlot_ = findIn("minecraft:golden_apple", 0, 9);
        if (splashSlot_ < 0 || appleSlot_ < 0) {
            if (player.slotChangePending() || player.inventoryMovePending()) return pause;
            if (phaseTicks_ > 600)
                return fail("Could not move the potion/apple to the hotbar; free hotbar slots 7-8 or hold them yourself");
            if (splashSlot_ < 0) {
                const int inInv = findIn("minecraft:splash_potion", 9, 36);
                if (inInv < 0) return fail("The splash potion left the inventory");
                (void)baritone_.inventory().requestSwapWithHotBar(inInv, 7);
            } else if (appleSlot_ < 0) {
                const int inInv = findIn("minecraft:golden_apple", 9, 36);
                if (inInv < 0) return fail("The golden apple left the inventory");
                (void)baritone_.inventory().requestSwapWithHotBar(inInv, 8);
            }
            return pause;
        }
        next(Phase::Throw);
        return pause;
    }

    if (phase_ == Phase::Throw) {
        // Splash throws and apple feeds need close range (entity interact
        // reach is ~3 blocks); path right up to the zombie first.
        if ((targetPos_ - player.position()).lengthSq() > 6.25) {
            const BlockPos goal{static_cast<int>(std::floor(targetPos_.x)),
                                static_cast<int>(std::floor(targetPos_.y)),
                                static_cast<int>(std::floor(targetPos_.z))};
            return PathingCommand{std::make_shared<GoalNear>(goal, 1), PathingCommandType::RevalidateGoalAndPath};
        }
        if (player.selectedSlot() != splashSlot_) {
            if (!player.slotChangePending()) player.selectSlot(splashSlot_);
            return pause;
        }
        if (player.slotChangePending()) return pause;
        if (player.hotbar(splashSlot_).name != "minecraft:splash_potion")
            return fail("The splash potion is no longer held");
        // Aim at the ground well in front of the zombie (toward the player):
        // right-clicking the entity itself is treated as an interaction
        // instead of a throw, and the splash must break on the floor nearby
        // (its effect radius still covers the zombie). The aim point stays
        // on the player side of the zombie so the ray cannot clip it.
        Vec3d aim{targetPos_.x, targetPos_.y + 0.1, targetPos_.z};
        {
            const Vec3d toPlayer = player.position() - targetPos_;
            const double len = std::sqrt(toPlayer.x * toPlayer.x + toPlayer.z * toPlayer.z);
            if (len > 0.01) {
                const double shift = len > 1.0 ? 1.0 : len * 0.5;
                aim.x += toPlayer.x / len * shift;
                aim.z += toPlayer.z / len * shift;
            }
        }
        if (phaseTicks_ > 200) return fail("Could not aim the weakness splash at the zombie villager");
        if (aimAt(aim, safe)) {
            ++splashClicks_;
            splashCountBefore_ = player.countItem("minecraft:splash_potion");
            // Hold the use briefly, aimed every tick: Bedrock splash throws
            // fire on release after a short hold (quick clicks were
            // swallowed live). Release happens in WaitWeakness.
            player.holdUseItem(true);
            holdStarted_ = true;
            next(Phase::WaitWeakness);
        }
        return pause;
    }

    if (phase_ == Phase::WaitWeakness) {
        // Refresh the hold without re-aiming: the rotation stays where the
        // Throw phase aligned it, and the throw fires on release. In
        // Creative items are never consumed, so the timed release also
        // counts as "thrown" — the conversion in WaitCure confirms for real.
        const bool consumed = player.countItem("minecraft:splash_potion") < splashCountBefore_;
        if (consumed) {
            if (holdStarted_) {
                player.holdUseItem(false);
                holdStarted_ = false;
            }
            thrown_ = true;
            next(Phase::Feed);
            return pause;
        }
        if (phaseTicks_ >= 40) {
            // Release only on an aligned tick: the idle rotation resets to
            // the last pathing yaw on off ticks, which would throw the
            // splash sideways instead of at the zombie.
            Vec3d aim{targetPos_.x, targetPos_.y + 0.1, targetPos_.z};
            const Vec3d toPlayer = player.position() - targetPos_;
            const double len = std::sqrt(toPlayer.x * toPlayer.x + toPlayer.z * toPlayer.z);
            if (len > 0.01) {
                const double shift = len > 1.0 ? 1.0 : len * 0.5;
                aim.x += toPlayer.x / len * shift;
                aim.z += toPlayer.z / len * shift;
            }
            if (aimAt(aim, safe) || phaseTicks_ > 120) {
                if (holdStarted_) {
                    player.holdUseItem(false);
                    holdStarted_ = false;
                }
                thrown_ = true;
                next(Phase::Feed);
                return pause;
            }
        }
        if (holdStarted_) player.holdUseItem(true);
        if (phaseTicks_ > 120) {
            if (holdStarted_) {
                player.holdUseItem(false);
                holdStarted_ = false;
            }
            next(Phase::Feed);
        }
        return pause;
    }

    if (phase_ == Phase::Feed) {
        if ((targetPos_ - player.position()).lengthSq() > 6.25) {
            const BlockPos goal{static_cast<int>(std::floor(targetPos_.x)),
                                static_cast<int>(std::floor(targetPos_.y)),
                                static_cast<int>(std::floor(targetPos_.z))};
            return PathingCommand{std::make_shared<GoalNear>(goal, 1), PathingCommandType::RevalidateGoalAndPath};
        }
        if (player.selectedSlot() != appleSlot_) {
            if (!player.slotChangePending()) player.selectSlot(appleSlot_);
            return pause;
        }
        if (player.slotChangePending()) return pause;
        if (player.hotbar(appleSlot_).name != "minecraft:golden_apple")
            return fail("The golden apple is no longer held");
        const Vec3d aim{targetPos_.x, targetPos_.y + 0.9, targetPos_.z};
        if (aimAt(aim, safe) || phaseTicks_ > 60) {
            appleCountBefore_ = player.countItem("minecraft:golden_apple");
            player.interactEntity(targetId_);
            next(Phase::WaitFeed);
        }
        return pause;
    }

    if (phase_ == Phase::WaitFeed) {
        // In Creative the apple is not consumed either (and isCreative()
        // misses world-default gamemodes); when aimed splash clicks were
        // sent but no consumption was observable, assume acceptance after
        // the interact had time to land — the conversion in WaitCure is
        // the real confirmation.
        if (thrown_ && phaseTicks_ > 40) {
            baritone_.logDirect("Golden apple fed (consumption not observable); waiting for the cure");
            next(Phase::WaitCure);
            return pause;
        }
        if (player.countItem("minecraft:golden_apple") < appleCountBefore_) {
            baritone_.logDirect("Golden apple accepted; waiting for the cure");
            next(Phase::WaitCure);
            return pause;
        }
        if (phaseTicks_ > 40) {
            if (++attempts_ >= 3)
                return fail("The golden apple was not accepted (weakness splash missed, or out of reach); retry closer");
            baritone_.logDirect("Apple not accepted; rethrowing weakness");
            splashClicks_ = 0;
            thrown_ = false;
            next(Phase::Throw);
        }
        return pause;
    }

    // WaitCure: keep some distance from the (still hostile) zombie villager
    // and poll its type until it flips to a regular villager. Conversion
    // respawns the entity with a new runtime id, so the tracked target
    // disappears at the flip moment: accept a fresh villager appearing at
    // the last known position as the cure completing.
    if (!target) {
        for (const auto& entity : player.entities()) {
            if (entity.isItem || entity.isPlayer || entity.dead) continue;
            if (entity.type.find("villager") != std::string::npos &&
                entity.type.find("zombie") == std::string::npos &&
                (entity.position - targetPos_).lengthSq() < 16.0)
                return succeed("Zombie villager cured; trade prices there are now discounted");
        }
        return fail("The zombie villager was lost during the cure (killed or unloaded)");
    }
    if (target->type.find("villager") != std::string::npos &&
        target->type.find("zombie") == std::string::npos)
        return succeed("Zombie villager cured; trade prices there are now discounted");
    const double dist = (target->position - player.position()).lengthSq();
    if (dist < 9.0) {
        const Vec3d away = player.position() - target->position;
        const double len = std::sqrt(away.x * away.x + away.z * away.z);
        if (len > 0.01) {
            const BlockPos goal{static_cast<int>(std::floor(target->position.x + away.x / len * 4.0)),
                                static_cast<int>(std::floor(target->position.y)),
                                static_cast<int>(std::floor(target->position.z + away.z / len * 4.0))};
            return PathingCommand{std::make_shared<GoalNear>(goal, 1), PathingCommandType::RevalidateGoalAndPath};
        }
    }
    if (phaseTicks_ % 600 == 0)
        baritone_.logDirect("Still curing... (this takes a few minutes in Bedrock)");
    if (phaseTicks_ > 20 * 60 * 6)
        return fail("The cure did not complete within six minutes; the zombie villager may have been healed or reverted");
    return pause;
}

}  // namespace baritone

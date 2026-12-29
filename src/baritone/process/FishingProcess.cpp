#include "baritone/process/FishingProcess.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "baritone/Baritone.h"
#include "baritone/Settings.h"
#include "core/Log.h"
#include "baritone/pathing/movement/MovementHelper.h"
#include "baritone/utils/RayTrace.h"

namespace baritone {

int FishingProcess::rodSlotFor(const PlayerContext& player) {
    int plain = -1;
    for (int slot = 0; slot < 9; ++slot) {
        const HotbarStack stack = player.hotbar(slot);
        if (stack.empty() || stack.name != "minecraft:fishing_rod") continue;
        if (stack.maxDamage > 0 && stack.damage >= stack.maxDamage) continue;  // about to break is broken already
        if (!stack.enchantments.empty()) return slot;  // Mending/Unbreaking first
        if (plain < 0) plain = slot;
    }
    if (plain >= 0) return plain;
    return -1;  // main-inventory rods are swapped in by the process itself
}

void FishingProcess::start() {
    onLostControl();
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    ticks_ = phaseTicks_ = 0;
    rodSlot_ = -1;
    haveWater_ = false;
    hookSeen_ = false;
    failedCasts_ = 0;
    bobberId_ = 0;
    reelTargetId_ = 0;
    bobberFoundTicks_ = bobberGoneTicks_ = 0;
    next(Phase::Spot);
}

std::string FishingProcess::displayName() const {
    static constexpr const char* names[] = {"finding water", "casting", "waiting for a bite", "reeling in"};
    return std::format("Fishing ({})", names[static_cast<int>(phase_)]);
}

std::optional<PathingCommand> FishingProcess::fail(std::string reason) {
    failure_ = std::move(reason);
    baritone_.logDirect(failure_, true);
    onLostControl();
    return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
}

bool FishingProcess::findWater(CalculationContext& ctx) {
    const BlockPos feet = baritone_.playerFeet();
    const Vec3d look = rotation_utils::calcLookDirection(baritone_.player().rotation());
    const double lookLength = std::sqrt(look.x * look.x + look.z * look.z);
    double bestScore = -1e9;
    bool found = false;
    for (int x = feet.x - 6; x <= feet.x + 6; ++x)
        for (int y = feet.y - 2; y <= feet.y + 2; ++y)
            for (int z = feet.z - 6; z <= feet.z + 6; ++z) {
                const BlockProps& props = ctx.props(x, y, z);
                if (props.fluid != Fluid::Water) continue;
                if (ctx.props(x, y + 1, z).fluid == Fluid::Water) continue;  // surface only
                if (ctx.props(x, y + 1, z).type != BlockType::Air) continue;
                const double dx = x + 0.5 - feet.x, dz = z + 0.5 - feet.z;
                const double horizontal = std::sqrt(dx * dx + dz * dz);
                if (horizontal < 1.5 || horizontal > 6.5) continue;
                double alignment = 0;
                if (lookLength > 0.01) alignment = (dx * look.x + dz * look.z) / (horizontal * lookLength);
                const double score = alignment * 4.0 - horizontal * 0.15;
                if (score > bestScore) {
                    bestScore = score;
                    waterPos_ = {x, y, z};
                    found = true;
                }
            }
    haveWater_ = found;
    return found;
}

std::optional<PathingCommand> FishingProcess::onTick(bool failed, bool safe) {
    if (!active_ || !baritone_.liveContext()) return std::nullopt;
    auto& player = baritone_.player();
    CalculationContext& ctx = *baritone_.liveContext();
    MovementState& controls = baritone_.controls();
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    ++ticks_;
    ++phaseTicks_;
    if (failed) return fail("Fishing stopped: path failure");
    if (ticks_ > 20 * 60 * 60) return fail("Fishing stopped: one-hour deadline reached");

    const auto aimAtWater = [&]() -> bool {
        if (!safe) return false;
        const Vec3d head = player.eyePosition();
        const Vec3d point{waterPos_.x + 0.5, waterPos_.y + 0.9, waterPos_.z + 0.5};
        const Rotation desired = rotation_utils::calcRotationFromVec3d(head, point, player.rotation());
        controls.setTarget({desired, true});
        const Rotation current = player.rotation();
        const double yawDiff = std::fabs(Rotation::normalizeYaw(desired.yaw - current.yaw));
        const double pitchDiff = std::fabs(desired.pitch - current.pitch);
        return yawDiff < 12.0 && pitchDiff < 12.0;
    };

    if (phase_ == Phase::Spot) {
        rodSlot_ = rodSlotFor(player);
        if (rodSlot_ < 0) {
            // Bring a rod from the main inventory to the hotbar first.
            int inInventory = -1;
            for (int slot = 9; slot < 36; ++slot) {
                const HotbarStack stack = player.hotbar(slot);
                if (!stack.empty() && stack.name == "minecraft:fishing_rod" &&
                    !(stack.maxDamage > 0 && stack.damage >= stack.maxDamage)) {
                    inInventory = slot;
                    break;
                }
            }
            if (inInventory < 0) return fail("Fishing needs a fishing rod in the hotbar (or main inventory)");
            if (phaseTicks_ > 600) return fail("Could not move the fishing rod to the hotbar; free a hotbar slot or hold it yourself");
            (void)baritone_.inventory().requestSwapWithHotBar(inInventory, 7);
            return pause;
        }
        if (!findWater(ctx)) {
            if (phaseTicks_ > 40) return fail("No water surface nearby to fish in; stand next to water and retry");
            return pause;
        }
        if (!safe || player.slotChangePending() || player.inventoryMovePending()) return pause;
        if (player.selectedSlot() != rodSlot_) {
            player.selectSlot(rodSlot_);
            return pause;
        }
        next(Phase::Cast);
        return pause;
    }
    if (phase_ == Phase::Cast) {
        if (player.hotbar(player.selectedSlot()).name != "minecraft:fishing_rod")
            return fail("The fishing rod is no longer held");
        if (player.slotChangePending()) return pause;  // server must know the rod slot first
        if (aimAtWater() || phaseTicks_ > 60) {
            // Direct right click through the mouse queue: casting works looking
            // at water/air, which the ClickRight input path cannot do (it needs
            // a solid targeted block, and liquids are not targetable).
            // Remember the entities present now: the bobber is the new one that
            // appears at the target water (its type string is unreliable).
            entitiesBeforeCast_.clear();
            for (const auto& entity : player.entities()) entitiesBeforeCast_.insert(entity.id);
            bobberId_ = 0;
            bobberFoundTicks_ = bobberGoneTicks_ = bobberBelowTicks_ = 0;
            player.useHeldItem();
            logger::debug("fish: cast fired at water {} {} {} (rot {:.1f},{:.1f})", waterPos_.x, waterPos_.y, waterPos_.z,
                          player.rotation().yaw, player.rotation().pitch);
            hookSeen_ = false;
            next(Phase::Wait);
        }
        return pause;
    }
    if (phase_ == Phase::Wait) {
        // Keep the rod cast direction: small corrections only near the start.
        if (phaseTicks_ < 10) aimAtWater();
        const auto entities = player.entities();
        const EntityInfo* bobber = nullptr;
        if (bobberId_)
            for (const auto& entity : entities)
                if (entity.id == bobberId_) { bobber = &entity; break; }
        if (!bobber) {
            // Acquire the bobber: an entity that appeared since the cast (or a
            // hook/bobber-typed one) near the target water. The cast lands past
            // the aim point by a few blocks, so the radius is generous; typed
            // hooks win, then the closest to the target cell.
            float bestDistance = 1e18f;
            int bestRank = 3;  // lower is better: typed hook first, then appeared
            const Vec3d center = Vec3d::center(waterPos_);
            for (const auto& entity : entities) {
                if (entity.isItem) continue;
                const bool typed = entity.type.find("hook") != std::string::npos ||
                                   entity.type.find("bobber") != std::string::npos;
                const bool appeared = !entitiesBeforeCast_.contains(entity.id);
                if (!typed && !appeared) continue;
                const double dx = entity.position.x - center.x, dz = entity.position.z - center.z;
                const double horizontal = dx * dx + dz * dz;
                if (horizontal > 36.0) continue;  // within 6 blocks of the target cell
                // Only acquire once the bobber is floating on the surface: in
                // flight it is higher and falling fast, which must not be read
                // as a bite. Resting bobber feet are just below the surface top.
                if (entity.position.y < waterPos_.y + 0.45 || entity.position.y > waterPos_.y + 1.2) continue;
                const int rank = typed ? 0 : 1;
                if (rank < bestRank || (rank == bestRank && horizontal < bestDistance)) {
                    bestRank = rank;
                    bestDistance = static_cast<float>(horizontal);
                    bobber = &entity;
                }
            }
            if (bobber) {
                bobberId_ = bobber->id;
                logger::debug("fish: bobber acquired id={} type={} pos {:.2f} {:.2f} {:.2f}", bobber->id, bobber->type,
                              bobber->position.x, bobber->position.y, bobber->position.z);
                bobberRestY_ = static_cast<float>(bobber->position.y);
                bobberPrevY_ = bobberRestY_;
                bobberRestSum_ = 0;
                bobberRestCount_ = 0;
                bobberBelowTicks_ = 0;
                bobberFoundTicks_ = 0;
            }
        }
        if (bobber) {
            hookSeen_ = true;
            failedCasts_ = 0;
            bobberGoneTicks_ = 0;
            ++bobberFoundTicks_;
            const float y = static_cast<float>(bobber->position.y);
            if (bobberFoundTicks_ >= 20 && bobberFoundTicks_ <= 50) {
                // Settling window (after the landing bounce): average float height.
                bobberRestSum_ += y;
                bobberRestY_ = bobberRestSum_ / static_cast<float>(++bobberRestCount_);
            }
            if (bobberFoundTicks_ > 50) {
                // The bite: the fish has come to the white bobber (bubbles trail
                // to it) and the bobber plunges under, well below its resting
                // level — sustained, not a single wave dip.
                const float plunge = bobberPrevY_ - y;
                const float belowRest = bobberRestY_ - y;
                bobberBelowTicks_ = belowRest > 0.20f ? bobberBelowTicks_ + 1 : 0;
                if (bobberBelowTicks_ >= 2 || plunge > 0.14f) {
                    logger::debug("fish: bite detected (plunge {:.3f} belowRest {:.3f}), reeling", plunge, belowRest);
                    reelTargetId_ = bobberId_;
                    next(Phase::Reel);
                    return pause;
                }
            }
            bobberPrevY_ = y;
        } else if (bobberId_ && ++bobberGoneTicks_ > 10) {
            bobberId_ = 0;
            reelTargetId_ = 0;
            next(Phase::Reel);
            return pause;
        }
        if (!hookSeen_ && phaseTicks_ > 80) {
            // The bobber never appeared: the cast did not take. Aim again and
            // retry a few times before giving up.
            logger::debug("fish: bobber never appeared within 80 ticks (attempt {})", failedCasts_ + 1);
            if (++failedCasts_ > 5)
                return fail("The bobber never lands in water; stand at open water facing it and retry");
            next(Phase::Cast);
            return pause;
        }
        if (phaseTicks_ > 700) {  // ~35 s without a bite: reel in and recast
            reelTargetId_ = bobberId_;
            next(Phase::Reel);
            return pause;
        }
        return pause;
    }
    if (phase_ == Phase::Reel) {
        if (phaseTicks_ <= 1) bobberId_ = 0;
        // Click again every few ticks until the bobber is actually gone: a
        // single click can be swallowed (slot change not yet known, queue busy).
        if (player.selectedSlot() == rodSlot_ && !player.slotChangePending() && phaseTicks_ % 4 == 1)
            player.useHeldItem();
        bool bobberGone = reelTargetId_ == 0;
        if (!bobberGone) {
            bobberGone = true;
            for (const auto& entity : player.entities())
                if (entity.id == reelTargetId_) { bobberGone = false; break; }
        }
        if (bobberGone || phaseTicks_ > 30) {
            // The catch flies straight into the inventory when reeled in:
            // no walking to pick anything up, Baritone stays in place.
            reelTargetId_ = 0;
            next(Phase::Spot);
        }
        return pause;
    }
    return pause;
}

}  // namespace baritone

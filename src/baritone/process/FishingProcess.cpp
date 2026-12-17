#include "baritone/process/FishingProcess.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "baritone/Baritone.h"
#include "baritone/Settings.h"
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
    next(Phase::Spot);
}

std::string FishingProcess::displayName() const {
    static constexpr const char* names[] = {"finding water", "casting", "waiting for a bite", "reeling in", "picking up the catch"};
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
        return yawDiff < 8.0 && pitchDiff < 8.0;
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
        if (aimAtWater()) {
            controls.setInput(Input::ClickRight, true);
            hookSeen_ = false;
            hookMinY_ = 1e9f;
            next(Phase::Wait);
        }
        return pause;
    }
    if (phase_ == Phase::Wait) {
        // Keep the rod cast direction: small corrections only near the start.
        if (phaseTicks_ < 10) aimAtWater();
        const EntityInfo* hook = nullptr;
        float bestDistance = 1e9f;
        for (const auto& entity : player.entities()) {
            if (entity.type != "minecraft:fishing_hook") continue;
            const float distance = static_cast<float>((entity.position - Vec3d::center(waterPos_)).lengthSq());
            if (distance < bestDistance) {
                bestDistance = distance;
                hook = &entity;
            }
        }
        if (hook && bestDistance < 16.0f) {
            hookSeen_ = true;
            const float y = static_cast<float>(hook->position.y);
            hookMinY_ = std::min(hookMinY_, y);
            const float surfaceY = static_cast<float>(waterPos_.y) + 0.85f;
            if (y < surfaceY - 0.22f) {
                next(Phase::Reel);
                return pause;
            }
        }
        if (phaseTicks_ > 700) {  // ~35 s without a bite: reel in and recast
            next(Phase::Reel);
            return pause;
        }
        if (hookSeen_ && !hook && phaseTicks_ > 60) {  // bobber vanished: reel in
            next(Phase::Reel);
            return pause;
        }
        return pause;
    }
    if (phase_ == Phase::Reel) {
        if (phaseTicks_ <= 1 && player.selectedSlot() == rodSlot_) controls.setInput(Input::ClickRight, true);
        if (phaseTicks_ > 6) {
            pickupPos_.reset();
            pickupWaitTicks_ = 0;
            next(Phase::Pickup);
        }
        return pause;
    }
    // Pickup: walk over the nearest dropped item, then recast.
    const BlockPos feet = baritone_.playerFeet();
    std::optional<BlockPos> nearest;
    double bestDistance = 1e18;
    for (const auto& entity : player.entities()) {
        if (!entity.isItem) continue;
        const double distance = (entity.position - player.position()).lengthSq();
        if (distance < bestDistance) {
            bestDistance = distance;
            nearest = BlockPos{static_cast<int>(std::floor(entity.position.x)),
                               static_cast<int>(std::floor(entity.position.y + 0.1)),
                               static_cast<int>(std::floor(entity.position.z))};
        }
    }
    if (nearest && bestDistance > 2.25) {
        pickupPos_ = nearest;
        pickupWaitTicks_ = 0;
        return PathingCommand{std::make_shared<GoalNear>(*nearest, 1), PathingCommandType::RevalidateGoalAndPath};
    }
    if (pickupPos_ && feet.distSq(*pickupPos_) <= 4) {
        next(Phase::Spot);
        return pause;
    }
    if (++pickupWaitTicks_ > 60) {  // nothing (left) to pick up
        next(Phase::Spot);
        return pause;
    }
    return pause;
}

}  // namespace baritone

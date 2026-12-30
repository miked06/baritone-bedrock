#include "baritone/process/ComposterProcess.h"

#include <cmath>
#include <format>
#include <unordered_set>

#include "baritone/Baritone.h"

namespace baritone {
namespace {

// Compostable items, best (100%) first. Names only; presence is probed live.
const std::vector<std::string>& compostables() {
    static const std::vector<std::string> items{
        "minecraft:wheat_seeds", "minecraft:beetroot_seeds", "minecraft:melon_seeds", "minecraft:pumpkin_seeds",
        "minecraft:wheat", "minecraft:carrot", "minecraft:potato", "minecraft:beetroot", "minecraft:melon_slice",
        "minecraft:pumpkin", "minecraft:cactus", "minecraft:sugar_cane", "minecraft:bamboo", "minecraft:kelp",
        "minecraft:seagrass", "minecraft:oak_leaves", "minecraft:spruce_leaves", "minecraft:birch_leaves",
        "minecraft:jungle_leaves", "minecraft:acacia_leaves", "minecraft:dark_oak_leaves", "minecraft:mangrove_leaves",
        "minecraft:cherry_leaves", "minecraft:pale_oak_leaves", "minecraft:azalea_leaves", "minecraft:flowering_azalea_leaves",
        "minecraft:cookie", "minecraft:bread", "minecraft:apple", "minecraft:hay_block"};
    return items;
}
bool isCompostable(const HotbarStack& s) {
    static const std::unordered_set<std::string> set(compostables().begin(), compostables().end());
    return set.contains(s.name);
}

}  // namespace

void ComposterProcess::start(BlockPos station) {
    onLostControl();
    station_ = station;
    active_ = true;
    succeeded_ = false;
    failure_.clear();
    ticks_ = idleTicks_ = 0;
    produced_ = 0;
    boneMealSeen_ = baritone_.player().countItem("minecraft:bone_meal");
}

std::string ComposterProcess::displayName() const {
    return std::format("Composting ({} bone meal made)", produced_);
}

std::optional<PathingCommand> ComposterProcess::fail(std::string reason) {
    failure_ = std::move(reason);
    baritone_.logDirect(failure_, true);
    onLostControl();
    return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
}

std::optional<PathingCommand> ComposterProcess::onTick(bool calcFailed, bool safe) {
    if (!active_ || !baritone_.liveContext()) return std::nullopt;
    auto& player = baritone_.player();
    CalculationContext& ctx = *baritone_.liveContext();
    const PathingCommand pause{nullptr, PathingCommandType::RequestPause};
    ++ticks_;
    if (calcFailed) return fail("Composting stopped: path failure");
    if (ticks_ > 20 * 60 * 20) return fail("Composting stopped: twenty-minute deadline reached");

    const BlockProps& props = ctx.props(station_.x, station_.y, station_.z);
    if (props.name != "minecraft:composter") return fail("The registered block is not a composter");

    // Harvests land straight in the inventory: track production by delta.
    const int boneMealNow = player.countItem("minecraft:bone_meal");
    if (boneMealNow > boneMealSeen_) {
        produced_ += boneMealNow - boneMealSeen_;
        boneMealSeen_ = boneMealNow;
        idleTicks_ = 0;
        baritone_.logDirect(std::format("Composter: {} bone meal made so far", produced_));
    }

    if (baritone_.playerFeet().distSq(station_) > 9) {
        if (!safe) return pause;
        return PathingCommand{std::make_shared<GoalGetToBlock>(station_), PathingCommandType::RevalidateGoalAndPath};
    }

    if (!safe || player.slotChangePending() || player.inventoryMovePending()) return pause;
    if (!baritone_.inventory().selectItem(isCompostable, true)) {
        // No compostables left: once production also settles, we are done.
        if (++idleTicks_ > 20 * 10) {
            if (produced_ > 0) {
                succeeded_ = true;
                baritone_.logDirect(std::format("Composting complete: {} bone meal made", produced_));
                onLostControl();
                return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
            }
            return fail("No compostable items in the inventory (seeds/crops needed; main-inventory items require allowInventory)");
        }
        return pause;
    }
    idleTicks_ = 0;

    MovementState& controls = baritone_.controls();
    Vec3d top{station_.x + 0.5, station_.y + 1.0, station_.z + 0.5};
    Rotation rot = rotation_utils::calcRotationFromVec3d(player.eyePosition(), top, player.rotation());
    auto hit = rayTrace(ctx.bsi, player.eyePosition(), rot, player.blockReachDistance());
    if (!hit || hit->pos != station_) return pause;
    controls.setTarget({rot, true});

    ExecContext ec{player, ctx, baritone_.inventory(), baritone_.playerFeet()};
    // Click whenever aimed (the Bot's right-click timer paces the actual
    // clicks); inserting into a composter only registers on a small
    // fraction of clicks on this build, so volume matters more than cadence.
    if (ec.isLookingAt(station_)) controls.setInput(Input::ClickRight, true);
    return pause;
}

}  // namespace baritone

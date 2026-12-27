#include "baritone/process/FarmLoopProcess.h"

#include <format>
#include <unordered_set>

#include "baritone/Baritone.h"

namespace baritone {
namespace {
// Crop drops worth depositing after a farm cycle (mirrors FarmProcess).
const std::unordered_set<std::string>& cropDrops() {
    static const std::unordered_set<std::string> drops{
        "minecraft:wheat", "minecraft:wheat_seeds", "minecraft:carrot", "minecraft:potato", "minecraft:poisonous_potato",
        "minecraft:beetroot", "minecraft:beetroot_seeds", "minecraft:melon_slice", "minecraft:pumpkin",
        "minecraft:sugar_cane", "minecraft:cactus", "minecraft:nether_wart", "minecraft:cocoa_beans", "minecraft:bamboo",
    };
    return drops;
}
}  // namespace

void FarmLoopProcess::start(BlockPos center, int range, std::string chest, int waitSeconds) {
    stop();
    center_ = center;
    range_ = range;
    chest_ = std::move(chest);
    waitTargetTicks_ = waitTicks_ = static_cast<uint64_t>(waitSeconds) * 20;
    failure_.clear();
    succeeded_ = false;
    active_ = true;
    farmRunning_ = false;
    depositInFlight_ = false;
    phase_ = Phase::Farm;
    ticks_ = phaseTicks_ = 0;
    cycles_ = 0;
    totalHarvested_ = 0;
    lastHarvested_ = 0;
    depositQueue_.clear();
    baritone_.logDirect(std::format("Farm loop started: field at {} {}, deposit chest '{}', growth wait {}s",
                                     center_.x, center_.z, chest_, waitSeconds));
}

void FarmLoopProcess::stop() {
    if (active_) {
        baritone_.farm().onLostControl();
        baritone_.storage().onLostControl();
    }
    active_ = false;
    farmRunning_ = false;
    depositInFlight_ = false;
    phase_ = Phase::Done;
}

void FarmLoopProcess::fail(const std::string& reason) {
    failure_ = reason;
    baritone_.logDirect("Farm loop stopped: " + reason, true);
    stop();
}

int FarmLoopProcess::carriedCrops() const {
    int total = 0;
    for (const auto& item : cropDrops()) total += baritone_.player().countItem(item);
    return total;
}

void FarmLoopProcess::beginDeposit() {
    depositQueue_.clear();
    // Keep a replant reserve in the inventory: harvested seeds/carrot/potato
    // are the next cycle's planting stock. Deposit only the excess.
    const auto reserveFor = [](const std::string& item) {
        static const std::unordered_set<std::string> seeds{
            "minecraft:wheat_seeds", "minecraft:beetroot_seeds", "minecraft:carrot", "minecraft:potato",
            "minecraft:melon_seeds", "minecraft:pumpkin_seeds", "minecraft:nether_wart"};
        return seeds.contains(item) ? 64 : 0;
    };
    for (const auto& item : cropDrops()) {
        const int count = baritone_.player().countItem(item) - reserveFor(item);
        if (count > 0) depositQueue_.emplace_back(item, count);
    }
    depositInFlight_ = false;
    phaseTicks_ = 0;
    phase_ = depositQueue_.empty() ? Phase::Wait : Phase::Deposit;
    waitTicks_ = lastHarvested_ > 0 ? 100 : waitTargetTicks_;
}

void FarmLoopProcess::tick() {
    if (!active_) return;
    ++ticks_;
    ++phaseTicks_;
    if (ticks_ > 20ull * 60 * 60 * 4) {
        fail("four-hour deadline reached");
        return;
    }
    switch (phase_) {
        case Phase::Farm: {
            if (!farmRunning_) {
                dropsBefore_ = carriedCrops();
                baritone_.farm().farm(range_, center_);
                farmRunning_ = true;
                phaseTicks_ = 0;
                return;
            }
            if (baritone_.farm().isActive()) return;
            farmRunning_ = false;
            const int harvested = std::max(0, carriedCrops() - dropsBefore_);
            lastHarvested_ = harvested;
            totalHarvested_ += harvested;
            ++cycles_;
            if (!baritone_.farm().failure().empty())
                baritone_.logDirect(std::format("Farm loop: farm cycle ended with a failure ({}); depositing what was gathered",
                                                baritone_.farm().failure()), true);
            baritone_.logDirect(std::format("Farm loop: cycle {} done, {} crop(s) harvested ({} total), depositing at '{}'",
                                            cycles_, harvested, totalHarvested_, chest_));
            beginDeposit();
            return;
        }
        case Phase::Deposit: {
            if (depositQueue_.empty()) {
                phase_ = Phase::Wait;
                phaseTicks_ = 0;
                return;
            }
            auto& storage = baritone_.storage();
            if (depositInFlight_) {
                if (storage.isActive()) return;
                depositInFlight_ = false;
                const int removed = std::max(0, depositBefore_ - baritone_.player().countItem(depositItem_));
                if (removed <= 0 && !storage.failure().empty()) {
                    fail(std::format("deposit of {} at '{}' failed: {}", depositItem_, chest_, storage.failure()));
                    return;
                }
                if (removed > 0)
                    baritone_.logDirect(std::format("Farm loop: deposited {} {} at '{}'", removed, depositItem_, chest_));
                depositQueue_.erase(depositQueue_.begin());
                phaseTicks_ = 0;
                return;
            }
            depositItem_ = depositQueue_.front().first;
            const int count = std::min(depositQueue_.front().second, baritone_.player().countItem(depositItem_));
            if (count <= 0) {
                depositQueue_.erase(depositQueue_.begin());
                return;
            }
            depositBefore_ = count;
            try {
                storage.start(chest_, depositItem_, count, false, false);
            } catch (const std::exception& error) {
                fail(std::format("cannot deposit {} at '{}': {}", depositItem_, chest_, error.what()));
                return;
            }
            depositInFlight_ = true;
            return;
        }
        case Phase::Wait: {
            if (phaseTicks_ >= waitTicks_) {
                baritone_.logDirect("Farm loop: starting the next cycle");
                phase_ = Phase::Farm;
                farmRunning_ = false;
                phaseTicks_ = 0;
            }
            return;
        }
        case Phase::Done:
            return;
    }
}

}  // namespace baritone

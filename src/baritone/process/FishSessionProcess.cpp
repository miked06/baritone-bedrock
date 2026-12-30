#include "baritone/process/FishSessionProcess.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_set>

#include "baritone/Baritone.h"
#include "baritone/process/FishingProcess.h"

namespace baritone {
namespace {

const std::unordered_set<std::string>& fishFamily() {
    static const std::unordered_set<std::string> items{
        "minecraft:cod", "minecraft:salmon", "minecraft:tropical_fish", "minecraft:pufferfish",
        "minecraft:cooked_cod", "minecraft:cooked_salmon"};
    return items;
}
const std::unordered_set<std::string>& junkItems() {
    static const std::unordered_set<std::string> items{
        "minecraft:leather", "minecraft:bone", "minecraft:string", "minecraft:stick", "minecraft:bowl",
        "minecraft:water_bottle", "minecraft:leather_boots", "minecraft:leather_helmet", "minecraft:leather_chestplate",
        "minecraft:leather_leggings", "minecraft:rotten_flesh", "minecraft:ink_sac", "minecraft:tripwire_hook",
        "minecraft:poisonous_potato", "minecraft:lily_pad"};
    return items;
}
const std::unordered_set<std::string>& treasureItems() {
    static const std::unordered_set<std::string> items{
        "minecraft:name_tag", "minecraft:saddle", "minecraft:nautilus_shell", "minecraft:experience_bottle",
        "minecraft:enchanted_book", "minecraft:enchanted_bow"};
    return items;
}
bool isJunkName(const std::string& name) { return junkItems().contains(name); }
bool isTreasureName(const std::string& name) { return treasureItems().contains(name); }

// (fuel item, smelt capacity in items)
const std::vector<std::pair<const char*, int>>& fuels() {
    static const std::vector<std::pair<const char*, int>> list{
        {"minecraft:coal", 8}, {"minecraft:charcoal", 8}, {"minecraft:blaze_powder", 8}, {"minecraft:coal_block", 80},
        {"minecraft:dried_kelp_block", 20}, {"minecraft:lava_bucket", 100}, {"minecraft:oak_planks", 2},
        {"minecraft:spruce_planks", 2}, {"minecraft:birch_planks", 2}, {"minecraft:jungle_planks", 2},
        {"minecraft:acacia_planks", 2}, {"minecraft:dark_oak_planks", 2}, {"minecraft:mangrove_planks", 2},
        {"minecraft:cherry_planks", 2}, {"minecraft:pale_oak_planks", 2}, {"minecraft:bamboo_planks", 2},
        {"minecraft:crimson_planks", 2}, {"minecraft:warped_planks", 2}};
    return list;
}

}  // namespace

std::pair<std::string, int> FishSessionProcess::pickFuel(const PlayerContext& player) {
    for (const auto& [name, capacity] : fuels())
        if (player.countItem(name) > 0) return {name, capacity};
    return {"", 0};
}

void FishSessionProcess::start(std::string depositLocation, std::string cookLocation, int cookThreshold, bool trashJunk, int fishTarget) {
    stop();
    depositLocation_ = std::move(depositLocation);
    cookLocation_ = std::move(cookLocation);
    cookThreshold_ = cookThreshold;
    trashJunk_ = trashJunk;
    fishTarget_ = fishTarget;
    succeeded_ = false;
    failure_.clear();
    fishCaught_ = junkCaught_ = treasureCaught_ = 0;
    cookQueue_.clear();
    depositQueue_.clear();
    cookRunning_ = depositRunning_ = false;
    ticks_ = phaseTicks_ = 0;
    phase_ = Phase::Fish;
    active_ = true;
    returning_ = false;
    fishSpot_ = baritone_.playerFeet();
    lastCounts_ = snapshotCounts();
    baritone_.logDirect(std::format("Fishing session started{}: cooking at '{}' from {} raw fish, depositing at '{}', junk {}",
                                    depositLocation_.empty() && cookLocation_.empty() ? "" : " (enhanced)",
                                    cookLocation_.empty() ? "-" : cookLocation_, cookThreshold_,
                                    depositLocation_.empty() ? "-" : depositLocation_, trashJunk_ ? "deposited" : "kept"));
}

void FishSessionProcess::stop() {
    if (active_) {
        stopFishing();
        baritone_.workshop().onLostControl();
        baritone_.storage().onLostControl();
        if (returning_) baritone_.customGoal().onLostControl();
    }
    active_ = false;
    returning_ = false;
    phase_ = Phase::Done;
}

void FishSessionProcess::fail(const std::string& reason) {
    failure_ = reason;
    baritone_.logDirect("Fishing session stopped: " + reason, true);
    stop();
}

void FishSessionProcess::stopFishing() { baritone_.fishing().onLostControl(); }

std::map<std::string, int> FishSessionProcess::snapshotCounts() const {
    std::map<std::string, int> counts;
    auto& player = baritone_.player();
    for (int slot = 0; slot < 36; ++slot) {
        const HotbarStack stack = player.hotbar(slot);
        if (stack.empty()) continue;
        std::string key = stack.name;
        // Water bottles share the potion id in 1.26; key them by zero data.
        if (stack.name == "minecraft:potion" && stack.potionData == 0) key += "#water";
        counts[key] += stack.count;
        if (!stack.enchantments.empty() && stack.name != "minecraft:fishing_rod") counts["#treasure:" + key] += stack.count;
    }
    return counts;
}

void FishSessionProcess::updateCounters() {
    auto now = snapshotCounts();
    for (const auto& [key, count] : now) {
        const int before = lastCounts_.count(key) ? lastCounts_[key] : 0;
        const int delta = count - before;
        if (delta <= 0) continue;
        std::string name = key;
        if (name.rfind("#treasure:", 0) == 0) {
            treasureCaught_ += delta;
            continue;
        }
        if (name == "minecraft:potion#water") {
            junkCaught_ += delta;
            continue;
        }
        if (fishFamily().contains(name))
            fishCaught_ += delta;
        else if (isTreasureName(name))
            treasureCaught_ += delta;
        else if (isJunkName(name))
            junkCaught_ += delta;
    }
    lastCounts_ = std::move(now);
}

int FishSessionProcess::rawFishTotal() const {
    return baritone_.player().countItem("minecraft:cod") + baritone_.player().countItem("minecraft:salmon");
}

int FishSessionProcess::emptySlots() const {
    int empty = 0;
    for (int slot = 0; slot < 36; ++slot)
        if (baritone_.player().hotbar(slot).empty()) ++empty;
    return empty;
}

void FishSessionProcess::resumeFishing() {
    phase_ = Phase::Fish;
    phaseTicks_ = 0;
    cookRunning_ = depositRunning_ = false;
    lastCounts_ = snapshotCounts();
    // Cook/deposit trips end at the furnace/chest, away from the water:
    // walk back to the fishing spot before casting again.
    returning_ = baritone_.playerFeet().distSq(fishSpot_) > 4;
    if (returning_) {
        baritone_.customGoal().setGoalAndPath(std::make_shared<GoalNear>(fishSpot_, 1));
        baritone_.logDirect("Fishing session: returning to the fishing spot");
        return;
    }
    baritone_.fishing().start();
    baritone_.logDirect(std::format("Fishing session: resuming ({} fish, {} junk, {} treasure caught)", fishCaught_, junkCaught_, treasureCaught_));
}

void FishSessionProcess::beginCook() {
    fishSpot_ = baritone_.playerFeet();
    stopFishing();
    cookQueue_.clear();
    if (baritone_.player().countItem("minecraft:cod") > 0) cookQueue_.emplace_back("minecraft:cod", "minecraft:cooked_cod");
    if (baritone_.player().countItem("minecraft:salmon") > 0) cookQueue_.emplace_back("minecraft:salmon", "minecraft:cooked_salmon");
    if (cookQueue_.empty()) {
        resumeFishing();
        return;
    }
    phase_ = Phase::Cook;
    phaseTicks_ = 0;
    cookRunning_ = false;
    baritone_.logDirect(std::format("Fishing session: cooking {} raw fish type(s) at '{}'", cookQueue_.size(), cookLocation_));
}

void FishSessionProcess::beginDeposit() {
    depositQueue_.clear();
    auto& player = baritone_.player();
    const auto add = [&](const std::string& item) {
        const int count = player.countItem(item);
        if (count > 0) depositQueue_.emplace_back(item, count);
    };
    for (const auto& item : fishFamily()) add(item);
    if (trashJunk_)
        for (const auto& item : junkItems()) add(item);
    for (const auto& item : treasureItems()) add(item);
    // Nothing depositable right now (buried under non-catch stacks):
    // back off instead of stopping/restarting the fishing every cycle.
    if (depositQueue_.empty()) {
        depositCooldownUntil_ = ticks_ + 20 * 60;
        return;
    }
    fishSpot_ = baritone_.playerFeet();
    stopFishing();
    phase_ = Phase::Deposit;
    phaseTicks_ = 0;
    depositRunning_ = false;
    baritone_.logDirect(std::format("Fishing session: depositing {} item type(s) at '{}'", depositQueue_.size(), depositLocation_));
}

void FishSessionProcess::tick() {
    if (!active_) return;
    ++ticks_;
    ++phaseTicks_;
    if (ticks_ > 20ull * 60 * 60 * 4) {
        fail("four-hour deadline reached");
        return;
    }
    switch (phase_) {
        case Phase::Fish: {
            if (returning_) {
                if (baritone_.playerFeet().distSq(fishSpot_) <= 4) {
                    returning_ = false;
                    baritone_.fishing().start();
                    baritone_.logDirect(std::format("Fishing session: resuming ({} fish, {} junk, {} treasure caught)", fishCaught_, junkCaught_, treasureCaught_));
                }
                return;
            }
            auto& fishing = baritone_.fishing();
            if (!fishing.isActive()) {
                if (!fishing.failure().empty()) {
                    fail(fishing.failure());
                    return;
                }
                fishing.start();
                return;
            }
            if (ticks_ % 100 == 0) {
                updateCounters();
                if (fishTarget_ > 0 && fishCaught_ >= fishTarget_) {
                    succeeded_ = true;
                    baritone_.logDirect(std::format("Fishing session: catch target reached ({} fish)", fishCaught_));
                    stop();
                    return;
                }
                if (!cookLocation_.empty() && rawFishTotal() >= cookThreshold_) {
                    beginCook();
                    return;
                }
                if (!depositLocation_.empty() && emptySlots() <= 2 && ticks_ >= depositCooldownUntil_) {
                    beginDeposit();
                    return;
                }
            }
            return;
        }
        case Phase::Cook: {
            auto& workshop = baritone_.workshop();
            if (!cookRunning_) {
                if (cookQueue_.empty()) {
                    resumeFishing();
                    return;
                }
                auto [raw, cooked] = cookQueue_.front();
                cookQueue_.erase(cookQueue_.begin());
                const int available = baritone_.player().countItem(raw);
                if (available <= 0) return;
                auto [fuel, capacity] = pickFuel(baritone_.player());
                const int fuelAvailable = fuel.empty() ? 0 : baritone_.player().countItem(fuel);
                if (fuel.empty()) {
                    baritone_.logDirect(std::format("Fishing session: no furnace fuel to cook {} ({}), leaving raw", raw, available), true);
                    return;
                }
                const int toCook = std::min(available, fuelAvailable * capacity);
                const int toBurn = (toCook + capacity - 1) / capacity;
                const auto& locations = baritone_.storage().locations();
                const auto found = locations.find(cookLocation_);
                if (found == locations.end()) {
                    fail("cook location was removed");
                    return;
                }
                try {
                    workshop.start({found->second}, raw, cooked, toCook, fuel, toBurn);
                } catch (const std::exception& error) {
                    baritone_.logDirect(std::format("Fishing session: cooking {} failed ({})", raw, error.what()), true);
                    return;
                }
                cookRunning_ = true;
                phaseTicks_ = 0;
                return;
            }
            if (workshop.isActive()) {
                if (phaseTicks_ > 20 * 60 * 3) {
                    workshop.onLostControl();
                    cookRunning_ = false;
                    baritone_.logDirect("Fishing session: cooking timed out, moving on", true);
                }
                return;
            }
            cookRunning_ = false;
            if (!workshop.failure().empty())
                baritone_.logDirect(std::format("Fishing session: cooking ended with a failure ({})", workshop.failure()), true);
            return;
        }
        case Phase::Deposit: {
            auto& storage = baritone_.storage();
            if (depositRunning_) {
                if (storage.isActive()) return;
                depositRunning_ = false;
                const int removed = std::max(0, depositBefore_ - baritone_.player().countItem(depositItem_));
                if (removed > 0)
                    baritone_.logDirect(std::format("Fishing session: deposited {} {}", removed, depositItem_));
                else if (!storage.failure().empty())
                    baritone_.logDirect(std::format("Fishing session: deposit of {} failed ({})", depositItem_, storage.failure()), true);
                depositQueue_.erase(depositQueue_.begin());
                phaseTicks_ = 0;
                return;
            }
            if (depositQueue_.empty()) {
                resumeFishing();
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
                storage.start(depositLocation_, depositItem_, count, false, false);
            } catch (const std::exception& error) {
                baritone_.logDirect(std::format("Fishing session: cannot deposit {} at '{}' ({})", depositItem_, depositLocation_, error.what()), true);
                depositQueue_.erase(depositQueue_.begin());
                return;
            }
            depositRunning_ = true;
            return;
        }
        case Phase::Done:
            return;
    }
}

}  // namespace baritone

#include "baritone/process/PenLoopProcess.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_set>

#include "baritone/Baritone.h"
#include "baritone/process/AnimalProcess.h"

namespace baritone {
namespace {

const std::unordered_set<std::string>& productsFor(const std::string& species) {
    static const std::unordered_map<std::string, std::unordered_set<std::string>> table{
        {"minecraft:cow", {"minecraft:leather", "minecraft:beef", "minecraft:cooked_beef"}},
        {"minecraft:mooshroom", {"minecraft:leather", "minecraft:beef", "minecraft:mushroom_stew"}},
        {"minecraft:sheep", {"minecraft:mutton", "minecraft:cooked_mutton"}},
        {"minecraft:chicken", {"minecraft:chicken", "minecraft:cooked_chicken", "minecraft:feather"}},
        {"minecraft:pig", {"minecraft:porkchop", "minecraft:cooked_porkchop"}},
        {"minecraft:rabbit", {"minecraft:rabbit", "minecraft:cooked_rabbit", "minecraft:rabbit_hide", "minecraft:rabbit_foot"}},
    };
    static const std::unordered_set<std::string> empty;
    const auto found = table.find(species);
    return found != table.end() ? found->second : empty;
}
bool isWool(const std::string& name) { return name.size() > 5 && name.ends_with("_wool"); }

}  // namespace

void PenLoopProcess::start(std::string species, std::string depositLocation, int babies, int keep, int radius, int growSeconds,
                           std::string nameFilter) {
    stop();
    if (species.find(':') == std::string::npos) species = "minecraft:" + species;
    species_ = std::move(species);
    depositLocation_ = std::move(depositLocation);
    nameFilter_ = std::move(nameFilter);
    babies_ = babies;
    keep_ = keep;
    radius_ = radius;
    growTicksLimit_ = static_cast<uint64_t>(growSeconds) * 20;
    speciesTypeId_ = AnimalProcess::typeIdFor(species_);
    center_ = baritone_.playerFeet();
    failure_.clear();
    cycles_ = babiesBred_ = harvested_ = 0;
    ticks_ = 0;
    active_ = true;
    beginPhase(Phase::Breed);
    baritone_.logDirect(std::format("Pen loop started for {} at {} {}: breed {} babies, harvest down to {} adults, deposit at '{}'",
                                    species_, center_.x, center_.z, babies_, keep_, depositLocation_));
}

void PenLoopProcess::stop() {
    if (active_) {
        baritone_.animals().onLostControl();
        baritone_.storage().onLostControl();
    }
    active_ = false;
    childRunning_ = depositRunning_ = false;
    phase_ = Phase::Done;
}

void PenLoopProcess::fail(const std::string& reason) {
    failure_ = reason;
    baritone_.logDirect("Pen loop stopped: " + reason, true);
    stop();
}

bool PenLoopProcess::matchesSpecies(const EntityInfo& e) const {
    if (!(e.type == species_ || (speciesTypeId_ && e.typeId == *speciesTypeId_))) return false;
    if (nameFilter_.empty()) return true;
    return e.customName.size() == nameFilter_.size() &&
           std::ranges::equal(e.customName, nameFilter_, [](char a, char b) { return std::tolower(a) == std::tolower(b); });
}

int PenLoopProcess::babyCount() const {
    int babies = 0;
    for (const auto& e : baritone_.player().entities()) {
        if (!matchesSpecies(e) || e.dead) continue;
        const BlockPos p{static_cast<int>(std::floor(e.position.x)), static_cast<int>(std::floor(e.position.y)),
                         static_cast<int>(std::floor(e.position.z))};
        if (p.distSq(center_) > static_cast<int64_t>(radius_) * radius_) continue;
        if (e.baby.value_or(false)) ++babies;
    }
    return babies;
}

void PenLoopProcess::beginPhase(Phase phase) {
    phase_ = phase;
    phaseTicks_ = 0;
    childRunning_ = false;
    sawBabies_ = false;
}

void PenLoopProcess::beginDeposit() {
    depositQueue_.clear();
    std::unordered_set<std::string> seen;
    for (int slot = 0; slot < 36; ++slot) {
        const HotbarStack stack = baritone_.player().hotbar(slot);
        if (stack.empty()) continue;
        const bool product = productsFor(species_).contains(stack.name) || (species_ == "minecraft:sheep" && isWool(stack.name));
        if (product && seen.insert(stack.name).second) {
            const int count = baritone_.player().countItem(stack.name);
            if (count > 0) depositQueue_.emplace_back(stack.name, count);
        }
    }
    // Eggs from a chicken pen are collected too.
    if (species_ == "minecraft:chicken") {
        const int eggs = baritone_.player().countItem("minecraft:egg");
        if (eggs > 0 && seen.insert("minecraft:egg").second) depositQueue_.emplace_back("minecraft:egg", eggs);
    }
    beginPhase(Phase::Deposit);
    if (!depositQueue_.empty())
        baritone_.logDirect(std::format("Pen loop: depositing {} product type(s) at '{}'", depositQueue_.size(), depositLocation_));
}

void PenLoopProcess::tick() {
    if (!active_) return;
    ++ticks_;
    ++phaseTicks_;
    if (ticks_ > 20ull * 60 * 60 * 6) {
        fail("six-hour deadline reached");
        return;
    }
    auto& animals = baritone_.animals();
    switch (phase_) {
        case Phase::Breed: {
            if (!childRunning_) {
                try {
                    animals.startBreeding(species_, babies_, radius_, nameFilter_);
                } catch (const std::exception& error) {
                    fail(error.what());
                    return;
                }
                childRunning_ = true;
                phaseTicks_ = 0;
                return;
            }
            if (animals.isActive()) return;
            childRunning_ = false;
            babiesBred_ += animals.completedCount();
            if (animals.lastStopWasError())
                baritone_.logDirect("Pen loop: breeding ended with a failure; continuing to grow/harvest phase", true);
            baritone_.logDirect(std::format("Pen loop: breeding done ({} babies so far), waiting for them to grow", babiesBred_));
            beginPhase(Phase::Grow);
            return;
        }
        case Phase::Grow: {
            const int babies = babyCount();
            if (babies > 0) sawBabies_ = true;
            if ((sawBabies_ && babies == 0) || phaseTicks_ >= growTicksLimit_) {
                if (sawBabies_ && babies == 0)
                    baritone_.logDirect("Pen loop: all babies grown up");
                else if (phaseTicks_ >= growTicksLimit_)
                    baritone_.logDirect(std::format("Pen loop: growth wait timed out ({} babies still young), harvesting anyway", babies), true);
                beginPhase(Phase::Harvest);
            }
            return;
        }
        case Phase::Harvest: {
            if (!childRunning_) {
                try {
                    animals.start(species_, true, 64, keep_, radius_, nameFilter_);
                } catch (const std::exception& error) {
                    fail(error.what());
                    return;
                }
                childRunning_ = true;
                phaseTicks_ = 0;
                return;
            }
            if (animals.isActive()) return;
            childRunning_ = false;
            harvested_ += animals.completedCount();
            if (animals.lastStopWasError())
                baritone_.logDirect("Pen loop: harvesting ended with a failure; continuing to deposit", true);
            ++cycles_;
            baritone_.logDirect(std::format("Pen loop: cycle {} done ({} harvested total), depositing products", cycles_, harvested_));
            beginDeposit();
            return;
        }
        case Phase::Deposit: {
            auto& storage = baritone_.storage();
            if (depositRunning_) {
                if (storage.isActive()) return;
                depositRunning_ = false;
                const int removed = std::max(0, depositBefore_ - baritone_.player().countItem(depositItem_));
                if (removed > 0)
                    baritone_.logDirect(std::format("Pen loop: deposited {} {}", removed, depositItem_));
                else if (!storage.failure().empty())
                    baritone_.logDirect(std::format("Pen loop: deposit of {} failed ({})", depositItem_, storage.failure()), true);
                depositQueue_.erase(depositQueue_.begin());
                phaseTicks_ = 0;
                return;
            }
            if (depositQueue_.empty()) {
                baritone_.logDirect(std::format("Pen loop: cycle {} complete, starting the next breed", cycles_));
                beginPhase(Phase::Breed);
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
                baritone_.logDirect(std::format("Pen loop: cannot deposit {} at '{}' ({})", depositItem_, depositLocation_, error.what()), true);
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

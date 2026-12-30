#include "baritone/process/AnimalProcess.h"
#include "baritone/Baritone.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <unordered_map>
namespace baritone {
namespace {
const std::unordered_map<std::string, std::vector<std::string>> diets{
    {"minecraft:cow", {"minecraft:wheat"}}, {"minecraft:mooshroom", {"minecraft:wheat"}},
    {"minecraft:sheep", {"minecraft:wheat"}}, {"minecraft:chicken", {"minecraft:wheat_seeds", "minecraft:beetroot_seeds", "minecraft:melon_seeds", "minecraft:pumpkin_seeds"}},
    {"minecraft:pig", {"minecraft:carrot", "minecraft:potato", "minecraft:beetroot"}},
    {"minecraft:rabbit", {"minecraft:carrot", "minecraft:golden_carrot", "minecraft:dandelion"}}
};
}
void AnimalProcess::start(std::string species, bool harvest, int count, int keep, int radius, std::string nameFilter) {
    if (species.find(':') == std::string::npos) species = "minecraft:" + species;
    if (!diets.contains(species)) throw std::invalid_argument("Supported animals: cow, mooshroom, sheep, chicken, pig, rabbit");
    if (count < 1 || count > 64 || keep < 2 || keep > 256 || radius < 1 || radius > 64) throw std::invalid_argument("Count 1..64, minimum kept adults 2..256, radius 1..64");
    onLostControl(); species_ = std::move(species); mode_ = harvest ? Mode::Harvest : Mode::Feed; requested_ = count; keep_ = keep; radius_ = radius;
    nameFilter_ = std::move(nameFilter);
    speciesTypeId_ = typeIdFor(species_);
    fedOnce_ = false; baselineDone_ = false; knownIds_.clear();
    lastStopError_ = false; lastCompleted_ = 0;
    completed_ = 0; actionTicks_ = 0; center_ = baritone_.playerFeet(); active_ = true;
}
void AnimalProcess::startBreeding(std::string species, int babies, int radius, std::string nameFilter) {
    start(std::move(species), false, babies, 2, radius, std::move(nameFilter));
    mode_ = Mode::BreedBabies;
}
void AnimalProcess::startShearing(std::string species, int count, int radius, std::string nameFilter) {
    std::string normalized = species.find(':') == std::string::npos ? "minecraft:" + species : species;
    if (normalized != "minecraft:sheep") throw std::invalid_argument("Shearing is for sheep");
    start(std::move(normalized), false, count, 2, radius, std::move(nameFilter));
    mode_ = Mode::Shear;
}
void AnimalProcess::startMilking(std::string species, int count, int radius, std::string nameFilter) {
    std::string normalized = species.find(':') == std::string::npos ? "minecraft:" + species : species;
    if (normalized != "minecraft:cow" && normalized != "minecraft:mooshroom") throw std::invalid_argument("Milking is for cows and mooshrooms");
    start(std::move(normalized), false, count, 2, radius, std::move(nameFilter));
    mode_ = Mode::Milk;
}
std::optional<uint32_t> AnimalProcess::typeIdFor(const std::string& normalizedSpecies) {
    // Actor type ids measured in game on 1.26.7101.0 via #entities after
    // summoning each species; the name strings are empty for most actors.
    static const std::unordered_map<std::string, uint32_t> ids = {
        {"minecraft:cow", 4875}, {"minecraft:pig", 4876}, {"minecraft:sheep", 4880},
        {"minecraft:chicken", 4874}, {"minecraft:rabbit", 4882}, {"minecraft:mooshroom", 4996},
    };
    const auto found = ids.find(normalizedSpecies);
    return found == ids.end() ? std::nullopt : std::optional<uint32_t>(found->second);
}
std::string AnimalProcess::displayName() const {
    const char* verb = mode_ == Mode::Harvest ? "Harvesting" : mode_ == Mode::Shear ? "Shearing" : mode_ == Mode::Milk ? "Milking" : "Breeding";
    return std::format("{} {}{}: {}/{}", verb, species_,
                       nameFilter_.empty() ? std::string{} : std::format(" named \"{}\"", nameFilter_), completed_, requested_);
}
std::optional<PathingCommand> AnimalProcess::onTick(bool failed, bool safe) {
    if (!active_) return std::nullopt;
    const bool harvest_ = mode_ == Mode::Harvest;
    const bool breedBabies_ = mode_ == Mode::BreedBabies;
    auto stop = [&](const std::string& reason, bool error) -> std::optional<PathingCommand> {
        lastStopError_ = error; lastCompleted_ = completed_;
        baritone_.logDirect(reason, error); onLostControl(); return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    };
    auto entities = baritone_.player().entities();
    const auto matchesSpecies = [&](const EntityInfo& e) {
        return e.type == species_ || (speciesTypeId_ && e.typeId == *speciesTypeId_);
    };
    const auto nameMatches = [&](const EntityInfo& e) {
        if (nameFilter_.empty()) return true;
        return e.customName.size() == nameFilter_.size() &&
               std::ranges::equal(e.customName, nameFilter_, [](char a, char b) { return std::tolower(a) == std::tolower(b); });
    };
    std::erase_if(entities, [&](const EntityInfo& e) {
        const BlockPos p{int(std::floor(e.position.x)), int(std::floor(e.position.y)), int(std::floor(e.position.z))};
        auto* ctx = baritone_.liveContext();
        return !matchesSpecies(e) || !nameMatches(e) || p.distSq(center_) > int64_t(radius_) * radius_ ||
            (ctx && !ctx->permitsModify(p)) || (!baritone_.selections().all().empty() && !baritone_.selections().contains(p));
    });
    if (breedBabies_) {
        // Newborns are matching animals that were not there at the baseline
        // (taken on the first tick) and appear after we started feeding.
        if (!baselineDone_) {
            for (const auto& e : entities) knownIds_.insert(e.id);
            baselineDone_ = true;
        } else {
            for (const auto& e : entities)
                if (knownIds_.insert(e.id).second && fedOnce_ && e.baby.value_or(false)) ++completed_;
        }
    }
    int adults = static_cast<int>(std::ranges::count_if(entities, [](const EntityInfo& e) { return !(e.baby && *e.baby) && !e.dead; }));
    if (completed_ >= requested_) return stop("Animal task complete", false);
    auto target = std::ranges::find_if(entities, [&](const EntityInfo& e) { return e.id == target_; });
    if (target_ && target == entities.end()) return stop("Animal target disappeared; completion was not confirmed", true);
    if (target != entities.end()) {
        if (harvest_ && (target->dead || (target->health && *target->health <= 0))) {
            ++completed_; target_ = 0; attempted_ = false; actionTicks_ = 0;
            return PathingCommand{nullptr, PathingCommandType::RequestPause};
        }
        if (mode_ == Mode::Feed && attempted_ && target->inLove.value_or(false)) {
            cooldowns_[target_] = std::chrono::steady_clock::now() + std::chrono::minutes(5);
            ++completed_; target_ = 0; attempted_ = false; actionTicks_ = 0;
            return PathingCommand{nullptr, PathingCommandType::RequestPause};
        }
    } else {
        if (harvest_ && adults <= keep_) return stop("Adult population reached the configured minimum; harvesting stopped", false);
        const auto now = std::chrono::steady_clock::now();
        std::erase_if(cooldowns_, [&](const auto& entry) { return entry.second <= now; });
        double nearest = 1e100;
        for (auto it = entities.begin(); it != entities.end(); ++it) {
            if ((it->baby && *it->baby) || it->dead || cooldowns_.contains(it->id)) continue;
            // In #breed mode the love flag is not trusted for skipping: on
            // 26.71 it reads true for the whole herd after one animal is fed.
            // Fed animals are excluded via cooldowns_ instead.
            if (mode_ == Mode::Feed && it->inLove && *it->inLove) continue;
            auto distance = (it->position - baritone_.player().position()).lengthSq();
            if (distance < nearest) { nearest = distance; target = it; }
        }
        if (target == entities.end()) return stop(std::format("No eligible adults with known age/state are available (matched {}, cooldowns {})", entities.size(), cooldowns_.size()), false);
        target_ = target->id; attempted_ = false; actionTicks_ = 0;
    }
    if (failed) return stop("No path to the selected animal", true);
    if (target->baby && *target->baby) {
        // Turned out to be a baby: cool it down and pick another adult.
        cooldowns_[target_] = std::chrono::steady_clock::now() + std::chrono::minutes(5);
        target_ = 0; attempted_ = false; actionTicks_ = 0;
        return PathingCommand{nullptr, PathingCommandType::RequestPause};
    }
    if (harvest_ && adults <= keep_) return stop("Adult population reached the configured minimum; harvesting stopped", false);
    const auto distance = (target->position - baritone_.player().position()).lengthSq();
    if (distance > 4) {
        auto p = target->position;
        return PathingCommand{std::make_shared<GoalNear>(BlockPos{int(std::floor(p.x)), int(std::floor(p.y)), int(std::floor(p.z))}, 1), PathingCommandType::RevalidateGoalAndPath};
    }
    if (!safe) return PathingCommand{nullptr, PathingCommandType::Defer};
    auto& player = baritone_.player();
    if (!harvest_) {
        const auto& food = diets.at(species_);
        const bool haveItem =
            mode_ == Mode::Shear ? baritone_.inventory().selectItem([](const HotbarStack& s) { return s.name == "minecraft:shears"; }, true)
            : mode_ == Mode::Milk ? baritone_.inventory().selectItem([](const HotbarStack& s) { return s.name == "minecraft:bucket"; }, true)
                                  : baritone_.inventory().selectItem([&](const HotbarStack& item) { return std::ranges::find(food, item.name) != food.end(); }, true);
        if (!haveItem) {
            // Ran out of buckets mid-run after successful milks: that is a
            // completion (more buckets = more milk), not a failure.
            if (mode_ == Mode::Milk && completed_ > 0) return stop("Animal task complete", false);
            return stop(mode_ == Mode::Shear ? "Missing shears" : mode_ == Mode::Milk ? "Missing bucket" : "Missing animal feed", true);
        }
        if (player.slotChangePending() || player.inventoryMovePending()) return PathingCommand{nullptr, PathingCommandType::RequestPause};
        if (!attempted_) {
            attempted_ = player.interactEntity(target_);
            if (attempted_) fedOnce_ = true;
        }
        if ((breedBabies_ || mode_ == Mode::Shear || mode_ == Mode::Milk) && attempted_ && actionTicks_ > 10) {
            // Action dispatched: cool this animal down and move to the next.
            // (#breed completion is the newborn appearing, not the love flag,
            // which reads true for the whole herd on this build.)
            cooldowns_[target_] = std::chrono::steady_clock::now() + std::chrono::minutes(5);
            if (!breedBabies_) ++completed_;
            target_ = 0; attempted_ = false; actionTicks_ = 0;
            return PathingCommand{nullptr, PathingCommandType::RequestPause};
        }
        if (++actionTicks_ > 100) {
            // Not confirmed in love: cool this animal down and try another
            // instead of abandoning the whole breeding run.
            cooldowns_[target_] = std::chrono::steady_clock::now() + std::chrono::minutes(5);
            target_ = 0; attempted_ = false; actionTicks_ = 0;
            return PathingCommand{nullptr, PathingCommandType::RequestPause};
        }
    } else {
        if (actionTicks_ % 10 == 0) player.attackEntity(target_);
        if (++actionTicks_ > 400) return stop("Animal harvest timed out; no kill was assumed", true);
    }
    return PathingCommand{nullptr, PathingCommandType::RequestPause};
}
}

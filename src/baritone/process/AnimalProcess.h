#pragma once
#include <chrono>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include "baritone/process/Process.h"
namespace baritone {
class AnimalProcess : public Process {
public:
    using Process::Process;
    // nameFilter (optional): only animals whose custom (name tag) name matches
    // (case-insensitive) are targeted.
    void start(std::string species, bool harvest, int count, int keep, int radius, std::string nameFilter = {});
    // #breed: like start(false, ...) but completion counts newborns of the
    // species appearing nearby, not feeds.
    void startBreeding(std::string species, int babies, int radius, std::string nameFilter = {});
    // #shear (sheep only): shear `count` sheep with held shears.
    void startShearing(std::string species, int count, int radius, std::string nameFilter = {});
    // #milk (cow/mooshroom): milk `count` animals with a held bucket.
    void startMilking(std::string species, int count, int radius, std::string nameFilter = {});
    const std::string& species() const { return species_; }
    // Outcome of the last run (for Bot-driven orchestrators like the pen loop):
    // completedCount is the finished units at stop time, lastStopWasError
    // distinguishes a confirmed completion from a failure stop.
    int completedCount() const { return lastCompleted_; }
    bool lastStopWasError() const { return lastStopError_; }
    // Numeric actor type for a species on this game build (the name string is
    // empty for most actors on 26.71, the numeric type is reliable). Measured
    // in game by summoning each species and reading #entities.
    static std::optional<uint32_t> typeIdFor(const std::string& normalizedSpecies);
    bool isActive() override { return active_; }
    void onLostControl() override { active_ = false; target_ = 0; attempted_ = false; }
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override;
private:
    enum class Mode { Feed, BreedBabies, Harvest, Shear, Milk };
    Mode mode_ = Mode::Feed;
    bool active_ = false, attempted_ = false;
    bool lastStopError_ = false;
    int lastCompleted_ = 0;
    bool fedOnce_ = false, baselineDone_ = false;
    std::string species_;
    std::string nameFilter_;
    std::optional<uint32_t> speciesTypeId_;
    int requested_ = 0, completed_ = 0, keep_ = 2, radius_ = 16, actionTicks_ = 0;
    BlockPos center_{};
    uint64_t target_ = 0;
    std::unordered_map<uint64_t, std::chrono::steady_clock::time_point> cooldowns_;
    std::unordered_set<uint64_t> knownIds_;
};
}

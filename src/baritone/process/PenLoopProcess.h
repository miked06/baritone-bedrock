#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "baritone/api/PlayerContext.h"

namespace baritone {
class Baritone;

// Breeding-pen loop (Bot-driven, like FarmLoopProcess): breed the herd,
// wait for the babies to grow up, harvest adults down to the kept
// population, deposit the animal products at a registered chest, repeat.
class PenLoopProcess {
public:
    explicit PenLoopProcess(Baritone& baritone) : baritone_(baritone) {}

    void start(std::string species, std::string depositLocation, int babies, int keep, int radius, int growSeconds, std::string nameFilter = {});
    void stop();
    bool active() const { return active_; }
    const std::string& failure() const { return failure_; }
    int cycles() const { return cycles_; }
    int babiesBred() const { return babiesBred_; }
    int harvested() const { return harvested_; }
    void tick();

private:
    enum class Phase { Breed, Grow, Harvest, Deposit, Done };
    void fail(const std::string& reason);
    bool matchesSpecies(const EntityInfo& e) const;
    int babyCount() const;
    void beginPhase(Phase phase);
    void beginDeposit();

    Baritone& baritone_;
    std::string species_, depositLocation_, nameFilter_, failure_;
    std::optional<uint32_t> speciesTypeId_;
    BlockPos center_{};
    int babies_ = 2, keep_ = 4, radius_ = 16;
    uint64_t growTicksLimit_ = 20ull * 60 * 25;
    Phase phase_ = Phase::Breed;
    bool active_ = false, childRunning_ = false, sawBabies_ = false;
    uint64_t ticks_ = 0, phaseTicks_ = 0;
    int cycles_ = 0, babiesBred_ = 0, harvested_ = 0;
    std::vector<std::pair<std::string, int>> depositQueue_;
    bool depositRunning_ = false;
    std::string depositItem_;
    int depositBefore_ = 0;
};

}  // namespace baritone

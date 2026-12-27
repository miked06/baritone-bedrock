#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"

namespace baritone {

class Baritone;

// #farmloop: repeats FarmProcess cycles (harvest ripe + replant + pick up
// drops), deposits every crop drop at a registered chest through
// StorageProcess, then returns to the field. When a cycle harvests nothing
// it waits for crops to grow before the next cycle. Driven by Bot::onTick,
// not a PathingProcess itself (same pattern as GatherProcess).
class FarmLoopProcess {
public:
    explicit FarmLoopProcess(Baritone& baritone) : baritone_(baritone) {}

    void start(BlockPos center, int range, std::string chest, int waitSeconds);
    void stop();
    bool active() const { return active_; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    int cycles() const { return cycles_; }
    int totalHarvested() const { return totalHarvested_; }
    void tick();

private:
    enum class Phase { Farm, Deposit, Wait, Done };
    int carriedCrops() const;
    void beginDeposit();
    void fail(const std::string& reason);

    Baritone& baritone_;
    BlockPos center_{};
    int range_ = 0;
    std::string chest_;
    Phase phase_ = Phase::Farm;
    bool active_ = false, succeeded_ = false, farmRunning_ = false, depositInFlight_ = false;
    std::string failure_;
    uint64_t ticks_ = 0, phaseTicks_ = 0, waitTicks_ = 2400, waitTargetTicks_ = 2400;
    int cycles_ = 0, totalHarvested_ = 0, dropsBefore_ = 0, lastHarvested_ = 0;
    std::vector<std::pair<std::string, int>> depositQueue_;
    std::string depositItem_;
    int depositBefore_ = 0;
};

}  // namespace baritone

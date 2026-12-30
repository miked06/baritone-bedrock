#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "baritone/api/PlayerContext.h"

namespace baritone {
class Baritone;
class BlockPos;

// Enhanced #fish session (Bot-driven, like FarmLoopProcess): runs
// FishingProcess continuously while tracking catches by inventory delta
// (fish / junk / treasure), optionally cooking raw fish at a registered
// furnace once a threshold is reached and depositing the catch (plus
// junk on request) at a registered chest when the inventory fills up.
class FishSessionProcess {
public:
    explicit FishSessionProcess(Baritone& baritone) : baritone_(baritone) {}

    // fishTarget > 0 stops the session (succeeded) once that many fish were caught.
    void start(std::string depositLocation, std::string cookLocation, int cookThreshold, bool trashJunk, int fishTarget = 0);
    void stop();
    bool active() const { return active_; }
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    // First available furnace fuel in the inventory: (item name, smelt capacity), ("", 0) if none.
    static std::pair<std::string, int> pickFuel(const PlayerContext& player);
    int fishCaught() const { return fishCaught_; }
    int junkCaught() const { return junkCaught_; }
    int treasureCaught() const { return treasureCaught_; }
    void tick();

private:
    enum class Phase { Fish, Cook, Deposit, Done };
    void fail(const std::string& reason);
    std::map<std::string, int> snapshotCounts() const;
    void updateCounters();
    int rawFishTotal() const;
    int emptySlots() const;
    void beginCook();
    void beginDeposit();
    void resumeFishing();
    void stopFishing();

    Baritone& baritone_;
    std::string depositLocation_, cookLocation_, failure_;
    int cookThreshold_ = 16;
    int fishTarget_ = 0;
    bool trashJunk_ = false, succeeded_ = false;
    Phase phase_ = Phase::Fish;
    bool active_ = false, returning_ = false;
    BlockPos fishSpot_{};
    uint64_t ticks_ = 0, phaseTicks_ = 0, depositCooldownUntil_ = 0;
    int fishCaught_ = 0, junkCaught_ = 0, treasureCaught_ = 0;
    std::map<std::string, int> lastCounts_;
    std::vector<std::pair<std::string, std::string>> cookQueue_;
    bool cookRunning_ = false;
    std::vector<std::pair<std::string, int>> depositQueue_;
    bool depositRunning_ = false;
    std::string depositItem_;
    int depositBefore_ = 0;
};

}  // namespace baritone

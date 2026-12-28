#pragma once
#include <optional>
#include <string>

#include "baritone/api/PlayerContext.h"
#include "baritone/process/Process.h"
#include <vector>

namespace baritone {

// #trade <giveSlot> <count> [maxTrades]: trade with the nearest villager.
// Moves the give item into the trade screen's input, waits for the offer
// output to appear, takes it, and repeats until the stack or the offer runs
// out. Container slots are discovered by collection name ("trade..."); on an
// unrecognized layout the process fails and lists what it found.
class TradeProcess : public Process {
public:
    using Process::Process;

    void start(int giveSlot, int giveCount, int maxTrades);
    bool isActive() override;
    bool isTemporary() const override { return true; }
    double priority() const override { return 3.9; }
    void onLostControl() override;
    std::optional<PathingCommand> onTick(bool failed, bool safe) override;
    std::string displayName() const override;
    bool succeeded() const { return succeeded_; }
    const std::string& failure() const { return failure_; }
    int trades() const { return trades_; }

private:
    enum class Phase { Interact, Select, Give, GiveReceipt, WaitOutput, Perform, PerformReceipt, Take, TakeReceipt, Restore, Close, Return };
    Phase phase_ = Phase::Interact;
    bool active_ = false, succeeded_ = false;
    std::string failure_;
    BlockPos origin_{};
    uint64_t villagerId_ = 0;
    int giveSlot_ = 0, giveCount_ = 0, maxTrades_ = 0, trades_ = 0;
    int ticks_ = 0, phaseTicks_ = 0, sentCount_ = 0, takeSlot_ = -1;
    int tier_ = -1, index_ = -1, buyCount_ = 0;
    bool createResultTried_ = false;
    int attemptStart_ = -1;
    std::vector<uint64_t> triedVillagers_;
    HotbarStack giveItem_;
    std::optional<ContainerSlot> inputSlot_, outputSlot_;

    void next(Phase phase) { phase_ = phase; phaseTicks_ = 0; }
    bool discoverSlots();
    std::optional<ContainerSlot> findTradeSlot(const ContainerSlot& wanted) const;
    std::string slotListing() const;
    bool restoreSent_ = false;
};

}  // namespace baritone

#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "baritone/production/RecipePlanner.h"

namespace baritone {

class Baritone;

// One schematic material tracked by #gather.
struct GatherMaterialInfo {
    std::string item;        // "minecraft:cobblestone"
    int needed = 0;
    int deposited = 0;       // confirmed in a deposit chest
    int carried = 0;         // currently in the player's inventory
    std::string state;       // Gathering, Crafting, Needs crafting, Can't craft, Done, ...
    bool mineable = false;
    std::string mineBlock;   // block mined for this item (first choice)
    bool excluded = false;
};

// Coordinates #mine, #storage deposits and #produce crafting to collect every
// material of a schematic. Driven by Bot::onTick, not a PathingProcess itself:
// its children are the registered Baritone processes.
class GatherProcess {
public:
    explicit GatherProcess(Baritone& baritone) : baritone_(baritone) {}

    // materials: item -> needed count. chests: registered storage location names.
    void start(std::map<std::string, int> materials, std::vector<std::string> chests, const RecipeBook& book);
    void stop();
    bool active() const { return active_; }
    bool finished() const { return finished_; }
    const std::string& failure() const { return failure_; }
    void tick();

    const std::vector<GatherMaterialInfo>& materials() const { return display_; }
    std::string statusText() const;
    // name:have/needed:STATE:excluded(0/1) joined by ';' (no spaces), for the control panel.
    std::string statusMaterials() const;

    // Classification helpers (also used to preview a list before starting).
    // Blocks to mine for an item drop, empty when not dependably mineable.
    static std::vector<std::string> mineBlocksFor(const std::string& item);
    static bool isCraftable(const std::string& item, const RecipeBook& book);

private:
    struct Entry {
        std::string item;
        int needed = 0;
        int deposited = 0;
        std::vector<std::string> mineBlocks;
        bool craftable = false;
        bool skipped = false;
        bool timedOut = false;
        bool craftFailed = false;
        bool excluded = false;
        int lastHave = -1;
        uint64_t lastProgressTick = 0;
        bool mineAttempted = false;
        uint64_t mineStartedTick = 0;
        std::string state = "Gathering";
    };
    enum class Phase { Mine, Deposit, Craft, Done };
    enum class AfterDeposit { Mine, Craft };

    int carriedOf(const std::string& item) const;
    int haveOf(const Entry& entry) const;
    int freeSlots() const;
    bool isExcluded(const std::string& item) const;
    Entry* currentMineEntry();
    Entry* currentCraftEntry();
    void beginDeposit(AfterDeposit after);
    bool buildDepositQueue();
    void fail(const std::string& reason);
    void finish();
    void refreshDisplay();

    Baritone& baritone_;
    RecipeBook book_;
    std::vector<Entry> entries_;
    std::vector<GatherMaterialInfo> display_;
    std::vector<std::string> chests_;
    std::size_t chestIndex_ = 0;
    Phase phase_ = Phase::Mine;
    AfterDeposit afterDeposit_ = AfterDeposit::Mine;
    bool active_ = false, finished_ = false;
    std::string failure_;
    uint64_t ticks_ = 0;
    // deposit state
    std::vector<std::pair<std::string, int>> depositQueue_;
    std::string depositItem_;
    int depositBefore_ = 0;
    bool depositInFlight_ = false;
    bool depositWasFullTrigger_ = false;
    // craft state
    std::string produceItem_;
    int produceAdditional_ = 0;
    bool produceRunning_ = false;
    bool announcedFull_ = false;
};

}  // namespace baritone

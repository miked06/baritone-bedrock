#include "baritone/process/GatherProcess.h"

#include <algorithm>
#include <format>
#include <unordered_set>

#include "baritone/Baritone.h"
#include "baritone/Settings.h"

namespace baritone {
namespace {

const std::map<std::string, std::vector<std::string>>& dropTable() {
    static const std::map<std::string, std::vector<std::string>> table = {
        {"minecraft:cobblestone", {"minecraft:stone", "minecraft:cobblestone"}},
        {"minecraft:cobbled_deepslate", {"minecraft:deepslate", "minecraft:cobbled_deepslate"}},
        {"minecraft:blackstone", {"minecraft:blackstone"}},
        {"minecraft:dirt", {"minecraft:dirt", "minecraft:grass_block"}},
        {"minecraft:coarse_dirt", {"minecraft:coarse_dirt"}},
        {"minecraft:rooted_dirt", {"minecraft:rooted_dirt"}},
        {"minecraft:sand", {"minecraft:sand"}},
        {"minecraft:red_sand", {"minecraft:red_sand"}},
        {"minecraft:gravel", {"minecraft:gravel"}},
        {"minecraft:clay", {"minecraft:clay"}},
        {"minecraft:terracotta", {"minecraft:terracotta"}},
        {"minecraft:diamond", {"minecraft:diamond_ore", "minecraft:deepslate_diamond_ore"}},
        {"minecraft:raw_iron", {"minecraft:iron_ore", "minecraft:deepslate_iron_ore"}},
        {"minecraft:raw_gold", {"minecraft:raw_gold_block", "minecraft:gold_ore", "minecraft:deepslate_gold_ore"}},
        {"minecraft:raw_copper", {"minecraft:copper_ore", "minecraft:deepslate_copper_ore"}},
        {"minecraft:coal", {"minecraft:coal_ore", "minecraft:deepslate_coal_ore"}},
        {"minecraft:lapis_lazuli", {"minecraft:lapis_ore", "minecraft:deepslate_lapis_ore"}},
        {"minecraft:redstone", {"minecraft:redstone_ore", "minecraft:deepslate_redstone_ore"}},
        {"minecraft:emerald", {"minecraft:emerald_ore", "minecraft:deepslate_emerald_ore"}},
        {"minecraft:quartz", {"minecraft:nether_quartz_ore"}},
        {"minecraft:ancient_debris", {"minecraft:ancient_debris"}},
        {"minecraft:netherrack", {"minecraft:netherrack"}},
        {"minecraft:soul_sand", {"minecraft:soul_sand"}},
        {"minecraft:soul_soil", {"minecraft:soul_soil"}},
        {"minecraft:basalt", {"minecraft:basalt", "minecraft:smooth_basalt"}},
        {"minecraft:smooth_basalt", {"minecraft:smooth_basalt"}},
        {"minecraft:end_stone", {"minecraft:end_stone"}},
        {"minecraft:obsidian", {"minecraft:obsidian"}},
        {"minecraft:magma_block", {"minecraft:magma_block"}},
        {"minecraft:sponge", {"minecraft:sponge"}},
        {"minecraft:pumpkin", {"minecraft:pumpkin"}},
        {"minecraft:melon_slice", {"minecraft:melon_block"}},
        {"minecraft:cactus", {"minecraft:cactus"}},
        {"minecraft:sugar_cane", {"minecraft:sugar_cane"}},
        {"minecraft:bamboo", {"minecraft:bamboo"}},
        {"minecraft:bone_meal", {"minecraft:bone_block"}},
        {"minecraft:prismarine_shard", {"minecraft:prismarine"}},
    };
    return table;
}

bool isFoodName(const std::string& name) {
    static const std::unordered_set<std::string> foods = {
        "minecraft:cooked_beef", "minecraft:cooked_porkchop", "minecraft:cooked_mutton", "minecraft:cooked_rabbit",
        "minecraft:cooked_chicken", "minecraft:cooked_cod", "minecraft:cooked_salmon", "minecraft:beef",
        "minecraft:porkchop", "minecraft:mutton", "minecraft:rabbit", "minecraft:cod", "minecraft:salmon",
        "minecraft:bread", "minecraft:pumpkin_pie", "minecraft:cookie", "minecraft:melon_slice",
        "minecraft:sweet_berries", "minecraft:glow_berries", "minecraft:carrot", "minecraft:golden_carrot",
        "minecraft:potato", "minecraft:baked_potato", "minecraft:beetroot", "minecraft:dried_kelp",
        "minecraft:mushroom_stew", "minecraft:rabbit_stew", "minecraft:beetroot_soup", "minecraft:suspicious_stew",
        "minecraft:golden_apple", "minecraft:enchanted_golden_apple", "minecraft:chorus_fruit", "minecraft:apple",
        "minecraft:rotten_flesh", "minecraft:tropical_fish",
    };
    return foods.contains(name);
}

bool isArmorName(const std::string& name) {
    return name.ends_with("_helmet") || name.ends_with("_chestplate") || name.ends_with("_leggings") ||
           name.ends_with("_boots") || name == "minecraft:elytra" || name == "minecraft:turtle_helmet";
}

std::string shortStateCode(const std::string& state) {
    if (state == "Needs crafting") return "NEEDSCRAFT";
    if (state == "Can't craft") return "CANTCRAFT";
    if (state == "Done") return "DONE";
    if (state == "Crafting") return "CRAFTING";
    if (state == "Timed out") return "TIMEOUT";
    if (state == "Skipped") return "SKIPPED";
    if (state == "Excluded") return "EXCLUDED";
    return "GATHERING";
}

}  // namespace

std::vector<std::string> GatherProcess::mineBlocksFor(const std::string& item) {
    const auto found = dropTable().find(item);
    if (found != dropTable().end()) return found->second;
    // Logs, stems and hyphae drop themselves.
    for (const char* suffix : {"_log", "_wood", "_stem", "_hyphae"}) {
        if (item.ends_with(suffix)) return {item};
    }
    return {};
}

bool GatherProcess::isCraftable(const std::string& item, const RecipeBook& book) {
    return book.recipes().contains(item);
}

int GatherProcess::carriedOf(const std::string& item) const {
    return baritone_.player().countItem(item);
}

int GatherProcess::haveOf(const Entry& entry) const {
    return std::min(entry.needed, entry.deposited + carriedOf(entry.item));
}

int GatherProcess::freeSlots() const {
    int free = 0;
    for (int slot = 0; slot < 36; ++slot)
        if (baritone_.player().hotbar(slot).empty()) ++free;
    return free;
}

bool GatherProcess::isExcluded(const std::string& item) const {
    const auto& excluded = Settings::get().gatherExclude;
    return std::ranges::find(excluded, BlockFilter::normalize(item)) != excluded.end();
}

void GatherProcess::start(std::map<std::string, int> materials, std::vector<std::string> chests, const RecipeBook& book) {
    stop();
    book_ = book;
    chests_ = std::move(chests);
    chestIndex_ = 0;
    entries_.clear();
    for (auto& [item, needed] : materials) {
        if (needed <= 0) continue;
        Entry entry;
        entry.item = item;
        entry.needed = needed;
        entry.mineBlocks = mineBlocksFor(item);
        entry.craftable = isCraftable(item, book_);
        entry.excluded = isExcluded(item);
        entry.state = entry.excluded ? "Excluded" : !entry.mineBlocks.empty() ? "Gathering" : entry.craftable ? "Needs crafting" : "Can't craft";
        entries_.push_back(std::move(entry));
    }
    failure_.clear();
    finished_ = false;
    active_ = true;
    phase_ = Phase::Mine;
    ticks_ = 0;
    depositQueue_.clear();
    depositInFlight_ = false;
    produceRunning_ = false;
    announcedFull_ = false;
    baritone_.logDirect(std::format("Gather started: {} materials, {} deposit chest(s)", entries_.size(), chests_.size()));
    refreshDisplay();
}

void GatherProcess::stop() {
    if (produceRunning_) baritone_.produce().onLostControl();
    baritone_.mine().onLostControl();
    baritone_.storage().onLostControl();
    active_ = false;
    produceRunning_ = false;
    depositInFlight_ = false;
    phase_ = Phase::Done;
}

void GatherProcess::fail(const std::string& reason) {
    failure_ = reason;
    baritone_.logDirect("Gather stopped: " + reason, true);
    stop();
    finished_ = true;
    refreshDisplay();
}

void GatherProcess::finish() {
    active_ = false;
    finished_ = true;
    phase_ = Phase::Done;
    refreshDisplay();
    int done = 0;
    for (const auto& entry : entries_)
        if (entry.deposited + carriedOf(entry.item) >= entry.needed) ++done;
    baritone_.logDirect(std::format("Gather complete: {}/{} materials collected", done, entries_.size()));
}

GatherProcess::Entry* GatherProcess::currentMineEntry() {
    for (auto& entry : entries_) {
        if (entry.skipped || entry.excluded || entry.mineBlocks.empty()) continue;
        if (haveOf(entry) >= entry.needed) continue;
        return &entry;
    }
    return nullptr;
}

GatherProcess::Entry* GatherProcess::currentCraftEntry() {
    for (auto& entry : entries_) {
        if (entry.skipped || entry.excluded || !entry.craftable || entry.craftFailed) continue;
        if (haveOf(entry) >= entry.needed) continue;
        return &entry;
    }
    return nullptr;
}

bool GatherProcess::buildDepositQueue() {
    depositQueue_.clear();
    for (auto& entry : entries_) {
        if (entry.excluded) continue;
        const int room = entry.needed - entry.deposited;
        const int count = std::min(carriedOf(entry.item), room);
        if (count > 0) depositQueue_.push_back({entry.item, count});
    }
    if (depositQueue_.empty() && Settings::get().gatherDepositOther) {
        std::map<std::string, int> carriedBlocks;
        for (int slot = 0; slot < 36; ++slot) {
            const auto stack = baritone_.player().hotbar(slot);
            if (stack.empty() || !stack.isBlock || stack.tool != Tool::None) continue;
            if (isArmorName(stack.name) || isFoodName(stack.name)) continue;
            if (std::ranges::any_of(entries_, [&](const Entry& e) { return e.item == stack.name; })) continue;
            carriedBlocks[stack.name] += stack.count;
        }
        int keepLeft = std::max(0, Settings::get().gatherKeepThrowaway);
        const auto& throwaway = Settings::get().acceptableThrowawayItems;
        for (auto& [item, count] : carriedBlocks) {
            int amount = count;
            if (std::ranges::find(throwaway, item) != throwaway.end()) {
                const int keep = std::min(count, keepLeft);
                keepLeft -= keep;
                amount -= keep;
            }
            if (amount > 0) depositQueue_.push_back({item, amount});
        }
    }
    return !depositQueue_.empty();
}

void GatherProcess::beginDeposit(AfterDeposit after) {
    afterDeposit_ = after;
    depositWasFullTrigger_ = (after == AfterDeposit::Mine);
    phase_ = Phase::Deposit;
    depositInFlight_ = false;
    if (!buildDepositQueue()) {
        // Nothing depositable: if the inventory is full of everything else,
        // skip the current mine target instead of looping forever.
        phase_ = after == AfterDeposit::Mine ? Phase::Mine : Phase::Craft;
        if (after == AfterDeposit::Mine) {
            if (auto* entry = currentMineEntry()) {
                entry->skipped = true;
                entry->state = "Skipped";
                baritone_.mine().onLostControl();
                baritone_.logDirect(std::format("Gather: inventory full with nothing to deposit; skipping {}", entry->item), true);
            }
        }
        return;
    }
    baritone_.logDirect(std::format("Gather: depositing at {}", chests_.empty() ? std::string("?") : chests_[chestIndex_]));
}

void GatherProcess::tick() {
    if (!active_) return;
    ++ticks_;
    const Settings& settings = Settings::get();

    if (phase_ == Phase::Mine) {
        Entry* entry = currentMineEntry();
        if (!entry) {
            // All mineable materials done or skipped: store what is carried,
            // then craft whatever cannot be mined.
            if (!chests_.empty() && buildDepositQueue()) {
                phase_ = Phase::Deposit;
                afterDeposit_ = AfterDeposit::Craft;
                depositWasFullTrigger_ = false;
                depositInFlight_ = false;
                baritone_.logDirect("Gather: mined materials collected; depositing before crafting");
            } else {
                phase_ = Phase::Craft;
            }
            refreshDisplay();
            return;
        }
        entry->state = "Gathering";
        const int have = haveOf(*entry);
        if (have > entry->lastHave) {
            entry->lastHave = have;
            entry->lastProgressTick = ticks_;
        }
        const uint64_t timeoutTicks = static_cast<uint64_t>(std::max(0, settings.gatherMaterialTimeoutMinutes)) * 1200;
        if (entry->mineAttempted && timeoutTicks > 0 && ticks_ - entry->lastProgressTick > timeoutTicks) {
            entry->skipped = true;
            entry->timedOut = true;
            entry->state = "Timed out";
            baritone_.mine().onLostControl();
            baritone_.logDirect(std::format("Gather: {} timed out with nothing collected; skipping", entry->item), true);
            refreshDisplay();
            return;
        }
        if (freeSlots() <= settings.gatherDepositAtFreeSlots) {
            if (chests_.empty()) {
                if (!announcedFull_) {
                    announcedFull_ = true;
                    baritone_.logDirect("Gather: inventory is full and no deposit chest was given (#gather ... <chest>)", true);
                }
            } else {
                baritone_.mine().onLostControl();
                beginDeposit(AfterDeposit::Mine);
                refreshDisplay();
                return;
            }
        }
        if (!baritone_.mine().isActive()) {
            if (entry->mineAttempted && ticks_ > entry->mineStartedTick + 2) {
                // #mine ended on its own (nothing found / no path): move on.
                entry->skipped = true;
                entry->state = "Skipped";
                baritone_.logDirect(std::format("Gather: no more {} reachable; skipping", entry->item), true);
                refreshDisplay();
                return;
            }
            const int desired = entry->needed - entry->deposited;
            if (desired <= 0) {
                entry->state = "Done";
                refreshDisplay();
                return;
            }
            try {
                baritone_.mine().mine(desired, BlockFilter(entry->mineBlocks));
            } catch (const std::exception& error) {
                entry->skipped = true;
                entry->state = "Skipped";
                baritone_.logDirect(std::format("Gather: cannot mine {}: {}", entry->item, error.what()), true);
                refreshDisplay();
                return;
            }
            entry->mineAttempted = true;
            entry->mineStartedTick = ticks_;
            entry->lastProgressTick = ticks_;
            entry->lastHave = have;
            baritone_.logDirect(std::format("Gathering {}: {}/{} (mining {})", entry->item, have, entry->needed,
                                             entry->mineBlocks.front()));
        }
    } else if (phase_ == Phase::Deposit) {
        auto& storage = baritone_.storage();
        if (chests_.empty()) {
            fail("Deposit needed but no chest was given");
            return;
        }
        if (depositInFlight_) {
            if (storage.isActive()) {
                refreshDisplay();
                return;
            }
            depositInFlight_ = false;
            if (storage.succeeded()) {
                const int removed = std::max(0, depositBefore_ - carriedOf(depositItem_));
                for (auto& entry : entries_)
                    if (entry.item == depositItem_) entry.deposited = std::min(entry.needed, entry.deposited + removed);
                depositQueue_.erase(depositQueue_.begin());
            } else {
                baritone_.logDirect(std::format("Gather: deposit of {} at {} failed: {}", depositItem_,
                                                 chests_[chestIndex_], storage.failure()), true);
                if (chestIndex_ + 1 < chests_.size()) {
                    ++chestIndex_;
                    baritone_.logDirect(std::format("Gather: trying next chest {}", chests_[chestIndex_]));
                    buildDepositQueue();
                } else {
                    fail(std::format("All deposit chests failed or are full ({}: {})", depositItem_, storage.failure()));
                    return;
                }
            }
        }
        if (depositQueue_.empty()) {
            phase_ = afterDeposit_ == AfterDeposit::Mine ? Phase::Mine : Phase::Craft;
            refreshDisplay();
            return;
        }
        depositItem_ = depositQueue_.front().first;
        const int count = depositQueue_.front().second;
        depositBefore_ = carriedOf(depositItem_);
        try {
            storage.start(chests_[chestIndex_], depositItem_, count, false, false);
            depositInFlight_ = true;
        } catch (const std::exception& error) {
            baritone_.logDirect(std::format("Gather: cannot deposit {} at {}: {}", depositItem_, chests_[chestIndex_],
                                             error.what()), true);
            depositQueue_.erase(depositQueue_.begin());
        }
    } else if (phase_ == Phase::Craft) {
        const std::string& tableName = settings.gatherCraftTable;
        const auto& locations = baritone_.storage().locations();
        const bool haveTable = !tableName.empty() && locations.contains(tableName);
        Entry* entry = currentCraftEntry();
        if (!entry) {
            if (!chests_.empty() && buildDepositQueue()) {
                phase_ = Phase::Deposit;
                afterDeposit_ = AfterDeposit::Craft;
                depositWasFullTrigger_ = false;
                depositInFlight_ = false;
            } else {
                finish();
            }
            refreshDisplay();
            return;
        }
        if (!haveTable) {
            entry->state = "Needs crafting";
            // Nothing can be crafted this run; mark the rest and finish.
            for (auto& other : entries_)
                if (other.craftable && !other.excluded && haveOf(other) < other.needed) other.state = "Needs crafting";
            finish();
            return;
        }
        entry->state = "Crafting";
        auto& produce = baritone_.produce();
        if (produceRunning_) {
            if (produce.isActive()) {
                refreshDisplay();
                return;
            }
            produceRunning_ = false;
            if (produce.succeeded()) {
                // #produce delivered `additional` items to the delivery chest (when
                // there is one); without a chest they stay carried in the inventory
                // and count from there, so they must not be credited as deposited too.
                if (!chests_.empty())
                    for (auto& done : entries_)
                        if (done.item == produceItem_)
                            done.deposited = std::min(done.needed, done.deposited + produceAdditional_);
                baritone_.logDirect(std::format("Gather: crafted {} x{} and stored it", produceItem_, produceAdditional_));
            } else {
                entry->craftFailed = true;
                entry->state = "Can't craft";
                baritone_.logDirect(std::format("Gather: crafting {} failed: {}", produceItem_, produce.failure()), true);
            }
            produceItem_.clear();
            refreshDisplay();
            return;
        }
        int outPerBatch = 1;
        if (const auto found = book_.recipes().find(entry->item); found != book_.recipes().end())
            outPerBatch = std::max(1, found->second.count);
        const int remaining = entry->needed - haveOf(*entry);
        const int additional = std::min(remaining, std::max(1, settings.gatherCraftBatch * outPerBatch));
        if (additional <= 0) {
            entry->state = "Done";
            refreshDisplay();
            return;
        }
        std::optional<BlockPos> furnace;
        if (!settings.gatherCraftFurnace.empty()) {
            if (const auto found = locations.find(settings.gatherCraftFurnace); found != locations.end())
                furnace = found->second;
        }
        const std::string& chest = chests_.empty() ? std::string{} : chests_[chestIndex_];
        try {
            produce.start(book_, locations.at(tableName), entry->item, additional, chest, chest, furnace, 0);
            produceItem_ = entry->item;
            produceAdditional_ = additional;
            produceRunning_ = true;
            baritone_.logDirect(std::format("Gather: crafting {} (+{} of {}) at {}", entry->item, additional,
                                             entry->needed, tableName));
        } catch (const std::exception& error) {
            entry->craftFailed = true;
            entry->state = "Can't craft";
            baritone_.logDirect(std::format("Gather: cannot craft {}: {}", entry->item, error.what()), true);
        }
    }
    refreshDisplay();
}

void GatherProcess::refreshDisplay() {
    display_.clear();
    display_.reserve(entries_.size());
    for (auto& entry : entries_) {
        entry.excluded = isExcluded(entry.item);
        GatherMaterialInfo info;
        info.item = entry.item;
        info.needed = entry.needed;
        info.deposited = entry.deposited;
        info.carried = carriedOf(entry.item);
        info.mineable = !entry.mineBlocks.empty();
        info.mineBlock = entry.mineBlocks.empty() ? std::string{} : entry.mineBlocks.front();
        info.excluded = entry.excluded;
        info.state = entry.excluded ? "Excluded"
                     : entry.timedOut ? "Timed out"
                     : entry.craftFailed ? "Can't craft"
                     : entry.skipped ? "Skipped"
                     : haveOf(entry) >= entry.needed ? "Done"
                     : entry.state;
        display_.push_back(std::move(info));
    }
}

std::string GatherProcess::statusText() const {
    if (!active_) return finished_ ? "Done" : "Idle";
    for (const auto& entry : display_)
        if (entry.state == "Crafting")
            return std::format("Crafting {} {}/{}", entry.item, std::min(entry.needed, entry.deposited + entry.carried),
                               entry.needed);
    if (phase_ == Phase::Deposit) return "Depositing";
    if (phase_ == Phase::Craft) return "Crafting";
    if (phase_ == Phase::Mine) {
        for (const auto& entry : display_)
            if (entry.state == "Gathering")
                return std::format("Gathering {} {}/{}", entry.item,
                                   std::min(entry.needed, entry.deposited + entry.carried), entry.needed);
    }
    return "Gathering";
}

std::string GatherProcess::statusMaterials() const {
    std::string out;
    for (const auto& info : display_) {
        if (!out.empty()) out += ';';
        const int have = std::min(info.needed, info.deposited + info.carried);
        out += std::format("{}:{}/{}:{}:{}", info.item, have, info.needed, shortStateCode(info.state),
                           info.excluded ? 1 : 0);
    }
    return out;
}

}  // namespace baritone

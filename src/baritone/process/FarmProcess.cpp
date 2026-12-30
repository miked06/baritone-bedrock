#include "baritone/process/FarmProcess.h"

#include <cmath>
#include <unordered_set>

#include "baritone/Baritone.h"
#include "baritone/Settings.h"

namespace baritone {

namespace {

// Java FarmProcess scan: the Harvest blocks, plus farmland and jungle logs with
// replantCrops, plus soul sand with replantNetherWart. Support blocks for
// berry/mushroom/chorus/kelp replanting are only scanned while the matching
// planting item is carried (the scan list drives the whole search radius).
std::vector<std::string> scannedBlocks(const PlayerContext& player) {
    std::vector<std::string> blocks{
        "wheat", "carrots", "potatoes", "beetroot", "pumpkin", "melon_block", "nether_wart", "cocoa", "reeds", "bamboo", "cactus",
        "sweet_berry_bush", "bee_nest", "beehive", "kelp", "red_mushroom", "brown_mushroom", "chorus",
    };
    const Settings& s = Settings::get();
    if (s.replantCrops) {
        blocks.push_back("farmland");
        blocks.push_back("jungle_log");
        if (s.replantNetherWart) blocks.push_back("soul_sand");
    }
    const auto addSupports = [&](std::initializer_list<const char*> supports) {
        for (const char* support : supports)
            if (std::ranges::find(blocks, support) == blocks.end()) blocks.emplace_back(support);
    };
    if (s.allowPlace && s.replantCrops) {
        if (player.countItem("minecraft:sweet_berries") > 0) addSupports({"grass_block", "dirt"});
        if (player.countItem("minecraft:red_mushroom") > 0 || player.countItem("minecraft:brown_mushroom") > 0)
            addSupports({"dirt", "grass_block", "podzol", "mycelium", "coarse_dirt", "stone", "sand", "red_sand"});
        if (player.countItem("minecraft:chorus_fruit") > 0) addSupports({"end_stone"});
        if (player.countItem("minecraft:kelp") > 0)
            addSupports({"dirt", "grass_block", "sand", "gravel", "clay", "podzol", "mycelium", "soul_sand"});
    }
    return blocks;
}

bool isCropDrop(const std::string& item) {
    static const std::unordered_set<std::string> drops{
        "minecraft:wheat", "minecraft:wheat_seeds", "minecraft:carrot", "minecraft:potato", "minecraft:poisonous_potato",
        "minecraft:beetroot", "minecraft:beetroot_seeds", "minecraft:melon_slice", "minecraft:pumpkin",
        "minecraft:sugar_cane", "minecraft:cactus", "minecraft:nether_wart", "minecraft:cocoa_beans", "minecraft:bamboo",
        "minecraft:sweet_berries", "minecraft:honeycomb", "minecraft:kelp", "minecraft:red_mushroom", "minecraft:brown_mushroom",
        "minecraft:chorus_fruit",
    };
    return drops.contains(item);
}

// crops that bone meal grows (Baritone: IGrowable blocks that accept it)
bool isBonemealable(const BlockProps& p) {
    if (p.matureGrowth == 0 || p.growth >= p.matureGrowth) return false;
    return p.name != "minecraft:nether_wart" && p.name != "minecraft:sweet_berry_bush" &&
           p.name != "minecraft:bee_nest" && p.name != "minecraft:beehive";
}
bool isSweetBerries(const HotbarStack& s) { return s.name == "minecraft:sweet_berries"; }
bool isMushroomItem(const HotbarStack& s) { return s.name == "minecraft:red_mushroom" || s.name == "minecraft:brown_mushroom"; }
bool isChorusFruit(const HotbarStack& s) { return s.name == "minecraft:chorus_fruit"; }
bool isKelpItem(const HotbarStack& s) { return s.name == "minecraft:kelp"; }
bool isShears(const HotbarStack& s) { return s.name == "minecraft:shears"; }
bool isGlassBottle(const HotbarStack& s) { return s.name == "minecraft:glass_bottle"; }

bool isBoneMeal(const HotbarStack& s) { return s.name == "minecraft:bone_meal"; }
bool isCocoa(const HotbarStack& s) { return s.name == "minecraft:cocoa_beans"; }

}  // namespace

bool FarmProcess::isPlantable(const std::string& item) {
    static const std::unordered_set<std::string> seeds{
        "minecraft:wheat_seeds", "minecraft:beetroot_seeds", "minecraft:carrot", "minecraft:potato",
        "minecraft:melon_seeds", "minecraft:pumpkin_seeds", "minecraft:torchflower_seeds", "minecraft:pitcher_pod",
    };
    return seeds.contains(item);
}

void FarmProcess::farm(int range, BlockPos center) {
    onLostControl();
    active_ = true;
    range_ = range;
    center_ = center;
    tickCount_ = 0;
    locations_.reset();
    honeySkipLogged_ = false;
    honeyLastAttempt_.clear();
    harvestBlock_.clear();harvestDrop_.clear();harvestTarget_=0;succeeded_=false;failure_.clear();
}
std::string FarmProcess::cropDrop(const std::string& crop) {
    const auto name=BlockFilter::normalize(crop);
    if(name=="minecraft:sugar_cane" || name=="minecraft:bamboo" || name=="minecraft:cactus" || name=="minecraft:pumpkin")return name;
    if(name=="minecraft:melon" || name=="minecraft:melon_slice")return "minecraft:melon_slice";
    throw std::invalid_argument("Specialized harvest supports sugar_cane, bamboo, cactus, pumpkin or melon");
}
void FarmProcess::harvest(std::string crop,int additional,int range,BlockPos center) {
    const auto item=cropDrop(crop);
    if(additional<1 || additional>2304 || range<1 || range>64 || baritone_.player().countItem(item)>2304-additional)throw std::invalid_argument("Harvest: additional quantity 1..2304, radius 1..64 and output within inventory capacity");
    farm(range,center);harvestDrop_=item;harvestTarget_=baritone_.player().countItem(item)+additional;
    harvestBlock_=item=="minecraft:sugar_cane"?"minecraft:reeds":item=="minecraft:melon_slice"?"minecraft:melon_block":item;
}

bool FarmProcess::readyForHarvest(CalculationContext& ctx, const BlockPos& pos, const BlockProps& p) {
    const std::string& n = p.name;
    // Column plants: chorus breaks at the bottom segment so the whole
    // column drops. Kelp is the opposite: the top segment is the one
    // reachable from the surface (the column itself blocks the ray to
    // lower segments), and it regrows upward after the break.
    if (n == "minecraft:chorus")
        return ctx.props(pos.x, pos.y + 1, pos.z).name == n && ctx.props(pos.x, pos.y - 1, pos.z).name != n;
    if (n == "minecraft:kelp") return ctx.props(pos.x, pos.y + 1, pos.z).name != n;
    if (n == "minecraft:red_mushroom" || n == "minecraft:brown_mushroom") return true;
    if (p.matureGrowth > 0) return p.growth >= p.matureGrowth;
    if (n == "minecraft:pumpkin" || n == "minecraft:melon_block") return true;
    if (n == "minecraft:reeds" || n == "minecraft:cactus" || n == "minecraft:bamboo") {
        // replantCrops: keep the bottom block so it regrows, else take it all
        if (!harvestBlock_.empty() || Settings::get().replantCrops) return ctx.props(pos.x, pos.y - 1, pos.z).name == n;
        return true;
    }
    return false;
}

std::optional<PathingCommand> FarmProcess::onTick(bool calcFailed, bool isSafeToCancel) {
    if (!active_ || !baritone_.liveContext()) return std::nullopt;
    if(!harvestBlock_.empty()) {
        if(baritone_.player().countItem(harvestDrop_)>=harvestTarget_) {
            succeeded_=true;onLostControl();baritone_.logDirect("Harvest output quantity confirmed; base stems preserved");return PathingCommand{nullptr,PathingCommandType::CancelAndSetGoal};
        }
        if(tickCount_>=20*60*60) {
            failure_="Harvest deadline reached before the output quantity was observed";baritone_.logDirect(failure_,true);onLostControl();return PathingCommand{nullptr,PathingCommandType::CancelAndSetGoal};
        }
    }
    CalculationContext& ctx = *baritone_.liveContext();
    const Settings& st = Settings::get();
    const bool initialScan = !locations_ && !scan_.running();
    const int interval = st.mineGoalUpdateInterval;
    if (initialScan || (interval > 0 && tickCount_ % interval == 0)) {
        // Java scanChunkRadius(ctx, scan, farmMaxScanSize, 10, 10)
        scan_.start(baritone_.world(), BlockFilter(harvestBlock_.empty()?scannedBlocks(baritone_.player()):std::vector<std::string>{harvestBlock_}), baritone_.playerFeet(), st.farmMaxScanSize, 10);
    }
    ++tickCount_;
    if (auto result = scan_.poll()) locations_ = std::move(*result);
    if (!locations_) return PathingCommand{nullptr, PathingCommandType::RequestPause};
    const Selection* selection = (!harvestBlock_.empty() || st.farmUsingSelection) && !baritone_.selections().all().empty()
        ? &baritone_.selections().all().back() : nullptr;

    std::vector<BlockPos> toBreak, openFarmland, bonemealable, openSoulSand, openLog, openBerry, toHoney, openMushroom, openChorus, openKelp;
    for (const BlockPos& pos : *locations_) {
        if (!ctx.permitsModify(pos) || !ctx.permitsModify(pos.above())) continue;
        if (selection && !selection->contains(pos)) continue;
        if (range_ != 0 && pos.distSq(center_) > static_cast<int64_t>(range_) * range_) continue;
        const BlockProps& p = ctx.props(pos.x, pos.y, pos.z);
        if(!harvestBlock_.empty() && p.name!=harvestBlock_)continue;
        bool airAbove = ctx.props(pos.x, pos.y + 1, pos.z).type == BlockType::Air;
        if (p.name == "minecraft:farmland") {
            if (airAbove && st.replantCrops && st.allowPlace) openFarmland.push_back(pos);
            continue;
        }
        if (p.name == "minecraft:soul_sand") {
            if (airAbove && st.replantCrops && st.replantNetherWart && st.allowPlace) openSoulSand.push_back(pos);
            continue;
        }
        if (p.name == "minecraft:jungle_log") {
            if (!st.replantCrops || !st.allowPlace) continue;
            for (Direction d : kHorizontals)
                if (ctx.props(pos.offset(d).x, pos.y, pos.offset(d).z).type == BlockType::Air) {
                    openLog.push_back(pos);
                    break;
                }
            continue;
        }
        if ((p.name == "minecraft:bee_nest" || p.name == "minecraft:beehive") && p.growth >= p.matureGrowth && p.matureGrowth > 0) {
            toHoney.push_back(pos);
            continue;
        }
        if ((p.name == "minecraft:grass_block" || p.name == "minecraft:dirt") && airAbove && st.allowPlace && harvestBlock_.empty())
            openBerry.push_back(pos);
        if (st.allowPlace && harvestBlock_.empty()) {
            if (airAbove && (p.name == "minecraft:podzol" || p.name == "minecraft:mycelium" || p.name == "minecraft:coarse_dirt" ||
                             p.name == "minecraft:stone" || p.name == "minecraft:sand" || p.name == "minecraft:red_sand" ||
                             p.name == "minecraft:grass_block" || p.name == "minecraft:dirt"))
                openMushroom.push_back(pos);
            if (airAbove && p.name == "minecraft:end_stone") openChorus.push_back(pos);
            const BlockProps& aboveProps = ctx.props(pos.x, pos.y + 1, pos.z);
            if (aboveProps.fluid == Fluid::Water &&
                (p.name == "minecraft:dirt" || p.name == "minecraft:grass_block" || p.name == "minecraft:sand" ||
                 p.name == "minecraft:gravel" || p.name == "minecraft:clay" || p.name == "minecraft:podzol" ||
                 p.name == "minecraft:mycelium" || p.name == "minecraft:soul_sand"))
                openKelp.push_back(pos);
        }
        if (readyForHarvest(ctx, pos, p)) {
            if (ctx.allowBreak || ctx.allowBreakAnyway.contains(p.name)) toBreak.push_back(pos);
            continue;
        }
        if (harvestBlock_.empty() && st.allowPlace && isBonemealable(p)) bonemealable.push_back(pos);
    }

    // toHoney deliberately excluded: a full hive whose harvest keeps
    // missing must not keep the farm alive forever (attempts refresh below).
    if (!toBreak.empty() || !openFarmland.empty() || !openSoulSand.empty() || !openLog.empty() || !openBerry.empty() ||
        !openMushroom.empty() || !openChorus.empty() || !openKelp.empty() || !bonemealable.empty())
        lastActionTick_ = tickCount_;

    ExecContext ec{baritone_.player(), ctx, baritone_.inventory(), baritone_.playerFeet()};
    BlockPos feet = baritone_.playerFeet();
    double reach = baritone_.player().blockReachDistance();
    MovementState& controls = baritone_.controls();
    auto inReach = [&](const BlockPos& pos) { return static_cast<double>(feet.distSq(pos)) <= reach * reach; };

    // harvest what's in reach
    for (const BlockPos& pos : toBreak) {
        if (!inReach(pos)) continue;
        auto rot = movement_helper::reachable(ec, pos);
        if (rot && isSafeToCancel) {
            controls.setTarget({*rot, true});
            movement_helper::switchToBestToolFor(ec, ctx.props(pos.x, pos.y, pos.z));
            if (ec.isLookingAt(pos)) controls.setInput(Input::ClickLeft, true);
            return PathingCommand{nullptr, PathingCommandType::RequestPause};
        }
    }
    // replant: seeds on farmland, nether wart on soul sand (aimed at the top face)
    std::function<bool(const HotbarStack&)> plantable = [](const HotbarStack& s) { return isPlantable(s.name); };
    std::function<bool(const HotbarStack&)> wart = [](const HotbarStack& s) { return s.name == "minecraft:nether_wart"; };
    std::vector<std::pair<BlockPos, bool>> both;
    for (const BlockPos& p : openFarmland) both.emplace_back(p, false);
    for (const BlockPos& p : openSoulSand) both.emplace_back(p, true);
    for (const auto& [pos, soulSand] : both) {
        if (!inReach(pos)) continue;
        Vec3d top{pos.x + 0.5, pos.y + 1.0, pos.z + 0.5};
        Rotation rot = rotation_utils::calcRotationFromVec3d(ec.playerHead(), top, ec.playerRotations());
        auto hit = rayTrace(ctx.bsi, ec.playerHead(), rot, reach);
        if (!hit || hit->pos != pos) continue;
        if (!isSafeToCancel || !baritone_.inventory().selectItem(soulSand ? wart : plantable, true)) continue;
        if (hit->face != Direction::Up) continue;
        controls.setTarget({rot, true});
        if (ec.isLookingAt(pos)) controls.setInput(Input::ClickRight, true);
        return PathingCommand{nullptr, PathingCommandType::RequestPause};
    }
    // Replant on open supports (aimed at the top face): sweet berries on
    // grass/dirt, mushrooms on earthy supports, chorus fruit on end stone,
    // kelp on underwater floors.
    {
        struct SpotPlant {
            const std::vector<BlockPos>* spots;
            bool (*isItem)(const HotbarStack&);
        };
        const SpotPlant plants[] = {{&openBerry, &isSweetBerries}, {&openMushroom, &isMushroomItem}, {&openChorus, &isChorusFruit}, {&openKelp, &isKelpItem}};
        for (const auto& plant : plants) {
            for (const BlockPos& pos : *plant.spots) {
                if (!inReach(pos)) continue;
                Vec3d top{pos.x + 0.5, pos.y + 1.0, pos.z + 0.5};
                Rotation rot = rotation_utils::calcRotationFromVec3d(ec.playerHead(), top, ec.playerRotations());
                auto hit = rayTrace(ctx.bsi, ec.playerHead(), rot, reach);
                if (!hit || hit->pos != pos || hit->face != Direction::Up) continue;
                if (!isSafeToCancel || !baritone_.inventory().selectItem(plant.isItem, true)) continue;
                controls.setTarget({rot, true});
                if (ec.isLookingAt(pos)) controls.setInput(Input::ClickRight, true);
                return PathingCommand{nullptr, PathingCommandType::RequestPause};
            }
        }
    }
    // cocoa beans on the free sides of jungle logs
    std::function<bool(const HotbarStack&)> cocoa = isCocoa;
    for (const BlockPos& pos : openLog) {
        if (!inReach(pos)) continue;
        for (Direction dir : kHorizontals) {
            BlockPos side = pos.offset(dir);
            if (ctx.props(side.x, side.y, side.z).type != BlockType::Air) continue;
            DirOffset o = offsetOf(dir);
            Vec3d faceCenter{pos.x + 0.5 + o.x * 0.5, pos.y + 0.5, pos.z + 0.5 + o.z * 0.5};
            Rotation rot = rotation_utils::calcRotationFromVec3d(ec.playerHead(), faceCenter, ec.playerRotations());
            auto hit = rayTrace(ctx.bsi, ec.playerHead(), rot, reach);
            if (!hit || hit->pos != pos || hit->face != dir) continue;
            if (!isSafeToCancel || !baritone_.inventory().selectItem(cocoa, true)) continue;
            controls.setTarget({rot, true});
            if (ec.isLookingAt(pos)) controls.setInput(Input::ClickRight, true);
            return PathingCommand{nullptr, PathingCommandType::RequestPause};
        }
    }
    // bone meal on growing crops in reach
    std::function<bool(const HotbarStack&)> boneMeal = isBoneMeal;
    for (const BlockPos& pos : bonemealable) {
        if (!inReach(pos)) continue;
        // Aim low at the crop itself: bone meal must land on the crop's own
        // (tiny, age-scaled) hitbox — clicking the farmland under it does
        // not grow it on Bedrock. The interaction look path drops the
        // random-look jitter (see LookBehavior) so the aim the process
        // verifies is the aim the game raycasts for the click.
        Vec3d low{pos.x + 0.5, pos.y + 0.08, pos.z + 0.5};
        Rotation rot = rotation_utils::calcRotationFromVec3d(ec.playerHead(), low, ec.playerRotations());
        auto hit = rayTrace(ctx.bsi, ec.playerHead(), rot, reach);
        if (!hit || hit->pos != pos) continue;
        if (!isSafeToCancel || !baritone_.inventory().selectItem(boneMeal, true)) continue;
        controls.setTarget({rot, true});
        if (ec.isLookingAt(pos)) controls.setInput(Input::ClickRight, true);
        return PathingCommand{nullptr, PathingCommandType::RequestPause};
    }

    // honey from full beehives/nests (shears or glass bottle; a campfire
    // below keeps the bees calm — harvesting without smoke gets stung)
    for (const BlockPos& pos : toHoney) {
        if (!inReach(pos)) continue;
        const auto attemptKey = std::pair{pos.x, pos.z};
        const auto lastAttempt = honeyLastAttempt_.find(attemptKey);
        if (lastAttempt != honeyLastAttempt_.end() && tickCount_ - lastAttempt->second < 20 * 30) continue;
        bool smoked = false;
        for (int dy = -2; dy <= -1 && !smoked; ++dy)
            for (int dx = -1; dx <= 1 && !smoked; ++dx)
                for (int dz = -1; dz <= 1 && !smoked; ++dz) {
                    const std::string& belowName = ctx.props(pos.x + dx, pos.y + dy, pos.z + dz).name;
                    smoked = belowName == "minecraft:campfire" || belowName == "minecraft:soul_campfire";
                }
        if (!smoked) {
            if (!honeySkipLogged_) {
                honeySkipLogged_ = true;
                baritone_.logDirect("Farm: full hive/nest without a campfire below — skipping honey (bees would sting)");
            }
            continue;
        }
        Rotation rot = rotation_utils::calcRotationFromVec3d(ec.playerHead(), Vec3d::center(pos), ec.playerRotations());
        auto hit = rayTrace(ctx.bsi, ec.playerHead(), rot, reach);
        if (!hit || hit->pos != pos) continue;
        if (!isSafeToCancel) continue;
        if (!baritone_.inventory().selectItem(isShears, true) && !baritone_.inventory().selectItem(isGlassBottle, true)) continue;
        controls.setTarget({rot, true});
        if (ec.isLookingAt(pos)) {
            controls.setInput(Input::ClickRight, true);
            honeyLastAttempt_[attemptKey] = tickCount_;
            lastActionTick_ = tickCount_;
        }
        return PathingCommand{nullptr, PathingCommandType::RequestPause};
    }

    auto failed = [&] {
        failure_="Farming failed";
        baritone_.logDirect("Farming failed", true);
        if (st.notificationOnFarmFail) baritone_.logNotification("Farming failed", true);
        onLostControl();
        return PathingCommand{nullptr, PathingCommandType::RequestPause};
    };
    if (calcFailed) return failed();

    std::vector<GoalPtr> goals;
    for (const BlockPos& pos : toBreak) goals.push_back(std::make_shared<GoalBreak>(pos));
    if (baritone_.inventory().selectItem(plantable, false)) {
        for (const BlockPos& pos : openFarmland) goals.push_back(std::make_shared<GoalBlock>(pos.above()));
    }
    if (baritone_.inventory().selectItem(wart, false)) {
        for (const BlockPos& pos : openSoulSand) goals.push_back(std::make_shared<GoalBlock>(pos.above()));
    }
    if (baritone_.inventory().selectItem(cocoa, false)) {
        for (const BlockPos& pos : openLog)
            for (Direction d : kHorizontals) {
                BlockPos side = pos.offset(d);
                if (ctx.props(side.x, side.y, side.z).type == BlockType::Air) goals.push_back(std::make_shared<GoalGetToBlock>(side));
            }
    }
    if (baritone_.inventory().selectItem(boneMeal, false)) {
        for (const BlockPos& pos : bonemealable) goals.push_back(std::make_shared<GoalBlock>(pos));
    }
    {
        struct SpotPlant {
            const std::vector<BlockPos>* spots;
            bool (*isItem)(const HotbarStack&);
        };
        const SpotPlant plants[] = {{&openBerry, &isSweetBerries}, {&openMushroom, &isMushroomItem}, {&openChorus, &isChorusFruit}, {&openKelp, &isKelpItem}};
        for (const auto& plant : plants) {
            if (baritone_.inventory().selectItem(plant.isItem, false))
                for (const BlockPos& pos : *plant.spots) goals.push_back(std::make_shared<GoalBlock>(pos.above()));
        }
    }
    for (const EntityInfo& e : baritone_.player().entities()) {
        if (!e.isItem || !isCropDrop(e.itemName)) continue;
        if(!harvestDrop_.empty() && e.itemName!=harvestDrop_)continue;
        if (selection && !selection->contains({static_cast<int>(std::floor(e.position.x)), static_cast<int>(std::floor(e.position.y)),
                                             static_cast<int>(std::floor(e.position.z))})) continue;
        if (range_ != 0 && (e.position - Vec3d::center(center_)).lengthSq() > static_cast<double>(range_) * range_) continue;
        goals.push_back(std::make_shared<GoalBlock>(static_cast<int>(std::floor(e.position.x)),
                                                    static_cast<int>(std::floor(e.position.y + 0.1)),
                                                    static_cast<int>(std::floor(e.position.z))));
    }
    if (goals.empty()) {
        if (!harvestBlock_.empty()) return PathingCommand{nullptr, PathingCommandType::RequestPause};
        // Grace period after the last action: drops and freshly placed/
        // harvested blocks reach the world snapshot a few ticks later, and
        // completing instantly would skip the pickup/replant of the last
        // harvest (and miss blocks the scan snapshot has not caught up with).
        if (tickCount_ - lastActionTick_ <= 60) return PathingCommand{nullptr, PathingCommandType::RequestPause};
        // farmWaitForGrowth (Java): stay active while scanned crops are still
        // growing instead of finishing; the periodic rescan above picks them
        // up when they ripen.
        if (st.farmWaitForGrowth) {
            bool anyGrowing = false;
            for (const BlockPos& pos : *locations_) {
                if (range_ != 0 && pos.distSq(center_) > static_cast<int64_t>(range_) * range_) continue;
                const BlockProps& p = ctx.props(pos.x, pos.y, pos.z);
                if (p.matureGrowth > 0 && p.growth < p.matureGrowth) { anyGrowing = true; break; }
            }
            if (anyGrowing) {
                if (!waitLogged_) {
                    waitLogged_ = true;
                    baritone_.logDirect("Farm: no ripe crops right now; waiting for growth (farmWaitForGrowth)");
                }
                return PathingCommand{nullptr, PathingCommandType::RequestPause};
            }
        }
        waitLogged_ = false;
        onLostControl();
        baritone_.logDirect("Farming complete: no eligible crops or planting spots remain");
        return PathingCommand{nullptr, PathingCommandType::CancelAndSetGoal};
    }
    return PathingCommand{std::make_shared<GoalComposite>(std::move(goals)), PathingCommandType::SetGoalAndPath};
}

}  // namespace baritone

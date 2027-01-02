// Offline tests of the pathfinding core. Run: build/bin/RelWithDebInfo/baritone_tests.exe
#include <chrono>
#include <cstdlib>
#include <sstream>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <format>
#include <functional>
#include <random>
#include <set>
#include <string>
#include <vector>
#include <thread>
#include "baritone/production/RecipePlanner.h"

#include "TestWorld.h"
#include "TestPlayer.h"
#include "SimPlayer.h"
#include "baritone/Settings.h"
#include "baritone/Baritone.h"
#include "baritone/selection/ClickSelection.h"
#include "baritone/behavior/InventoryBehavior.h"
#include "baritone/pathing/calc/AStarPathFinder.h"
#include "baritone/pathing/calc/PathPreview.h"
#include "baritone/pathing/movement/CornerJump.h"
#include "baritone/pathing/RailPath.h"
#include "baritone/pathing/goals/Goal.h"
#include "baritone/cache/CachedWorld.h"
#include "baritone/cache/CachedMesh.h"
#include "baritone/cache/ChunkPackerQueue.h"
#include "baritone/cache/WorldScanner.h"
#include "baritone/elytra/ElytraPathFinder.h"
#include "baritone/elytra/ElytraPhysics.h"
#include "baritone/schematic/Inflate.h"
#include "baritone/schematic/Orientation.h"
#include "baritone/schematic/Schematic.h"
#include "baritone/schematic/SchematicWorkspace.h"
#include "baritone/schematic/SchematicCatalog.h"
#include "baritone/api/TransferReconciliation.h"
#include "baritone/world/TerrainDump.h"
#include "baritone/world/PortalGraph.h"
#include "baritone/world/PortalJourney.h"
#include "baritone/schematic/QuarryPlan.h"
#include "baritone/schematic/MiningPlan.h"
#include "baritone/schematic/PreviewExport.h"
#include "baritone/schematic/SchematicLoadJob.h"
#include "baritone/schematic/SchematicSurvey.h"
#include "baritone/process/GatherProcess.h"
#include "baritone/world/StructureFinder.h"
#include "baritone/schematic/SchematicExport.h"
#include "baritone/task/TaskQueue.h"
#include "baritone/task/Workflow.h"
#include "baritone/task/WorkflowTemplates.h"
#include "baritone/task/DiagnosticBundle.h"
#include "baritone/schematic/BuildAssistance.h"
#include "baritone/schematic/RoadPlan.h"
#include "baritone/world/MapFrame.h"
#include "baritone/task/CheckpointWriter.h"
#include "baritone/schematic/NbtReader.h"
#include "baritone/utils/CommandLine.h"
#include "InflateData.h"

using namespace baritone;
using test::Blocks;
using test::TestWorld;

namespace {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};
std::vector<TestCase>& tests() {
    static std::vector<TestCase> t;
    return t;
}
struct Register {
    Register(const char* name, std::function<void()> fn) { tests().push_back({name, std::move(fn)}); }
};
struct Failure {
    std::string message;
};

#define TEST(name)                                     \
    static void test_##name();                         \
    static Register reg_##name(#name, test_##name);    \
    static void test_##name()

#define CHECK(cond)                                                                                  \
    do {                                                                                             \
        if (!(cond)) throw Failure{std::format("{}:{}: CHECK({}) failed", __FILE__, __LINE__, #cond)}; \
    } while (0)

#define CHECK_MSG(cond, msg)                                                                              \
    do {                                                                                                  \
        if (!(cond)) throw Failure{std::format("{}:{}: CHECK({}) failed: {}", __FILE__, __LINE__, #cond, msg)}; \
    } while (0)

// Restores the settings changed by a test.
struct SettingsGuard {
    Settings saved = Settings::get();
    ~SettingsGuard() { Settings::get() = saved; }
};

PathCalculationResult findPath(const TestWorld& world, BlockPos start, GoalPtr goal, bool hasThrowaway = false,
                               long timeoutMs = 2000) {
    PlayerAbilities abilities;
    abilities.hasThrowaway = hasThrowaway;
    auto ctx = std::make_unique<CalculationContext>(world.snapshot(), abilities, true);
    AStarPathFinder finder(start, goal, std::move(ctx), Favoring{});
    return finder.calculate(timeoutMs, timeoutMs);
}

std::string describe(const PathCalculationResult& r) {
    if (!r.path) return "no path";
    std::string s = std::format("{} positions, {:.1f} ticks:", r.path->length(), r.path->totalTicks());
    for (const auto& m : r.path->movements()) s += std::format(" [{}->{} t{}]", m.src, m.dest, static_cast<int>(m.type));
    return s;
}

bool uses(const PathCalculationResult& r, MovementType type) {
    if (!r.path) return false;
    for (const auto& m : r.path->movements())
        if (m.type == type) return true;
    return false;
}

// ---------------------------------------------------------------------------

TEST(costs_match_baritone) {
    CHECK(std::abs(costs::WALK_ONE_BLOCK_COST - 4.6328) < 0.001);
    CHECK(std::abs(costs::SPRINT_ONE_BLOCK_COST - 3.5638) < 0.001);
    // distanceToTicks(1.25) - distanceToTicks(0.25) = 6.2346 - 3.0711
    CHECK_MSG(std::abs(costs::JUMP_ONE_BLOCK_COST - 3.1635) < 0.001, std::to_string(costs::JUMP_ONE_BLOCK_COST));
    CHECK(std::abs(costs::fallCost(1) - 5.6122) < 0.01);
}

TEST(flat_walk_straight) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(10, 1, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(r.path->length() == 11, describe(r));
    CHECK(r.path->dest() == (BlockPos{10, 1, 0}));
    // sprinting the whole way
    CHECK_MSG(std::abs(r.path->totalTicks() - 10 * costs::SPRINT_ONE_BLOCK_COST) < 0.01, describe(r));
}

TEST(flat_walk_diagonal) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(8, 1, 8));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(r.path->length() == 9, describe(r));  // 8 diagonal moves
    CHECK(uses(r, MovementType::Diagonal));
}

TEST(walk_around_wall_without_breaking) {
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    w.fill(5, 1, -5, 5, 3, 5, b.stone);  // wall x=5, z in -5..5, 3 high
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(10, 1, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    for (const auto& p : r.path->positions()) CHECK_MSG(!(p.x == 5 && p.z >= -5 && p.z <= 5), describe(r));
}

TEST(break_through_wall) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    w.fill(5, 1, -30, 5, 2, 30, b.dirt);  // long dirt wall: breaking is cheaper than walking around
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(10, 1, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    // either through the wall or over it after breaking its top block, but not around it
    for (const auto& p : r.path->positions()) CHECK_MSG(p.z >= -2 && p.z <= 2, describe(r));
}

TEST(ascend_step) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    w.fill(3, 1, -20, 20, 1, 20, b.stone);  // one block higher plateau from x=3
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(6, 2, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Ascend), describe(r));
}

TEST(descend_and_fall) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(-10, b.stone);
    w.fill(-20, -9, -20, 3, 0, 20, b.stone);  // cliff: plateau at y=0 for x<=3, ground at y=-10 after
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(8, -9, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    // 10 blocks is above maxFallHeightNoWater without a bucket: must not be a single fall
    for (const auto& m : r.path->movements()) CHECK_MSG(m.src.y - m.dest.y <= 4, describe(r));
}

TEST(fall_into_water) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(-20, b.stone);
    w.fill(-20, -19, -20, 3, 0, 20, b.stone);
    w.fill(4, -19, -3, 8, -17, 3, b.water);  // a pool 3 deep at the bottom of the cliff
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    auto r = findPath(w, {2, 1, 0}, std::make_shared<GoalBlock>(5, -17, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Fall), describe(r));
}

TEST(water_bucket_fall) {
    // off a 14 high pillar: only with a water bucket (maxFallHeightBucket), never in the nether
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    w.fill(0, 1, 0, 0, 14, 0, b.stone);
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    auto withBucket = [&](bool bucket) {
        PlayerAbilities abilities;
        abilities.hasWaterBucket = bucket;
        AStarPathFinder finder({0, 15, 0}, std::make_shared<GoalBlock>(3, 1, 0),
                               std::make_unique<CalculationContext>(w.snapshot(), abilities, true), Favoring{});
        return finder.calculate(2000, 2000);
    };
    auto r = withBucket(true);
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Fall), describe(r));
    auto none = withBucket(false);
    CHECK_MSG(none.type != PathResultType::SuccessToGoal, describe(none));
}

TEST(pillar_up_with_blocks) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(0, 4, 0), /*hasThrowaway=*/true);
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Pillar), describe(r));
}

TEST(no_pillar_without_blocks) {
    const Blocks& b = Blocks::get();
    TestWorld w(2);
    w.floor(0, b.stone);
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(0, 4, 0), false, 300);
    CHECK_MSG(r.type != PathResultType::SuccessToGoal, describe(r));
}

TEST(swim_to_surface_without_placing_or_breaking) {
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w(1);
    w.floor(0, b.stone);
    w.fill(-3, 1, -3, 3, 3, 3, b.water);
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(0, 3, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Pillar), describe(r));
    PlayerAbilities abilities;
    CalculationContext open(w.snapshot(), abilities, true);
    CHECK(movement_costs::pillar(open, 0, 2, 0) < costs::COST_INF);
    w.set(0, 4, 0, b.stone);
    CalculationContext ceiling(w.snapshot(), abilities, true);
    CHECK(movement_costs::pillar(ceiling, 0, 2, 0) >= costs::COST_INF);
    w.set(0, 4, 0, b.lava);
    CalculationContext hazard(w.snapshot(), abilities, true);
    CHECK(movement_costs::pillar(hazard, 0, 2, 0) >= costs::COST_INF);
}

TEST(bridge_over_gap) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(-20, 0, -1, 0, 0, 1, b.stone);   // start platform
    w.fill(6, 0, -1, 20, 0, 1, b.stone);    // end platform, gap x=1..5 over the void
    SettingsGuard guard;
    auto r = findPath(w, {-2, 1, 0}, std::make_shared<GoalBlock>(8, 1, 0), /*hasThrowaway=*/true);
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
}

TEST(clear_movement_skips_falling_block_scan) {
    SettingsGuard guard;
    Settings::get().pauseMiningForFallingBlocks = true;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(0, 0, 0, 1, 0, 0, b.stone);
    struct Player : test::TestPlayer {
        mutable int entityQueries = 0;
        std::vector<EntityInfo> entities() const override {
            ++entityQueries;
            return nearby;
        }
    } player;
    InventoryBehavior inventory(player);
    CalculationContext calc(w.snapshot(), {}, false);
    ExecContext ctx{player, calc, inventory, {0, 1, 0}};
    auto move = Movement::create({MovementType::Traverse, {0, 1, 0}, {1, 1, 0}, 5, true});
    CHECK(move->update(ctx) == MovementStatus::Running);
    CHECK(player.entityQueries == 0);

    w.set(1, 1, 0, b.stone);
    EntityInfo falling;
    falling.type = "minecraft:falling_block";
    falling.position = {1.5, 2, 0.5};
    player.nearby.push_back(falling);
    CHECK(move->update(ctx) == MovementStatus::Prepping);
    CHECK(player.entityQueries == 1);
    CHECK(!move->state().input(Input::ClickLeft));
}

TEST(parkour_gap) {
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(-20, 0, -1, 0, 0, 1, b.stone);
    w.fill(3, 0, -1, 20, 0, 1, b.stone);  // 2 block gap
    auto r = findPath(w, {-2, 1, 0}, std::make_shared<GoalBlock>(6, 1, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Parkour), describe(r));
}

TEST(parkour_diagonal) {
    // a 3x3 platform, then single blocks that only meet diagonally over the void: the first
    // one is 2 blocks diagonally away from the corner (a jump), the others touch by the corners
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(-1, 0, -1, 1, 0, 1, b.stone);
    for (int i = 3; i <= 6; ++i) w.fill(i, 0, i, i, 0, i, b.stone);
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(6, 1, 6));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Parkour), describe(r));
    // never over lava
    TestWorld lava;
    lava.fill(-1, 0, -1, 1, 0, 1, b.stone);
    lava.fill(3, 0, 3, 3, 0, 3, b.stone);
    lava.fill(2, 0, 2, 2, 0, 2, b.lava);  // right under the gap
    auto rl = findPath(lava, {0, 1, 0}, std::make_shared<GoalBlock>(3, 1, 3));
    for (const auto& m : rl.path ? rl.path->movements() : std::vector<MovementSpec>{})
        CHECK_MSG(!(m.type == MovementType::Parkour && m.src == BlockPos{1, 1, 1}), describe(rl));
    // a wall in a corner cell blocks the jump (the body sweeps through it)
    TestWorld wall;
    wall.fill(-1, 0, -1, 1, 0, 1, b.stone);
    wall.fill(3, 0, 3, 3, 0, 3, b.stone);
    wall.fill(2, 1, 1, 2, 3, 1, b.stone);
    auto rw = findPath(wall, {1, 1, 1}, std::make_shared<GoalBlock>(3, 1, 3));
    CalculationContext wallContext(wall.snapshot(), {}, true);
    CHECK(!movement_costs::parkourJump(wallContext, {1, 1, 1}, {3, 1, 3}));
    for (const auto& m : rw.path ? rw.path->movements() : std::vector<MovementSpec>{})
        CHECK_MSG(!(m.type == MovementType::Parkour && m.src == BlockPos{1, 1, 1}), describe(rw));
}

TEST(parkour_routes_around_a_corner) {
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowSprint = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const auto stone = Blocks::get().stone;
    TestWorld w;
    w.fill(0, 0, 0, 2, 0, 0, stone);
    w.fill(1, 1, 0, 1, 3, 0, stone);
    w.fill(-1, 0, -1, 3, 3, -1, stone);
    const BlockPos start{0, 1, 0}, finish{2, 1, 0};
    auto route = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(route.type == PathResultType::SuccessToGoal, describe(route));
    CHECK_MSG(uses(route, MovementType::ParkourCorner), describe(route));

    w.fill(-1, 0, 1, 3, 3, 1, stone);
    route = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK(route.type != PathResultType::SuccessToGoal);
}

TEST(parkour_turns_to_land_on_a_lower_platform) {
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowSprint = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const auto stone = Blocks::get().stone;
    TestWorld w;
    w.set(0, 0, 0, stone);
    w.set(3, -1, 1, stone);
    w.fill(-1, -1, -1, 4, 4, -1, stone);
    w.fill(2, 1, 1, 2, 4, 1, stone);
    const BlockPos start{0, 1, 0}, finish{3, 0, 1};
    const auto route = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(route.type == PathResultType::SuccessToGoal, describe(route));
    CHECK_MSG(uses(route, MovementType::ParkourCorner), describe(route));
}

TEST(parkour_plans_between_shulker_platforms) {
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowParkourAscend = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const auto stone = Blocks::get().stone;
    BlockProps box;
    box.name = "minecraft:black_shulker_box";
    box.parkourSupport = ParkourSupport::ShulkerBox;
    const auto shulker = BlockRegistry::get().add(box);
    TestWorld w;
    w.set(0, 0, 0, stone);
    w.set(1, 1, 0, shulker);
    w.set(1, 2, 0, shulker);
    w.set(1, 3, 0, stone);
    const BlockPos start{0, 1, 0}, finish{1, 4, 0};
    auto route = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(route.type == PathResultType::SuccessToGoal, describe(route));
    CHECK_MSG(uses(route, MovementType::ParkourShulker), describe(route));

    w.set(2, 0, 0, stone);
    CalculationContext ctx(w.snapshot(), {}, true);
    ctx.failedShulkerClimbs.emplace_back(start, finish);
    CHECK(movement_costs::shulkerClimb(ctx, start, finish) >= costs::COST_INF);
    CHECK(movement_costs::shulkerClimb(ctx, {2, 1, 0}, finish) < costs::COST_INF);

    w.set(1, 2, 0, stone);
    w.set(1, 3, 0, kAir);
    const BlockPos shorterFinish{1, 3, 0};
    route = findPath(w, start, std::make_shared<GoalBlock>(shorterFinish));
    CHECK_MSG(route.type == PathResultType::SuccessToGoal, describe(route));
    CHECK_MSG(uses(route, MovementType::ParkourShulker), describe(route));
}

TEST(parkour_on_offset_rods) {
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowParkourAscend = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    BlockProps rod;
    rod.name = "minecraft:end_rod";
    rod.height = 0.625f;
    rod.parkourSupport = ParkourSupport::RodX;
    const StateId horizontal = BlockRegistry::get().add(rod);
    rod.height = 1.0f;
    rod.parkourSupport = ParkourSupport::RodY;
    const StateId vertical = BlockRegistry::get().add(rod);
    TestWorld w;
    w.set(0, 0, 0, b.stone);
    w.set(2, 1, 1, horizontal);
    w.set(4, 1, 1, vertical);
    const BlockPos start{0, 1, 0}, first{2, 2, 1}, finish{4, 2, 1};
    auto r = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK(r.path->positions() == std::vector<BlockPos>({start, first, finish}));
    for (const auto& spec : r.path->movements()) CHECK(spec.type == MovementType::Parkour);

    test::TestPlayer player;
    InventoryBehavior inventory(player);
    CalculationContext calc(w.snapshot(), {}, false);
    ExecContext ctx{player, calc, inventory, start};
    auto move = Movement::create(r.path->movements().front());
    player.feet = {2.5, 1.625, 1.5};
    player.grounded = false;
    CHECK(move->update(ctx) == MovementStatus::Running);
    player.grounded = true;
    CHECK(ctx.playerFeet() == first);
    CHECK(move->update(ctx) == MovementStatus::Success);
}

TEST(parkour_checks_ceiling_along_the_jump) {
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowParkourAscend = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    BlockProps slab;
    slab.name = "minecraft:stone_slab";
    slab.type = BlockType::Slab;
    slab.topSlab = slab.solidTop = true;
    TestWorld w;
    w.set(0, 0, 0, b.stone);
    w.set(0, 3, 0, BlockRegistry::get().add(std::move(slab)));
    w.set(2, 1, 0, b.stone);
    const BlockPos start{0, 1, 0}, finish{2, 2, 0};
    auto r = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK(uses(r, MovementType::Parkour));

    w.set(1, 3, 0, b.stone);
    auto blocked = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(blocked.type != PathResultType::SuccessToGoal, describe(blocked));
}

StateId testCandle(bool several = false) {
    BlockProps candle;
    candle.name = "minecraft:green_candle";
    candle.height = 0.375f;
    candle.hardness = 0.1f;
    candle.parkourSupport = several ? ParkourSupport::Candles : ParkourSupport::Candle;
    candle.states = {{"candles", several ? "3" : "0"}, {"lit", "0"}};
    return BlockRegistry::get().add(std::move(candle));
}

TEST(parkour_sprints_under_a_candle_three_blocks_up) {
    // Dean's Terrible Towers: a 3 block gap with candles 3 blocks above the jump. The head
    // bumps them at the top of the jump, which only costs about one tick of flight.
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowParkourAscend = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.set(0, 0, 0, b.stone);
    w.set(4, 0, 0, b.stone);
    w.set(2, 4, 0, testCandle());
    const BlockPos start{0, 1, 0}, finish{4, 1, 0};
    auto r = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Parkour), describe(r));

    // climbing a block needs the whole jump height: not under a ceiling
    TestWorld climb;
    climb.set(0, 0, 0, b.stone);
    climb.set(3, 1, 0, b.stone);
    CalculationContext open(climb.snapshot(), {}, true);
    MoveResult res;
    movement_costs::parkour(open, 0, 1, 0, Direction::East, res);
    CHECK_MSG(res.cost < costs::COST_INF && res.y == 2, std::format("{} {}", res.cost, res.y));
    climb.set(2, 4, 0, b.stone);
    CalculationContext low(climb.snapshot(), {}, true);
    res.reset();
    movement_costs::parkour(low, 0, 1, 0, Direction::East, res);
    CHECK_MSG(res.cost >= costs::COST_INF, std::format("{} {}", res.cost, res.y));
}

TEST(parkour_lands_on_candles) {
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowParkourAscend = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.set(0, 0, 0, b.stone);
    w.set(0, 0, 2, testCandle());
    w.set(0, 0, 4, testCandle(true));
    w.set(0, 0, 6, b.stone);
    const BlockPos start{0, 1, 0}, finish{0, 1, 6};
    auto r = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(r.path && r.path->positions() == std::vector<BlockPos>({start, {0, 1, 2}, {0, 1, 4}, finish}), describe(r));

    // Baritone's grid jump assumes full blocks: never from a candle (0.625 lower than a block)
    CalculationContext ctx(w.snapshot(), {}, true);
    MoveResult res;
    movement_costs::parkour(ctx, 0, 1, 2, Direction::South, res);
    CHECK_MSG(res.cost >= costs::COST_INF, std::format("{} -> {} {} {}", res.cost, res.x, res.y, res.z));

    // standing on a candle is the block above it, like a slab
    test::TestPlayer player;
    InventoryBehavior inventory(player);
    CalculationContext calc(w.snapshot(), {}, false);
    ExecContext exec{player, calc, inventory, start};
    player.feet = {0.5, 0.375, 2.5};
    player.grounded = true;
    CHECK_MSG(exec.playerFeet() == (BlockPos{0, 1, 2}), std::format("{}", exec.playerFeet()));
}

TEST(parkour_turns_around_a_block_between_two_candles) {
    SettingsGuard guard;
    Settings::get().allowParkour = Settings::get().allowParkourAscend = Settings::get().allowSprint = true;
    Settings::get().allowBreak = Settings::get().allowPlace = false;
    TestWorld world;
    const BlockPos src{0, 1, 0}, dest{1, 2, 1};
    world.set(0, 0, 0, testCandle());
    world.set(1, 1, 1, testCandle());
    world.fill(0, 0, 1, 0, 1, 1, Blocks::get().stone);
    CalculationContext ctx(world.snapshot(), {.adventure = true}, true);
    CHECK(movement_costs::ascend(ctx, 0, 1, 0, 0, 1) >= costs::COST_INF);
    auto jump = movement_costs::planCornerJump(ctx, src, dest);
    CHECK(jump && std::abs(jump->start.y - 0.375) < 0.001);
    auto route = findPath(world, src, std::make_shared<GoalBlock>(dest));
    CHECK_MSG(uses(route, MovementType::ParkourCorner), describe(route));
    world.set(0, 1, 2, Blocks::get().stone);
    CalculationContext exit(world.snapshot(), {.adventure = true}, true);
    CHECK(movement_costs::traverse(exit, 1, 2, 1, 0, 1) >= costs::COST_INF);
    MoveResult diagonal;
    movement_costs::diagonal(exit, 1, 2, 1, 0, 2, diagonal);
    CHECK(diagonal.cost >= costs::COST_INF);
    CHECK(movement_costs::parkourJump(exit, dest, {0, 2, 1}).has_value());
}

TEST(parkour_hops_under_a_low_ceiling) {
    // a one block gap with a block at head height above it: a normal jump bumps 0.2 up
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowSprint = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(0, 0, -2, 0, 0, 2, b.stone);
    w.fill(2, 0, -2, 2, 0, 2, b.stone);
    w.set(1, 3, 0, b.stone);
    const BlockPos start{0, 1, 0}, finish{2, 1, 0};
    CalculationContext ctx(w.snapshot(), {}, true);
    MoveResult res;
    movement_costs::parkour(ctx, 0, 1, 0, Direction::East, res);
    CHECK(res.cost >= costs::COST_INF);  // Baritone's jump needs the head room
    CHECK(movement_costs::isCornerJump(ctx, start, finish));
    CHECK(movement_costs::planCornerJump(ctx, start, finish).has_value());
    auto r = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
}

TEST(parkour_lands_one_block_lower_under_a_low_roof) {
    SettingsGuard guard;
    Settings::get().allowParkour = Settings::get().allowSprint = true;
    Settings::get().allowBreak = Settings::get().allowPlace = false;
    TestWorld world;
    const BlockPos start{0, 2, 0}, landing{3, 1, 0};
    const auto stone = Blocks::get().stone;
    world.set(0, 1, 0, stone);
    world.set(3, 0, 0, stone);
    world.fill(1, 4, 0, 3, 4, 0, stone);
    CalculationContext ctx(world.snapshot(), {.adventure = true}, true);
    auto route = findPath(world, start, std::make_shared<GoalBlock>(landing));
    CHECK_MSG(uses(route, MovementType::ParkourCorner), describe(route));
    ctx.maxFallHeightNoWater = 0;
    CHECK(!movement_costs::isCornerJump(ctx, start, landing));
    world.fill(1, 2, -1, 1, 3, 1, stone);
    CalculationContext blocked(world.snapshot(), {.adventure = true}, true);
    CHECK(!movement_costs::planCornerJump(blocked, start, landing));
}

TEST(parkour_can_jump_out_from_under_an_overhang) {
    SettingsGuard guard;
    Settings::get().allowParkour = Settings::get().allowParkourAscend = Settings::get().allowSprint = true;
    Settings::get().allowBreak = Settings::get().allowPlace = false;
    TestWorld world;
    const auto stone = Blocks::get().stone;
    const BlockPos start{0, 1, 0}, landing{3, 2, 0};
    world.set(0, 0, 0, stone);
    world.set(0, 3, 0, stone);
    world.set(3, 1, 0, stone);
    world.set(3, 4, 0, stone);
    CalculationContext ctx(world.snapshot(), {.adventure = true}, true);
    auto jump = movement_costs::planCornerJump(ctx, start, landing);
    CHECK(jump && std::ranges::count_if(jump->inputs, [](const auto& input) { return input.jump; }) == 1);
    auto path = findPath(world, start, std::make_shared<GoalBlock>(landing));
    CHECK_MSG(uses(path, MovementType::ParkourCorner), describe(path));
    world.set(1, 3, 0, stone);
    CalculationContext extendedRoof(world.snapshot(), {.adventure = true}, true);
    CHECK(!movement_costs::planCornerJump(extendedRoof, start, landing));
}

TEST(terrain_dump_round_trip) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.set(1, 2, 3, b.stone);
    const StateId candle = testCandle(true);
    w.set(-2, 5, 4, candle);
    const std::string text = writeTerrainDump(*w.snapshot(), {-4, 0, 0}, {4, 8, 8}, {0.5, 1, 0.5});
    std::istringstream in(text);
    const TerrainDump dump = readTerrainDump(in);
    CHECK(dump.blocks.size() == 2);
    CHECK(dump.player.y == 1);
    auto world = buildTerrainWorld(dump);
    const auto loaded = world->chunk(-1, 0);
    CHECK(loaded != nullptr);
    if (!loaded) return;
    const BlockProps& back = BlockRegistry::get().props(loaded->get(-2 & 15, 5, 4));
    CHECK(back.name == "minecraft:green_candle" && back.parkourSupport == ParkourSupport::Candles);
    CHECK(std::abs(back.height - 0.375f) < 1e-6 && back.state("candles") == "3");
    CHECK(BlockRegistry::get().props(world->chunk(0, 0)->get(1, 2, 3)).name == "minecraft:stone");
    std::istringstream broken("BBTERRAIN 2\n");
    bool threw = false;
    try { readTerrainDump(broken); } catch (const std::runtime_error&) { threw = true; }
    CHECK(threw);
}

TEST(path_waits_for_landing_before_replanning) {
    // A failed jump replanned from mid-air finds nothing and gave up the whole #goto.
    SettingsGuard guard;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    test::TestPlayer player;
    player.feet = {0.5, 4, 0.5};
    player.grounded = false;
    Baritone bot(player, [](const std::string&, bool) {});
    bot.tick(w.snapshot());
    bot.tick(w.snapshot());
    CHECK(!bot.pathing().secretInternalSetGoalAndPath(std::make_shared<GoalBlock>(8, 1, 0)));
    CHECK(!bot.pathing().hasInProgress() && !bot.pathing().isPathing());
    player.feet = {0.5, 1, 0.5};
    player.grounded = true;
    bot.tick(w.snapshot());
    CHECK(bot.pathing().secretInternalSetGoalAndPath(std::make_shared<GoalBlock>(8, 1, 0)));
    bot.cancelEverything();
}

StateId testLadder(const char* facing) {
    BlockProps ladder;
    ladder.name = "minecraft:ladder";
    ladder.type = BlockType::Ladder;
    ladder.pathfindable = true;
    ladder.height = 1.f;
    ladder.hardness = 0.4f;
    ladder.states = {{"facing_direction", facing}};
    return BlockRegistry::get().add(std::move(ladder));
}

TEST(parkour_jumps_into_a_hanging_ladder) {
    // Dean's Terrible Towers: a ladder hangs on a wall, its bottom 2 blocks above the floor
    // in front of it. Jump in (the feet reach its cell at the top of the jump), climb, step off.
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    const StateId ladder = testLadder("2");  // faces north: hangs on the block south of it
    TestWorld w;
    w.set(0, 0, 0, b.stone);           // the floor in front, 2 blocks away
    w.fill(0, 2, 3, 0, 3, 3, b.stone);  // the block the ladder hangs on
    w.set(0, 2, 2, ladder);
    w.set(0, 3, 2, ladder);
    const BlockPos start{0, 1, 0}, finish{0, 4, 3};
    CalculationContext ctx(w.snapshot(), {}, true);
    MoveResult res;
    movement_costs::ladderJump(ctx, 0, 1, 0, Direction::South, res);
    CHECK_MSG(res.cost < costs::COST_INF && res.x == 0 && res.y == 2 && res.z == 2,
              std::format("{} -> {} {} {}", res.cost, res.x, res.y, res.z));
    auto r = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Pillar), describe(r));

    // without the block behind, nothing stops us in the ladder's cell
    w.fill(0, 2, 3, 0, 3, 3, kAir);
    CalculationContext open(w.snapshot(), {}, true);
    res.reset();
    movement_costs::ladderJump(open, 0, 1, 0, Direction::South, res);
    CHECK(res.cost >= costs::COST_INF);

    // a ladder starting at head height: jump straight up into it
    TestWorld under;
    under.set(0, 0, 0, b.stone);
    under.fill(0, 2, 1, 0, 4, 1, b.stone);
    under.fill(0, 2, 0, 0, 4, 0, ladder);
    CalculationContext low(under.snapshot(), {}, true);
    CHECK(movement_costs::pillar(low, 0, 1, 0) < costs::COST_INF);
}

TEST(parkour_jumps_under_a_ladder_plate) {
    // a ladder at head height is a thin plate on a wall: the head passes beside it
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowParkourAscend = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.set(0, 0, 0, b.stone);
    w.set(0, 1, -2, b.stone);
    w.set(0, 3, 0, testLadder("3"));  // above the start, hanging on the block north of it
    w.set(0, 3, 1, b.stone);
    CalculationContext ctx(w.snapshot(), {}, true);
    MoveResult res;
    movement_costs::parkour(ctx, 0, 1, 0, Direction::North, res);
    CHECK_MSG(res.cost < costs::COST_INF && res.y == 2 && res.z == -2, std::format("{} {} {}", res.cost, res.y, res.z));
}

TEST(edge_walk_passes_beside_honey) {
    // Dean's Terrible Towers: a wall of honey on the floor. Honey is 1/16 smaller than its
    // cell: sneak along the edge of the floor, the body over the void beside it.
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    BlockProps honeyProps;
    honeyProps.name = "minecraft:honey_block";
    honeyProps.type = BlockType::Honey;
    honeyProps.height = 0.9375f;
    const StateId honey = BlockRegistry::get().add(std::move(honeyProps));
    TestWorld w;
    w.fill(0, 0, 0, 4, 0, 0, b.stone);
    w.fill(0, 0, 1, 4, 3, 1, b.stone);  // a wall on the other side
    w.fill(1, 1, 0, 3, 2, 0, honey);
    const BlockPos start{0, 1, 0}, finish{4, 1, 0};
    CalculationContext ctx(w.snapshot(), {}, true);
    auto walk = movement_costs::edgeWalk(ctx, start, finish);
    CHECK_MSG(walk && walk->side == -1, walk ? std::format("side {}", walk->side) : std::string("none"));
    auto r = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::EdgeWalk), describe(r));

    // stone leaves no room beside it
    w.fill(1, 1, 0, 3, 2, 0, b.stone);
    CalculationContext full(w.snapshot(), {}, true);
    CHECK(!movement_costs::edgeWalk(full, start, finish));
    // nothing in the way: just walk
    w.fill(1, 1, 0, 3, 2, 0, kAir);
    CalculationContext empty(w.snapshot(), {}, true);
    CHECK(!movement_costs::edgeWalk(empty, start, finish));
}

TEST(loose_tripwire_is_not_avoided) {
    // parkour maps stretch strings on the way; only a tripwire held by hooks triggers something
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    BlockProps loose;
    loose.name = "minecraft:trip_wire";
    loose.collides = false;
    loose.pathfindable = true;
    loose.states = {{"attached_bit", "0"}, {"suspended_bit", "1"}};
    BlockProps armed = loose;
    armed.states = {{"attached_bit", "1"}, {"suspended_bit", "1"}};
    const StateId looseId = BlockRegistry::get().add(loose), armedId = BlockRegistry::get().add(armed);
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(0, 0, -1, 4, 0, 1, b.stone);
    w.fill(0, 1, 1, 4, 3, 1, b.stone);
    w.fill(0, 1, -1, 4, 3, -1, b.stone);  // a corridor
    w.set(2, 1, 0, looseId);
    CalculationContext ctx(w.snapshot(), {}, true);
    CHECK(!ctx.isAvoided(BlockRegistry::get().props(looseId)));
    CHECK(ctx.isAvoided(BlockRegistry::get().props(armedId)));
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(4, 1, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK(movement_costs::traverse(ctx, 1, 1, 0, 2, 0) < costs::COST_INF);
    w.set(2, 1, 0, armedId);
    CalculationContext armedCtx(w.snapshot(), {}, true);
    CHECK(movement_costs::traverse(armedCtx, 1, 1, 0, 2, 0) >= costs::COST_INF);
}

TEST(shulker_climb_uses_the_side_the_lid_opens_to) {
    // the opening lid is the step: only from the side it opens to (Bedrock facing in the block entity)
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowParkourAscend = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const auto stone = Blocks::get().stone;
    BlockProps box;
    box.name = "minecraft:black_shulker_box";
    box.parkourSupport = ParkourSupport::ShulkerBox;
    box.solidTop = true;
    const auto shulker = BlockRegistry::get().add(box);
    TestWorld w;
    w.set(0, 0, 0, stone);
    w.set(2, 0, 0, stone);
    w.set(1, 1, 0, shulker);
    w.set(1, 2, 0, stone);
    const BlockPos east{2, 1, 0}, west{0, 1, 0}, finish{1, 3, 0};
    CalculationContext unknown(w.snapshot(), {}, true);
    CHECK(movement_costs::shulkerClimb(unknown, east, finish) < costs::COST_INF);
    CHECK(movement_costs::shulkerClimb(unknown, west, finish) < costs::COST_INF);
    w.snapshot()->mutableChunk(0, 0)->setFacing(1, 1, 0, 5);  // opens to the east
    CalculationContext known(w.snapshot(), {}, true);
    CHECK(movement_costs::shulkerClimb(known, east, finish) < costs::COST_INF);
    CHECK(movement_costs::shulkerClimb(known, west, finish) >= costs::COST_INF);
    // and the dump keeps it
    const std::string text = writeTerrainDump(*w.snapshot(), {-1, 0, -1}, {3, 3, 1}, {0.5, 1, 0.5});
    std::istringstream in(text);
    const TerrainDump dump = readTerrainDump(in);
    CHECK(dump.facings.size() == 1 && dump.facings[0].second == 5);
}

TEST(shulker_climb_waits_for_each_box_and_for_lid_contact) {
    SettingsGuard guard;
    Settings::get().allowParkour = Settings::get().allowParkourAscend = true;
    TestWorld world;
    const auto stone = Blocks::get().stone;
    BlockProps box;
    box.name = "minecraft:black_shulker_box";
    box.parkourSupport = ParkourSupport::ShulkerBox;
    box.solidTop = true;
    const auto id = BlockRegistry::get().add(box);
    world.set(0, 0, 0, id);
    world.fill(1, 1, 0, 1, 2, 0, id);
    world.set(1, 3, 0, stone);
    const BlockPos src{0, 1, 0}, dest{1, 4, 0};
    auto chunk = world.snapshot()->mutableChunk(0, 0);
    chunk->setFacing(1, 1, 0, 4);
    chunk->setFacing(1, 2, 0, 4);
    struct DelayedPlayer : test::TestPlayer {
        std::vector<BlockPos> requests;
        int closes = 0;
        bool openContainerAt(BlockPos p) override {
            requests.push_back(p);
            return true;
        }
        void closeOwnedContainer() override {
            ++closes;
            ownedContainer = containerOpened = false;
        }
    } player;
    player.feet = {0.245, 1, 0.5};
    player.facing.yaw = -90;
    CalculationContext calc(world.snapshot(), {.adventure = true}, false);
    const double cost = movement_costs::shulkerClimb(calc, src, dest);
    CHECK(cost < costs::COST_INF && !calc.permitsModify(src));
    InventoryBehavior inventory(player);
    ExecContext ctx{player, calc, inventory, src};
    auto move = Movement::create({MovementType::ParkourShulker, src, dest, cost, true});
    auto tick = [&] { return move->update(ctx); };
    CHECK(tick() == MovementStatus::Running);
    CHECK(player.requests == std::vector<BlockPos>({{1, 1, 0}}));
    for (int i = 0; i < 18; ++i) CHECK(tick() == MovementStatus::Running);
    player.containerOpened = player.ownedContainer = true;
    for (int i = 0; i < 11; ++i) CHECK(tick() == MovementStatus::Running && player.closes == 0);
    CHECK(tick() == MovementStatus::Running && player.closes == 1);
    player.facing.yaw = 85;
    CHECK(tick() == MovementStatus::Running && !move->state().input(Input::Jump));
    player.facing.yaw = -90;
    CHECK(tick() == MovementStatus::Running && move->state().input(Input::Jump));
    player.grounded = false;
    player.feet = {0.71, 2.75, 0.5};
    player.motion.y = 0.25;
    CHECK(tick() == MovementStatus::Running);
    CHECK(player.requests == std::vector<BlockPos>({{1, 1, 0}, {1, 2, 0}}));
    player.containerOpened = player.ownedContainer = true;
    for (int i = 0; i < 7; ++i) CHECK(tick() == MovementStatus::Running && player.closes == 1);
    player.feet.y = 3.02;
    player.motion.y = -0.23;
    CHECK(tick() == MovementStatus::Running && player.closes == 1);
    player.feet.y = 3.;
    player.motion.y = -0.078;
    CHECK(tick() == MovementStatus::Running && player.closes == 1);
    CHECK(tick() == MovementStatus::Running && player.closes == 2);
    CHECK(tick() == MovementStatus::Running && move->state().input(Input::Jump));
    player.feet = {1.5, 4., 0.5};
    player.grounded = true;
    CHECK(tick() == MovementStatus::Success && player.transferRequests == 0);
    move->reset();
    player.feet = {0.245, 1, 0.5};
    CHECK(tick() == MovementStatus::Running && player.requests.size() == 3);
    move.reset();
    CHECK(player.closes == 3);
}

TEST(staggered_shulker_wall_connects_confirmed_lids_to_a_stable_landing) {
    SettingsGuard guard;
    Settings::get().allowParkour = Settings::get().allowParkourAscend = true;
    Settings::get().allowBreak = Settings::get().allowPlace = false;
    TestWorld world;
    const auto stone = Blocks::get().stone;
    BlockProps box;
    box.name = "minecraft:black_shulker_box";
    box.parkourSupport = ParkourSupport::ShulkerBox;
    const auto id = BlockRegistry::get().add(box);
    const BlockPos start{2, 1, 3}, landing{1, 5, 2};
    const std::vector<BlockPos> boxes{{1, 1, 2}, {1, 2, 1}, {1, 3, 2}};
    world.set(2, 0, 3, stone);
    world.set(1, 4, 2, stone);
    for (auto b : boxes) {
        world.set(b.x, b.y, b.z, id);
        world.snapshot()->mutableChunk(0, 0)->setFacing(b.x, b.y, b.z, 5);
    }
    CalculationContext ctx(world.snapshot(), {.adventure = true}, true);
    auto route = movement_costs::shulkerWallTo(ctx, start, landing);
    CHECK(route && route->boxes == boxes && route->outward == Direction::East);
    auto path = findPath(world, start, std::make_shared<GoalBlock>(landing));
    CHECK_MSG(uses(path, MovementType::ShulkerWall), describe(path));
    world.snapshot()->mutableChunk(0, 0)->setFacing(1, 2, 1, 4);
    CalculationContext wrongFacing(world.snapshot(), {.adventure = true}, true);
    CHECK(!movement_costs::shulkerWallTo(wrongFacing, start, landing));
}

TEST(ladder_hops_up_a_zigzag_and_around_a_corner) {
    // Dean's Terrible Towers: single ladders 2 blocks apart and 2 up on one wall. Climb one, stand
    // on its thin top, jump into the next.
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    const StateId north = testLadder("2");  // hangs on the block south of it
    TestWorld w;
    w.set(0, 0, 0, b.stone);
    w.fill(-1, 0, 1, 3, 7, 1, b.stone);  // the wall
    w.set(0, 2, 0, north);               // starts at head height
    w.set(2, 4, 0, north);
    const BlockPos start{0, 1, 0}, finish{2, 5, 0};
    CalculationContext ctx(w.snapshot(), {}, true);
    CHECK(movement_costs::ladderHop(ctx, {0, 3, 0}, {2, 4, 0}) < costs::COST_INF);
    CHECK(movement_costs::ladderHop(ctx, {0, 2, 0}, {2, 4, 0}) >= costs::COST_INF);  // not from inside a ladder
    auto r = findPath(w, start, std::make_shared<GoalBlock>(finish));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::LadderHop), describe(r));

    // around the corner of the pillar they hang on (screenshot of the south and west faces)
    TestWorld corner;
    corner.set(1, 0, 2, b.stone);
    corner.fill(1, 0, 1, 1, 6, 1, b.stone);  // the pillar
    corner.set(1, 2, 2, testLadder("3"));    // south face
    corner.set(0, 3, 1, testLadder("4"));    // west face, one up
    CalculationContext cornerCtx(corner.snapshot(), {}, true);
    CHECK(movement_costs::ladderHop(cornerCtx, {1, 3, 2}, {0, 3, 1}) < costs::COST_INF);
    auto around = findPath(corner, {1, 1, 2}, std::make_shared<GoalBlock>(0, 4, 1));
    CHECK_MSG(around.type == PathResultType::SuccessToGoal, describe(around));
    CHECK_MSG(uses(around, MovementType::LadderHop), describe(around));
}

TEST(ladder_shimmy_along_a_row_under_a_ceiling) {
    // a row of ladders on a wall right under a ceiling: no room to stand on them, hang and move
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    const StateId east = testLadder("5");  // hangs on the block west of it
    TestWorld w;
    w.fill(-1, 0, 0, -1, 6, 4, b.stone);  // the wall
    w.fill(0, 5, 0, 2, 5, 4, b.stone);    // the ceiling
    for (int z = 0; z <= 4; ++z) w.set(0, 3, z, east);
    CalculationContext ctx(w.snapshot(), {}, true);
    CHECK(movement_costs::ladderShimmy(ctx, {0, 3, 0}, {0, 3, 1}) < costs::COST_INF);
    CHECK(movement_costs::ladderShimmy(ctx, {0, 3, 0}, {-1, 3, 0}) >= costs::COST_INF);  // into the wall
    auto r = findPath(w, {0, 3, 0}, std::make_shared<GoalBlock>(0, 3, 4));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::LadderShimmy), describe(r));
}

TEST(avoid_lava) {
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    w.fill(3, 0, -2, 7, 0, 2, b.lava);  // lava pool in the floor
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(10, 1, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    for (const auto& p : r.path->positions()) {
        bool overLava = p.x >= 3 && p.x <= 7 && p.z >= -2 && p.z <= 2 && p.y == 1;
        CHECK_MSG(!overLava, describe(r));
    }
}

TEST(ladder_climb) {
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    w.fill(-20, 1, 2, 20, 10, 2, b.stone);  // wall at z=2
    w.fill(-20, 10, -20, 20, 10, 20, b.stone);  // roof at y=10 except a hole
    w.set(0, 10, 0, kAir);
    w.set(0, 10, 1, kAir);
    w.fill(0, 1, 1, 0, 9, 1, b.ladder);  // ladder against the wall
    w.set(0, 10, 1, b.ladder);
    auto r = findPath(w, {0, 1, -3}, std::make_shared<GoalBlock>(0, 11, -2));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
}

TEST(ladder_descent) {
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.floor(0, b.stone);
    w.fill(-20, 1, 2, 20, 10, 2, b.stone);  // wall at z=2
    w.fill(-20, 10, -20, 20, 10, 20, b.stone);  // roof at y=10, hole above the ladder
    w.set(0, 10, 0, kAir);
    w.set(0, 10, 1, kAir);
    w.fill(0, 1, 1, 0, 9, 1, b.ladder);  // ladder against the wall
    w.set(0, 10, 1, b.ladder);
    auto r = findPath(w, {0, 11, -2}, std::make_shared<GoalBlock>(0, 1, -3));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
}

TEST(segment_when_goal_unloaded) {
    const Blocks& b = Blocks::get();
    TestWorld w(2);  // chunks -2..1 -> x in -32..31
    w.floor(0, b.stone);
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalXZ>(1000, 0));
    CHECK_MSG(r.type == PathResultType::SuccessSegment, describe(r));
    CHECK(r.path->dest().x > 20);
}

TEST(goal_semantics) {
    GoalGetToBlock g({5, 5, 5});
    CHECK(g.isInGoal(5, 6, 5));  // standing on it
    CHECK(g.isInGoal(4, 5, 5));
    CHECK(g.isInGoal(5, 4, 5));  // head in it
    CHECK(!g.isInGoal(3, 5, 5));
    GoalTwoBlocks t({0, 10, 0});
    CHECK(t.isInGoal(0, 9, 0));
    CHECK(!t.isInGoal(0, 8, 0));
    GoalNear n({0, 0, 0}, 3);
    CHECK(n.isInGoal(2, 2, 0));
    CHECK(!n.isInGoal(3, 3, 0));
    CHECK(GoalXZ::calculate(3, 4) > 0);
}

// Little-endian NBT writer, just enough to make a .mcstructure.
struct NbtWriter {
    std::vector<uint8_t> out;
    bool bigEndian = false;  // Java files
    void u8(uint8_t v) { out.push_back(v); }
    void num(uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) u8(static_cast<uint8_t>(v >> (8 * (bigEndian ? bytes - 1 - i : i))));
    }
    void i16(int16_t v) { num(static_cast<uint16_t>(v), 2); }
    void i32(int32_t v) { num(static_cast<uint32_t>(v), 4); }
    void i64(int64_t v) { num(static_cast<uint64_t>(v), 8); }
    void str(const std::string& s) {
        i16(static_cast<int16_t>(s.size()));
        out.insert(out.end(), s.begin(), s.end());
    }
    void named(uint8_t type, const std::string& name) { u8(type), str(name); }
    void end() { u8(0); }
};

TEST(mcstructure_loading) {
    // 2x1x2 structure: stone at (0,0,0), air at (0,0,1), structure_void at (1,0,0), dirt at (1,0,1)
    NbtWriter w;
    w.named(10, "");
    w.named(3, "format_version"), w.i32(1);
    w.named(9, "size"), w.u8(3), w.i32(3), w.i32(2), w.i32(1), w.i32(2);
    w.named(10, "structure");
    {
        w.named(9, "block_indices"), w.u8(9), w.i32(2);
        w.u8(3), w.i32(4), w.i32(0), w.i32(1), w.i32(2), w.i32(3);
        w.u8(3), w.i32(4), w.i32(-1), w.i32(-1), w.i32(-1), w.i32(-1);
        w.named(9, "entities"), w.u8(10), w.i32(0);
        w.named(10, "palette");
        w.named(10, "default");
        w.named(9, "block_palette"), w.u8(10), w.i32(4);
        for (const char* name : {"minecraft:stone", "minecraft:air", "minecraft:structure_void", "minecraft:dirt"}) {
            w.named(8, "name"), w.str(name);
            w.named(10, "states"), w.end();
            w.named(3, "version"), w.i32(18100737);
            w.end();
        }
        w.named(10, "block_position_data"), w.end();
        w.end();  // default
        w.end();  // palette
    }
    w.end();  // structure
    w.named(9, "structure_world_origin"), w.u8(3), w.i32(3), w.i32(0), w.i32(0), w.i32(0);
    w.end();  // root

    auto path = (std::filesystem::temp_directory_path() / "baritone_test.mcstructure").string();
    {
        std::ofstream f(path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(w.out.data()), static_cast<std::streamsize>(w.out.size()));
    }
    SchematicPtr s = loadMcStructure(path);
    std::filesystem::remove(path);
    CHECK(s->size() == (BlockPos{2, 1, 2}));
    auto at = [&](int x, int z) { return s->desired(x, 0, z, "minecraft:grass_block"); };
    CHECK(at(0, 0).kind == DesiredBlock::Kind::Block && at(0, 0).name == "minecraft:stone");
    CHECK(at(0, 1).kind == DesiredBlock::Kind::Air);
    CHECK(at(1, 0).kind == DesiredBlock::Kind::Any);
    CHECK(at(1, 1).name == "minecraft:dirt");
}

std::string writeTemp(const std::string& name, const std::vector<uint8_t>& bytes) {
    auto path = (std::filesystem::temp_directory_path() / name).string();
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return path;
}

TEST(inflate_gzip_and_zlib) {
    auto run = [](const uint8_t* p, std::size_t n) {
        auto out = decompressIfNeeded(std::vector<uint8_t>(p, p + n));
        return std::string(out.begin(), out.end());
    };
    CHECK(run(kGzipDynamic, sizeof kGzipDynamic) == kInflateText);
    std::string stored;
    for (int i = 0; i < 20; ++i) stored += "hello stored block ";
    CHECK(run(kGzipStored, sizeof kGzipStored) == stored);
    CHECK(run(kZlibFixed, sizeof kZlibFixed) == "abcabcabcabd");
    std::vector<uint8_t> plain{10, 0, 0, 0};  // not compressed: unchanged
    CHECK(decompressIfNeeded(plain) == plain);
}

TEST(sponge_schem_loading) {
    NbtWriter w;
    w.bigEndian = true;
    w.named(10, "Schematic");
    w.named(3, "Version"), w.i32(2);
    w.named(2, "Width"), w.i16(2);
    w.named(2, "Height"), w.i16(1);
    w.named(2, "Length"), w.i16(2);
    w.named(10, "Palette");
    w.named(3, "minecraft:stone"), w.i32(0);
    w.named(3, "minecraft:oak_stairs[facing=north,half=bottom,shape=inner_left,waterlogged=false]"), w.i32(1);
    w.named(3, "minecraft:air"), w.i32(2);
    w.named(3, "minecraft:cobweb"), w.i32(3);
    w.end();
    w.named(7, "BlockData"), w.i32(4), w.u8(0), w.u8(1), w.u8(2), w.u8(3);  // (y * L + z) * W + x
    w.end();
    auto path = writeTemp("baritone_test.schem", w.out);
    SchematicPtr s = loadSchematic(path);
    std::filesystem::remove(path);
    CHECK(s->size() == (BlockPos{2, 1, 2}));
    CHECK(s->desired(0, 0, 0, "").name == "minecraft:stone");
    CHECK(s->desired(1, 0, 0, "").name == "minecraft:oak_stairs");
    CHECK(s->desired(0, 0, 1, "").kind == DesiredBlock::Kind::Air);
    CHECK(s->desired(1, 0, 1, "").name == "minecraft:web");
    CHECK(std::ranges::any_of(s->warnings(), [](const std::string& note) { return note.contains("shape=inner_left"); }));
    CHECK(std::ranges::none_of(s->warnings(), [](const std::string& note) { return note.contains("waterlogged=false"); }));
}

TEST(litematic_loading) {
    // 30x1x1 region with a negative x size, 5 palette entries -> 3 bits, entries cross long boundaries
    const char* names[] = {"minecraft:air", "minecraft:stone", "minecraft:red_bed", "minecraft:dirt", "minecraft:spawner"};
    std::vector<int> values;
    for (int i = 0; i < 30; ++i) values.push_back((i * 7 + 3) % 5);
    std::vector<uint64_t> longs(2, 0);
    for (int i = 0; i < 30; ++i) {
        uint64_t bit = static_cast<uint64_t>(i) * 3;
        longs[bit >> 6] |= static_cast<uint64_t>(values[i]) << (bit & 63);
        if ((bit & 63) > 61) longs[(bit >> 6) + 1] |= static_cast<uint64_t>(values[i]) >> (64 - (bit & 63));
    }
    NbtWriter w;
    w.bigEndian = true;
    w.named(10, "");
    w.named(3, "Version"), w.i32(6);
    w.named(10, "Regions");
    w.named(10, "house");
    w.named(10, "Position"), w.named(3, "x"), w.i32(5), w.named(3, "y"), w.i32(0), w.named(3, "z"), w.i32(0), w.end();
    w.named(10, "Size"), w.named(3, "x"), w.i32(-30), w.named(3, "y"), w.i32(1), w.named(3, "z"), w.i32(1), w.end();
    w.named(9, "BlockStatePalette"), w.u8(10), w.i32(5);
    for (const char* n : names) {
        w.named(8, "Name"), w.str(n);
        if (std::string(n) == "minecraft:red_bed") w.named(10, "Properties"), w.named(8, "part"), w.str("head"), w.end();
        w.end();
    }
    w.named(12, "BlockStates"), w.i32(2), w.i64(static_cast<int64_t>(longs[0])), w.i64(static_cast<int64_t>(longs[1]));
    w.end();  // house
    w.end();  // Regions
    w.end();  // root
    auto path = writeTemp("baritone_test.litematic", w.out);
    SchematicPtr s = loadSchematic(path);
    std::filesystem::remove(path);
    CHECK(s->size() == (BlockPos{30, 1, 1}));
    CHECK(std::ranges::any_of(s->warnings(), [](const std::string& note) { return note.contains("minecraft:red_bed color="); }));
    const char* bedrock[] = {"", "minecraft:stone", "minecraft:bed", "minecraft:dirt", "minecraft:mob_spawner"};
    for (int x = 0; x < 30; ++x) {
        DesiredBlock d = s->desired(x, 0, 0, "");
        if (values[x] == 0) CHECK_MSG(d.kind == DesiredBlock::Kind::Air, std::format("x={}", x));
        else CHECK_MSG(d.name == bedrock[values[x]], std::format("x={} got {}", x, d.name));
        if (values[x] == 2) CHECK(isSecondaryPlacement(d));
    }
}

TEST(legacy_schematic_loading) {
    NbtWriter w;
    w.bigEndian = true;
    w.named(10, "Schematic");
    w.named(2, "Width"), w.i16(3);
    w.named(2, "Height"), w.i16(1);
    w.named(2, "Length"), w.i16(1);
    w.named(8, "Materials"), w.str("Alpha");
    w.named(7, "Blocks"), w.i32(3), w.u8(53), w.u8(35), w.u8(17);  // oak stairs, wool, log
    w.named(7, "Data"), w.i32(3), w.u8(7), w.u8(14), w.u8(4 | 2);   // north upside down, red, birch along x
    w.end();
    auto path = writeTemp("baritone_test.schematic", w.out);
    SchematicPtr s = loadSchematic(path);
    std::filesystem::remove(path);
    CHECK(s->size() == (BlockPos{3, 1, 1}));
    DesiredBlock stairs = s->desired(0, 0, 0, "");
    CHECK(stairs.name == "minecraft:oak_stairs");
    CHECK(requiredFacing(stairs) == Direction::North);
    CHECK(placementGivesOrientation(stairs, {Direction::West, true, Direction::North}));
    CHECK(s->desired(1, 0, 0, "").name == "minecraft:red_wool");
    DesiredBlock log = s->desired(2, 0, 0, "");
    CHECK(log.name == "minecraft:birch_log");
    CHECK(placementGivesOrientation(log, {Direction::West, false, Direction::North}));
}

TEST(orientation_rules) {
    DesiredBlock stairs = javaToBedrock("minecraft:oak_stairs[facing=north,half=top,shape=straight]");
    CHECK(stairs.name == "minecraft:oak_stairs");
    CHECK(requiredFacing(stairs) == Direction::North);
    CHECK(placementGivesOrientation(stairs, {Direction::West, true, Direction::North}));
    CHECK(!placementGivesOrientation(stairs, {Direction::West, false, Direction::North}));  // bottom half
    CHECK(!placementGivesOrientation(stairs, {Direction::Down, false, Direction::North}));
    CHECK(!placementGivesOrientation(stairs, {Direction::West, true, Direction::East}));

    DesiredBlock log = javaToBedrock("minecraft:oak_log[axis=x]");
    CHECK(placementGivesOrientation(log, {Direction::East, false, Direction::South}));
    CHECK(!placementGivesOrientation(log, {Direction::Down, false, Direction::South}));
    CHECK(!requiredFacing(log));

    DesiredBlock furnace = javaToBedrock("minecraft:furnace[facing=south,lit=false]");
    CHECK(requiredFacing(furnace) == Direction::North);  // faces the player, who looks north
    CHECK(placementGivesOrientation(furnace, {Direction::Down, false, Direction::North}));

    DesiredBlock slab = javaToBedrock("minecraft:stone_brick_slab[type=top]");
    CHECK(placementGivesOrientation(slab, {Direction::Up, true, Direction::North}));  // under a block
    CHECK(javaToBedrock("minecraft:oak_slab[type=double]").name == "minecraft:oak_double_slab");

    auto torch = javaToBedrock("minecraft:soul_wall_torch[facing=east]");
    CHECK(torch.name == "minecraft:soul_torch");
    CHECK(placementGivesOrientation(torch, {Direction::West, false, Direction::North}));
    CHECK(!placementGivesOrientation(torch, {Direction::East, false, Direction::North}));
    CHECK(placementGivesOrientation(rotateBlock(torch, 1), {Direction::North, false, Direction::North}));
    CHECK(placementGivesOrientation(javaToBedrock("minecraft:torch"), {Direction::Down, false, Direction::North}));

    BlockProps placed;
    placed.name = "minecraft:oak_stairs";
    placed.states = {{"weirdo_direction", "3"}, {"upside_down_bit", "1"}};
    CHECK(blockMatches(stairs, placed, false));
    placed.states[0].second = "0";
    CHECK(!blockMatches(stairs, placed, false));
    CHECK(blockMatches(stairs, placed, true));
    CHECK(horizontalFacing(0) == Direction::South && horizontalFacing(90) == Direction::West &&
          horizontalFacing(-90) == Direction::East && horizontalFacing(180) == Direction::North);
}

TEST(composite_and_map_art) {
    auto stone = DesiredBlock::block("minecraft:stone");
    CompositeSchematic c({5, 1, 1}, {{{0, 0, 0}, std::make_shared<FillSchematic>(BlockPos{2, 1, 1}, stone)},
                                     {{4, 0, 0}, std::make_shared<FillSchematic>(BlockPos{1, 1, 1}, DesiredBlock::air())}});
    CHECK(c.desired(1, 0, 0, "").kind == DesiredBlock::Kind::Block);
    CHECK(c.desired(2, 0, 0, "").kind == DesiredBlock::Kind::Any);
    CHECK(c.desired(4, 0, 0, "").kind == DesiredBlock::Kind::Air);
    MapArtSchematic art(std::make_shared<FillSchematic>(BlockPos{1, 3, 1}, stone));
    CHECK(art.desired(0, 2, 0, "").kind == DesiredBlock::Kind::Block);
    CHECK(art.desired(0, 1, 0, "").kind == DesiredBlock::Kind::Any);
}

TEST(selection_schematics) {
    WallsSchematic walls({3, 2, 3}, DesiredBlock::block("minecraft:stone"));
    CHECK(walls.desired(0, 1, 1, "").kind == DesiredBlock::Kind::Block);
    CHECK(walls.desired(1, 0, 1, "").kind == DesiredBlock::Kind::Any);
    ShellSchematic shell({3, 3, 3}, DesiredBlock::block("minecraft:stone"));
    CHECK(shell.desired(1, 0, 1, "").kind == DesiredBlock::Kind::Block);
    CHECK(shell.desired(1, 1, 1, "").kind == DesiredBlock::Kind::Any);
    ReplaceSchematic replace({1, 1, 1}, {"minecraft:dirt"}, DesiredBlock::block("minecraft:stone"));
    CHECK(replace.desired(0, 0, 0, "minecraft:dirt").kind == DesiredBlock::Kind::Block);
    CHECK(replace.desired(0, 0, 0, "minecraft:air").kind == DesiredBlock::Kind::Block);
    replace.reset();
    CHECK(replace.desired(0, 0, 0, "minecraft:sand").kind == DesiredBlock::Kind::Any);
    GoalAdjacent adj({5, 5, 5});
    CHECK(!adj.isInGoal(5, 5, 5));  // standing in the spot to fill
    CHECK(!adj.isInGoal(5, 4, 5));  // head in it
    CHECK(adj.isInGoal(4, 5, 5));
    CHECK(adj.isInGoal(5, 6, 5));  // on top, place below
}

TEST(builder_never_breaks_correct_blocks) {
    const Blocks& b = Blocks::get();
    TestWorld w(2);
    w.floor(0, b.stone);
    w.fill(3, 1, -2, 3, 2, 2, b.dirt);  // a dirt wall that is part of the build
    PlayerAbilities abilities;
    auto ctx = std::make_unique<CalculationContext>(w.snapshot(), abilities, true);
    auto sch = std::make_shared<FillSchematic>(BlockPos{1, 2, 5}, DesiredBlock::block("minecraft:dirt"));
    BlockPos origin{3, 1, -2};
    ctx->breakOverride = [sch, origin](int x, int y, int z, const BlockProps& cur) {
        int rx = x - origin.x, ry = y - origin.y, rz = z - origin.z;
        if (!sch->inBounds(rx, ry, rz)) return 1.0;
        DesiredBlock d = sch->desired(rx, ry, rz, cur.name);
        return d.kind == DesiredBlock::Kind::Block && d.name == cur.name ? costs::COST_INF : 1.0;
    };
    AStarPathFinder finder({0, 1, 0}, std::make_shared<GoalBlock>(6, 1, 0), std::move(ctx), Favoring{});
    auto r = finder.calculate(2000, 2000);
    CHECK_MSG(r.path, describe(r));
    for (const auto& m : r.path->movements()) CHECK_MSG(m.dest.x != 3 || std::abs(m.dest.z) > 2, describe(r));
}

// Fresh temporary directory for a cache, removed by the destructor.
struct TempDir {
    std::filesystem::path path;
    TempDir() {
        path = std::filesystem::temp_directory_path() / std::format("baritone_cache_test_{}", std::rand());
        std::filesystem::remove_all(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

StateId diamondOre() {
    static StateId id = [] {
        BlockProps p;
        p.name = "minecraft:diamond_ore";
        p.collides = p.fullCube = p.canPlaceAgainst = true;
        p.hardness = 3;
        p.bestTool = Tool::Pickaxe;
        p.requiresTool = true;
        return BlockRegistry::get().add(p);
    }();
    return id;
}

std::shared_ptr<CachedWorld> makeCache(const std::filesystem::path& dir) {
    const Blocks& b = Blocks::get();
    return std::make_shared<CachedWorld>(dir, -64, 384, std::array<StateId, 4>{kAir, b.water, b.lava, b.stone});
}

TEST(chunk_packer_queue_deduplicates_limits_and_keeps_latest_snapshot) {
    ChunkPackerQueue queue;
    queue.setLimit(2);
    auto a = std::make_shared<ChunkData>(0, 0, -64, 384);
    auto b = std::make_shared<ChunkData>(1, 0, -64, 384);
    auto updatedA = std::make_shared<ChunkData>(0, 0, -64, 384);
    CHECK(queue.push(a));
    CHECK(queue.push(b));
    CHECK(queue.push(updatedA));  // deduplicate even when full
    CHECK(queue.size() == 2);
    CHECK(!queue.push(std::make_shared<ChunkData>(2, 0, -64, 384)));
    CHECK(queue.take() == updatedA);
    CHECK(queue.take() == b);
    CHECK(!queue.take());
    queue.push(a);
    queue.push(b);
    queue.setLimit(1);
    CHECK(queue.size() == 1 && queue.take() == b);
    queue.setLimit(0);
    CHECK(!queue.push(a) && queue.size() == 0);
}

TEST(flight_cache_culling_preserves_files_and_unsaved_regions) {
    TempDir tmp;
    auto cache = makeCache(tmp.path);
    auto near = std::make_shared<CachedChunk>(0, 0, -64, 384);
    auto far = std::make_shared<CachedChunk>(64, 0, -64, 384);
    far->setType(0, 1, 0, PathingBlockType::Water);
    cache->put(near);
    cache->put(far);
    CHECK(cache->loadedRegions() == 2);
    cache->pruneOutside({0, 1, 0}, 32);
    CHECK(cache->loadedRegions() == 2);  // dirty regions stay in memory
    cache->saveNow();
    cache->pruneOutside({0, 1, 0}, 32);
    CHECK(cache->loadedRegions() == 1);
    CHECK(cache->chunk(64, 0)->type(0, 1, 0) == PathingBlockType::Water);
    // Force a write failure with a directory where the region file should be.
    std::filesystem::remove(tmp.path / "r.2.0.bbr");
    std::filesystem::create_directory(tmp.path / "r.2.0.bbr");
    auto changed = std::make_shared<CachedChunk>(*far);
    changed->setType(0, 1, 0, PathingBlockType::Avoid);
    cache->put(changed);
    cache->saveNow();
    cache->pruneOutside({0, 1, 0}, 32);
    CHECK(cache->loadedRegions() == 2);
    CHECK(cache->chunk(64, 0)->type(0, 1, 0) == PathingBlockType::Avoid);
}

TEST(cache_pack_and_disk_roundtrip) {
    const Blocks& b = Blocks::get();
    TempDir tmp;
    TestWorld w(1);
    w.floor(0, b.stone);
    w.set(3, 1, 4, b.water);
    w.set(4, 1, 4, b.flowingWater);
    w.set(5, 1, 4, b.lava);
    w.set(6, -20, 7, diamondOre());
    {
        auto cache = makeCache(tmp.path);
        for (int cx = -1; cx < 1; ++cx)
            for (int cz = -1; cz < 1; ++cz) cache->put(CachedChunk::pack(*w.snapshot()->chunk(cx, cz), -64, 384, 42));
        cache->saveNow();
    }
    auto cache = makeCache(tmp.path);  // reads the files back
    auto c = cache->chunk(0, 0);
    CHECK(c != nullptr);
    CHECK(cache->chunk(5, 5) == nullptr);
    CHECK(c->timestamp() == 42);
    CHECK(c->type(0, 0, 0) == PathingBlockType::Solid);
    CHECK(c->type(0, 1, 0) == PathingBlockType::Air);
    CHECK(c->type(3, 1, 4) == PathingBlockType::Water);
    CHECK(c->type(4, 1, 4) == PathingBlockType::Avoid);  // flowing water
    CHECK(c->type(5, 1, 4) == PathingBlockType::Avoid);
    CHECK(c->special().contains("minecraft:diamond_ore"));
    CHECK(c->special().at("minecraft:diamond_ore").front() == (BlockPos{6, -20, 7}));
    CHECK(cache->isCached(-1, -1));
}

TEST(path_through_cached_chunks) {
    const Blocks& b = Blocks::get();
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    TempDir tmp;
    auto cache = makeCache(tmp.path);
    {
        TestWorld far(3);  // x in -48..47, seen earlier
        far.floor(0, b.stone);
        far.fill(30, 1, -48, 30, 3, 40, b.stone);  // a wall with a gap at z > 40
        for (auto [cx, cz] : far.snapshot()->loadedChunks()) cache->put(CachedChunk::pack(*far.snapshot()->chunk(cx, cz), -64, 384, 0));
    }
    TestWorld w(1);  // only x in -16..15 is loaded now
    w.floor(0, b.stone);
    w.setCache(cache);
    auto r = findPath(w, {0, 1, 0}, std::make_shared<GoalBlock>(40, 1, 0), false, 4000);
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    bool goesAround = false;
    for (const auto& m : r.path->movements()) {
        if (m.dest.x == 30) goesAround |= m.dest.z > 40;
        if (m.dest.x >= 16) CHECK(!m.calculatedWhileLoaded);
    }
    CHECK_MSG(goesAround, describe(r));
}

TEST(search_world_uses_cache) {
    const Blocks& b = Blocks::get();
    TempDir tmp;
    auto cache = makeCache(tmp.path);
    {
        TestWorld far(4);
        far.floor(0, b.stone);
        far.set(50, 5, -40, diamondOre());
        far.set(2, 5, 2, diamondOre());  // also in the loaded area: the loaded scan finds it
        for (auto [cx, cz] : far.snapshot()->loadedChunks()) cache->put(CachedChunk::pack(*far.snapshot()->chunk(cx, cz), -64, 384, 0));
    }
    TestWorld w(1);
    w.floor(0, b.stone);
    w.set(2, 5, 2, diamondOre());
    w.setCache(cache);
    auto found = searchWorld(*w.snapshot(), BlockFilter({"diamond_ore"}), {0, 1, 0}, 10, 8);
    CHECK_MSG(found.size() == 2, std::format("{} found", found.size()));
    CHECK(found[0] == (BlockPos{2, 5, 2}));
    CHECK(found[1] == (BlockPos{50, 5, -40}));
}

TEST(search_world_cache_threshold_and_stale_positions) {
    SettingsGuard guard;
    TempDir tmp;
    auto cache = makeCache(tmp.path);
    TestWorld world(1);
    world.set(2, 1, 2, diamondOre());
    cache->put(CachedChunk::pack(*world.snapshot()->chunk(0, 0), -64, 384, 0));
    world.set(2, 1, 2, kAir);  // stale cached location: must be rejected
    world.set(3, 1, 3, diamondOre());  // discovered since last packing
    world.setCache(cache);
    Settings::get().extendCacheOnThreshold = false;
    CHECK(searchWorld(*world.snapshot(), BlockFilter({"diamond_ore"}), {0, 1, 0}, 10, 1).empty());
    Settings::get().extendCacheOnThreshold = true;
    auto found = searchWorld(*world.snapshot(), BlockFilter({"diamond_ore"}), {0, 1, 0}, 10, 1);
    CHECK(found == std::vector<BlockPos>({{3, 1, 3}}));
    CHECK(searchWorld(*world.snapshot(), BlockFilter({"diamond_ore"}), {0, 1, 0}, 0, 1).empty());
}

TEST(cached_mesh_exposes_surfaces_and_respects_loaded_chunks_and_budget) {
    TempDir tmp;
    auto cache = makeCache(tmp.path);
    auto chunk = std::make_shared<CachedChunk>(0, 0, -64, 384);
    chunk->setType(0, 1, 0, PathingBlockType::Solid);
    cache->put(chunk);
    TestWorld empty(0);
    CHECK(buildCachedMesh(*cache, *empty.snapshot(), {0, 1, 0}, 0).size() == 6);
    auto adjacent = std::make_shared<CachedChunk>(0, 0, -64, 384);
    adjacent->setType(0, 1, 0, PathingBlockType::Solid);
    adjacent->setType(1, 1, 0, PathingBlockType::Solid);
    cache->put(adjacent);
    CHECK(buildCachedMesh(*cache, *empty.snapshot(), {0, 1, 0}, 0).size() == 10);
    CHECK(buildCachedMesh(*cache, *empty.snapshot(), {0, 1, 0}, 0, 3).size() == 3);
    TestWorld loaded(1);
    CHECK(buildCachedMesh(*cache, *loaded.snapshot(), {0, 1, 0}, 0).empty());
    auto boundary = std::make_shared<CachedChunk>(0, 0, -64, 384);
    boundary->setType(15, 1, 0, PathingBlockType::Solid);
    auto neighbor = std::make_shared<CachedChunk>(1, 0, -64, 384);
    neighbor->setType(0, 1, 0, PathingBlockType::Solid);
    cache->put(boundary);
    cache->put(neighbor);
    CHECK(buildCachedMesh(*cache, *empty.snapshot(), {15, 1, 0}, 1).size() == 10);
}

TEST(elytra_physics) {
    using namespace elytra;
    // level glide: slowly loses height, keeps a steady forward speed
    FlightState s{{0, 200, 0}, {0, 0, 1}};
    for (int i = 0; i < 200; ++i) s = step(s, {0, 0}, false);
    CHECK(s.pos.y < 200 && s.pos.y > 150);
    CHECK(s.pos.z > 100);
    // diving speeds up, a firework pushes to ~1.6 blocks/tick
    FlightState dive{{0, 200, 0}, {0, 0, 1}};
    for (int i = 0; i < 40; ++i) dive = step(dive, {0, 60}, false);
    CHECK(std::sqrt(dive.vel.lengthSq()) > 1.0);
    FlightState boost{{0, 200, 0}, {0, 0, 0.5}};
    for (int i = 0; i < 30; ++i) boost = step(boost, {0, 0}, true);
    double v = std::sqrt(boost.vel.lengthSq());
    CHECK_MSG(v > 1.4 && v < 2.0, std::format("{}", v));
}

TEST(elytra_path_around_wall) {
    const Blocks& b = Blocks::get();
    TestWorld w(3);
    w.floor(0, b.stone);
    w.fill(10, 1, -48, 10, 60, 40, b.stone);  // a high wall with a gap at z > 40
    // This checks route/collision correctness, not a wall-clock performance SLA.
    // Leave headroom for sanitizer overhead and a running Minecraft client.
    const auto started = std::chrono::steady_clock::now();
    auto r = elytra::ElytraPathFinder(w.snapshot()).calculate({0, 20, 0}, {30, 20, 0}, 2.0, 10000);
    std::printf("      elytra wall: %d nodes, %.0f ms\n", r.nodes,
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
    CHECK_MSG(r.reachesGoal, std::format("{} nodes", r.nodes));
    bool around = std::ranges::any_of(r.path, [](const BlockPos& p) { return p.x == 10 && (p.z > 40 || p.y > 61); });
    CHECK(around);
    BlockStateInterface bsi(w.snapshot());
    for (const BlockPos& p : r.path) CHECK(!elytra::collides(bsi, Vec3d::center(p)));
    // a dive straight into the floor is predicted
    CHECK(!elytra::simulate(bsi, {{0, 5, 0}, {0, -1, 1}}, {0, 80}, 20, 0));
    CHECK(elytra::simulate(bsi, {{0, 30, 0}, {0, 0, 1}}, {0, 0}, 20, 0).has_value());
}

TEST(mine_filter_ore_families) {
    BlockFilter diamonds({"diamond_ore"});
    CHECK(diamonds.matchesName("minecraft:diamond_ore"));
    CHECK(diamonds.matchesName("minecraft:deepslate_diamond_ore"));
    CHECK(diamonds.dropNames().contains("minecraft:diamond"));
    BlockFilter item({"diamond"});  // the item name means its ores
    CHECK(item.matchesName("minecraft:deepslate_diamond_ore"));
    CHECK(!item.matchesName("minecraft:diamond"));
    BlockFilter redstone({"redstone_ore"});
    CHECK(redstone.matchesName("minecraft:lit_deepslate_redstone_ore"));
    BlockFilter gold({"gold"});
    CHECK(gold.matchesName("minecraft:deepslate_gold_ore"));
    BlockFilter goldOre({"gold_ore"});  // the block name: only that ore and its deepslate variant
    CHECK(!goldOre.matchesName("minecraft:nether_gold_ore"));
    CHECK(gold.matchesName("minecraft:gold_ore"));
    BlockFilter netherGold({"gold"});
    CHECK(netherGold.matchesName("minecraft:nether_gold_ore"));  // "gold" in the nether too
    BlockFilter quartz({"nether_quartz_ore"});                     // Java name
    CHECK(quartz.matchesName("minecraft:quartz_ore"));
    BlockFilter quartzItem({"quartz"});
    CHECK(quartzItem.matchesName("minecraft:quartz_ore"));
    BlockFilter debris({"netherite"});
    CHECK(debris.matchesName("minecraft:ancient_debris"));
    BlockFilter stone({"stone"});
    CHECK(stone.names().size() == 1 && stone.matchesName("minecraft:stone"));
}

TEST(mine_filter_wood_means_every_log) {
    // Bedrock has no "minecraft:wood" block any more: "#mine wood" used to find nothing and
    // branch mine at Y=-59 instead of cutting trees.
    BlockFilter wood({"wood"});
    CHECK(wood.matchesName("minecraft:oak_log"));
    CHECK(wood.matchesName("minecraft:spruce_log"));
    CHECK(wood.matchesName("minecraft:cherry_log"));
    CHECK(wood.matchesName("minecraft:pale_oak_log"));
    CHECK(wood.matchesName("minecraft:crimson_stem"));
    CHECK(wood.matchesName("minecraft:birch_wood"));
    CHECK(!wood.matchesName("minecraft:wood"));
    CHECK(!wood.matchesName("minecraft:stripped_oak_log"));
    CHECK(wood.dropNames().contains("minecraft:jungle_log"));
    CHECK_MSG(wood.toString() == "wood", wood.toString());
    CHECK(BlockFilter({"logs"}).matchesName("minecraft:dark_oak_log"));
    CHECK(BlockFilter({"leaves"}).matchesName("minecraft:mangrove_leaves"));
    CHECK(BlockFilter({"planks"}).matchesName("minecraft:bamboo_planks"));
    // states carry over to the whole family, specific names stay specific
    CHECK(BlockFilter({"log[pillar_axis=y]"}).toString() == "log[pillar_axis=y]");
    BlockFilter oak({"oak_log"});
    CHECK(oak.names().size() == 1 && oak.toString() == "minecraft:oak_log");
    CHECK(BlockFilter({"diamond"}).toString().contains("minecraft:deepslate_diamond_ore"));
    // "#mine 32 oak wood": one species, not "oak" + every log
    BlockFilter oakWood({"oak", "wood"});
    CHECK(oakWood.matchesName("minecraft:oak_log"));
    CHECK(!oakWood.matchesName("minecraft:spruce_log"));
    CHECK_MSG(oakWood.toString() == "oak", oakWood.toString());
    CHECK(BlockFilter({"Birch", "log"}).matchesName("minecraft:birch_log"));
    CHECK(BlockFilter({"crimson", "stem"}).matchesName("minecraft:crimson_stem"));
    BlockFilter two({"oak", "birch"});
    CHECK(two.matchesName("minecraft:oak_log") && two.matchesName("minecraft:birch_log"));
}

TEST(mine_surface_block_explores_instead_of_digging_down) {
    SettingsGuard guard;
    Settings::get().exploreForBlocks = true;
    Settings::get().legitMine = false;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {});
    bot.tick(world.snapshot());
    auto goalOf = [&](const char* block) {
        bot.mine().mine(0, BlockFilter({block}));
        auto command = bot.mine().onTick(false, true);
        std::string goal = command && command->goal ? command->goal->toString() : "none";
        bot.mine().onLostControl();
        return goal;
    };
    const std::string wood = goalOf("wood");
    CHECK_MSG(wood.starts_with("GoalRunAway"), wood);
    const std::string diamond = goalOf("diamond");
    CHECK_MSG(diamond.starts_with("GoalYLevel"), diamond);  // ores still go down to their level
}

TEST(mine_branch_goal_digs_down) {
    // creative (everything breaks at once), no ore known: down to the mining level, then tunnels
    const Blocks& b = Blocks::get();
    TestWorld w(6);
    w.fill(-96, -40, -96, 95, 0, 95, b.stone);
    auto creativePath = [&](BlockPos start, GoalPtr goal) {
        PlayerAbilities abilities;
        abilities.breakSpeed = [](const BlockProps& p) { return p.hardness < 0 || p.unbreakable ? 0.0 : 1.0; };
        AStarPathFinder finder(start, std::move(goal), std::make_unique<CalculationContext>(w.snapshot(), abilities, true),
                               Favoring{});
        return finder.calculate(2000, 2000);
    };
    // (a segment is enough: the bot recalculates from its end until it is at that level)
    auto down = creativePath({0, 1, 0}, std::make_shared<GoalYLevel>(-30));
    CHECK_MSG(down.path != nullptr && down.path->dest().y <= -10, describe(down));
    BlockPos branch{0, -30, 0};
    w.fill(0, -30, 0, 0, -29, 0, kAir);
    auto tunnel = creativePath(branch, std::make_shared<GoalRunAway>(1, -30, std::vector<BlockPos>{branch}, true));
    CHECK_MSG(tunnel.path != nullptr && tunnel.path->length() > 3, describe(tunnel));
    CHECK_MSG(tunnel.path->dest().y == -30, describe(tunnel));
}

TEST(sphere_and_cylinder_masks) {
    // Java SphereMask / CylinderMask
    auto sphere = sphereMask({5, 5, 5}, true);
    CHECK(sphere(2, 2, 2));
    CHECK(!sphere(0, 0, 0));
    auto hollowSphere = sphereMask({5, 5, 5}, false);
    CHECK(!hollowSphere(2, 2, 2));
    CHECK(hollowSphere(2, 0, 2));
    auto cylinder = cylinderMask({5, 3, 5}, true, 'y');
    CHECK(cylinder(2, 0, 2) && cylinder(2, 2, 2));
    CHECK(!cylinder(0, 1, 0));
    auto hollowCylinder = cylinderMask({5, 3, 5}, false, 'y');
    CHECK(!hollowCylinder(2, 1, 2));
    CHECK(hollowCylinder(1, 1, 2));
}

TEST(schematic_rotation_and_mirror) {
    // 2 wide (x) by 3 long (z), dirt in the corner (1, 0, 2)
    std::vector<int> indices(6, 0);
    indices[(1 * 1 + 0) * 3 + 2] = 1;
    auto base = std::make_shared<StaticSchematic>(BlockPos{2, 1, 3},
                                                  std::vector<DesiredBlock>{DesiredBlock::block("minecraft:stone"),
                                                                            DesiredBlock::block("minecraft:dirt")},
                                                  indices);
    RotatedSchematic rotated(base, 1);  // a quarter turn clockwise
    CHECK(rotated.size() == (BlockPos{3, 1, 2}));
    CHECK(rotated.desired(0, 0, 1, "").name == "minecraft:dirt");
    CHECK(rotated.desired(2, 0, 1, "").name == "minecraft:stone");
    RotatedSchematic back(std::make_shared<RotatedSchematic>(base, 1), 3);
    CHECK(back.desired(1, 0, 2, "").name == "minecraft:dirt");
    MirroredSchematic mirrored(base, 1);  // LEFT_RIGHT flips z
    CHECK(mirrored.desired(1, 0, 0, "").name == "minecraft:dirt");

    DesiredBlock stairs = DesiredBlock::block("minecraft:oak_stairs");
    stairs.states = {{"weirdo_direction", "0"}};  // east
    CHECK(rotateBlock(stairs, 1).states[0].second == "2");  // south
    CHECK(rotateBlock(stairs, 2).states[0].second == "1");  // west
    DesiredBlock log = DesiredBlock::block("minecraft:oak_log");
    log.states = {{"pillar_axis", "x"}};
    CHECK(rotateBlock(log, 1).states[0].second == "z");
    CHECK(rotateBlock(log, 2).states[0].second == "x");
    DesiredBlock furnace = DesiredBlock::block("minecraft:furnace");
    furnace.states = {{"minecraft:cardinal_direction", "north"}};
    CHECK(mirrorBlock(furnace, 1).states[0].second == "south");
    CHECK(mirrorBlock(furnace, 2).states[0].second == "north");
    DesiredBlock observer = DesiredBlock::block("minecraft:observer");
    observer.states = {{"facing_direction", "5"}};  // east
    CHECK(mirrorBlock(observer, 2).states[0].second == "4");  // west
    CHECK(rotateBlock(observer, 1).states[0].second == "3");  // south
}

TEST(path_static_cutoff) {
    // Java PathBase.staticCutoff: (length - min) * factor + min positions when the end isn't the goal
    std::vector<BlockPos> positions;
    std::vector<MovementSpec> movements;
    for (int i = 0; i < 100; ++i) {
        positions.push_back({i, 1, 0});
        if (i > 0) movements.push_back({MovementType::Traverse, {i - 1, 1, 0}, {i, 1, 0}, 4.633, true});
    }
    auto path = Path::fromParts(positions, movements, std::make_shared<GoalBlock>(500, 1, 0), 0);
    GoalBlock far(500, 1, 0), end(99, 1, 0);
    CHECK(path->staticCutoff(&far, 0.9, 30)->length() == 93);
    CHECK(path->staticCutoff(&end, 0.9, 30)->length() == 100);
    CHECK(path->staticCutoff(&far, 0.9, 200)->length() == 100);
    CHECK(path->staticCutoff(&far, 0.9, 30)->movements().size() == 92);
}

TEST(toolset_break_speed) {
    // Java ToolSet: the right tool, its tier, efficiency (level^2 + 1)
    const BlockProps& stone = BlockRegistry::get().props(Blocks::get().stone);
    HotbarStack hand;
    HotbarStack pickaxe{"minecraft:diamond_pickaxe", 1, false, Tool::Pickaxe, 4, 8.0f};
    HotbarStack fast = pickaxe;
    fast.efficiency = 5;
    double h = InventoryBehavior::breakSpeed(hand, stone);
    double p = InventoryBehavior::breakSpeed(pickaxe, stone);
    double f = InventoryBehavior::breakSpeed(fast, stone);
    CHECK(p > h * 20);
    CHECK(std::abs(f / p - 34.0 / 8.0) < 1e-9);
    CHECK(InventoryBehavior::materialCost(pickaxe) == 4);
    CHECK(InventoryBehavior::materialCost(HotbarStack{"minecraft:wooden_pickaxe", 1}) == 0);
    CHECK(InventoryBehavior::materialCost(HotbarStack{"minecraft:stick", 1}) == -1);
}

TEST(manual_tool_path_cost_and_snapshot) {
    SettingsGuard guard;
    test::TestPlayer player;
    player.inventory[1] = {"minecraft:diamond_pickaxe", 1, false, Tool::Pickaxe, 4, 8.0f};
    InventoryBehavior inventory(player);
    const auto& stone = BlockRegistry::get().props(Blocks::get().stone);
    Settings::get().autoTool = false;
    auto manual = inventory.abilities();
    Settings::get().autoTool = true;
    auto automatic = inventory.abilities();
    CHECK(automatic.breakSpeed(stone) > manual.breakSpeed(stone) * 20);
    // A calculation keeps the original held item even after the real player switches.
    player.selected = 1;
    CHECK(manual.breakSpeed(stone) == InventoryBehavior::breakSpeed({}, stone));
    Settings::get().autoTool = false;
    CHECK(inventory.abilities().breakSpeed(stone) == automatic.breakSpeed(stone));
}

TEST(inventory_retrieves_enchanted_tool_and_preserves_worn_tool) {
    SettingsGuard guard;
    Settings::get().allowInventory = true;
    Settings::get().allowWaterBucketFall = false;
    Settings::get().itemSaver = true;
    test::TestPlayer player;
    player.inventory[0] = {"minecraft:iron_pickaxe", 1, false, Tool::Pickaxe, 3, 6.0f};
    player.inventory[9] = {"minecraft:wooden_pickaxe", 1, false, Tool::Pickaxe, 1, 2.0f};
    player.inventory[9].efficiency = 5;
    player.inventory[10] = {"minecraft:netherite_pickaxe", 1, false, Tool::Pickaxe, 5, 9.0f};
    player.inventory[10].efficiency = 5;
    player.inventory[10].maxDamage = 2031;
    player.inventory[10].damage = 2030;
    InventoryBehavior inventory(player);
    inventory.setStationaryCheck([] { return true; });
    inventory.tick();
    CHECK(player.lastSwap == std::make_optional(std::pair{9, 0}));
    CHECK(player.inventory[10].damage == 2030);
}

TEST(depth_strider_water_cost) {
    TestWorld world(1);
    test::TestPlayer player;
    InventoryBehavior inventory(player);
    double previous = costs::WALK_ONE_IN_WATER_COST;
    for (int level = 0; level <= 3; ++level) {
        player.equipment[3].depthStrider = level;
        CalculationContext context(world.snapshot(), inventory.abilities(), true);
        CHECK(context.waterWalkSpeed <= previous);
        CHECK(context.waterWalkSpeed >= costs::WALK_ONE_BLOCK_COST);
        previous = context.waterWalkSpeed;
    }
    CHECK(std::abs(previous - costs::WALK_ONE_BLOCK_COST) < 1e-9);
}

TEST(block_state_selectors_scan_only_matching_states) {
    TestWorld world(1);
    BlockProps log;
    log.name = "minecraft:oak_log";
    log.states = {{"pillar_axis", "y"}};
    auto y = BlockRegistry::get().add(log);
    log.states = {{"pillar_axis", "x"}};
    auto x = BlockRegistry::get().add(log);
    world.set(1, 1, 0, y);
    world.set(2, 1, 0, x);
    auto found = scanLoadedChunks(*world.snapshot(), BlockFilter({"oak_log[pillar_axis=y]"}), {0, 1, 0}, 10, 1);
    CHECK(found == std::vector<BlockPos>({{1, 1, 0}}));
    CHECK(scanLoadedChunks(*world.snapshot(), BlockFilter({"oak_log"}), {0, 1, 0}, 10, 1).size() == 2);
    CHECK(scanLoadedChunks(*world.snapshot(), BlockFilter({"oak_log[pillar_axis=z]"}), {0, 1, 0}, 10, 1).empty());
    CHECK(BlockSelector::parse("oak_door[open_bit=true]").states.front().second == "1");
    for (const std::string input : {"", "oak_log[", "oak_log[axis]", "oak_log[axis=]", "oak_log[axis=x,axis=y]", "oak_log[axis=x,]"}) {
        bool rejected = false;
        try { BlockSelector::parse(input); } catch (const std::invalid_argument&) { rejected = true; }
        CHECK_MSG(rejected, input);
    }
}

TEST(replace_state_mask_survives_breaking_and_resets_through_wrappers) {
    auto replace = std::make_shared<ReplaceSchematic>(BlockPos{1, 1, 1},
        std::unordered_set<std::string>{"oak_log[pillar_axis=y]"}, DesiredBlock::block("minecraft:stone"));
    auto mirrored = std::make_shared<MirroredSchematic>(replace, 1);
    auto rotated = std::make_shared<RotatedSchematic>(mirrored, 1);
    auto masked = std::make_shared<MaskSchematic>(rotated, [](int, int, int) { return true; });
    CompositeSchematic composite({1, 1, 1}, {{{0, 0, 0}, masked}});
    BlockProps current;
    current.name = "minecraft:oak_log";
    current.states = {{"pillar_axis", "y"}};
    CHECK(composite.desired(0, 0, 0, current).name == "minecraft:stone");
    current.name = "minecraft:air";
    current.states.clear();
    CHECK(composite.desired(0, 0, 0, current).name == "minecraft:stone");
    composite.reset();
    CHECK(composite.desired(0, 0, 0, current).kind == DesiredBlock::Kind::Any);
    composite.reset();
    current.name = "minecraft:oak_log";
    current.states = {{"pillar_axis", "x"}};
    CHECK(composite.desired(0, 0, 0, current).kind == DesiredBlock::Kind::Any);
}

TEST(settings_profiles_missing_file_preserves_current_values) {
    SettingsGuard guard;
    TempDir tmp;
    std::filesystem::create_directories(tmp.path);
    auto file = tmp.path / "settings.txt";
    Settings::get().allowBreak = false;
    CHECK(saveSettings(file.string()));
    Settings::get().allowBreak = true;
    CHECK(loadSettings(file.string(), true) >= 1);
    CHECK(!Settings::get().allowBreak);
    std::filesystem::remove(file);
    CHECK(loadSettings(file.string(), true) == -1);
    CHECK(!Settings::get().allowBreak);
    const auto* color = findSetting("colorCurrentPath");
    const auto old = settingValueToString(color->ptr);
    bool rejected = false;
    try { parseSettingValue(*color, "99999999999999999,0,0"); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
    CHECK(settingValueToString(color->ptr) == old);
}

TEST(click_selection_goal_above_drag_miss_and_cancel) {
    ClickSelection click;
    BlockPos a{1, 2, 3}, b{4, 5, 6};
    click.start();
    CHECK(!click.event(1, true, a));
    auto goal = click.event(1, false, a);
    CHECK(goal && goal->kind == ClickSelection::Result::Goal && goal->first == a);
    CHECK(!click.active());
    click.start();
    click.event(2, true, a);
    goal = click.event(2, false, a);
    CHECK(goal && goal->kind == ClickSelection::Result::Goal && goal->first == a.above());
    click.start();
    click.event(1, true, a);
    CHECK(click.dragStart() == a);
    auto box = click.event(1, false, b);
    CHECK(box && box->kind == ClickSelection::Result::Box && box->first == a && box->second == b);
    click.start();
    click.event(1, true, a);
    auto miss = click.event(1, false, std::nullopt);
    CHECK(miss && miss->kind == ClickSelection::Result::Miss && !click.active());
    click.start();
    click.event(1, true, a);
    click.cancel();
    CHECK(!click.event(1, false, b));
    CHECK(!click.active() && !click.dragStart());
}

TEST(disconnect_only_once_on_arrival_when_enabled) {
    SettingsGuard guard;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    for (bool enabled : {false, true}) {
        Settings::get().disconnectOnArrival = enabled;
        test::TestPlayer player;
        Baritone bot(player, [](const std::string&, bool) {});
        bot.customGoal().setGoalAndPath(std::make_shared<GoalBlock>(0, 1, 0));
        for (int tick = 0; tick < 10; ++tick) bot.tick(world.snapshot());
        CHECK(player.disconnectRequests == (enabled ? 1 : 0));
    }
}

TEST(navigation_waits_for_the_player_to_settle_inside_the_goal) {
    SettingsGuard guard;
    Settings::get().disconnectOnArrival = true;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {});
    auto& process = bot.customGoal();
    bot.tick(world.snapshot());
    process.setGoalAndPath(std::make_shared<GoalBlock>(0, 1, 0));
    process.onTick(false, true);
    player.motion = {-0.15, -0.12, 0};
    process.onTick(false, true);
    CHECK(process.isActive() && player.disconnectRequests == 0);
    player.feet.x = -0.1;
    CHECK(process.onTick(false, true)->type == PathingCommandType::SetGoalAndPath);
    player.feet.x = 0.5;
    player.motion = {};
    for (int i = 0; i < 2; ++i) {
        process.onTick(false, true);
        CHECK(process.isActive() && player.disconnectRequests == 0);
    }
    process.onTick(false, true);
    CHECK(!process.isActive() && player.disconnectRequests == 1);
}

TEST(elytra_allocator_modes_keep_the_same_obstacle_avoiding_path) {
    TestWorld world(1);
    world.fill(0, 0, -5, 0, 12, 5, Blocks::get().stone);
    std::vector<BlockPos> previous;
    for (bool custom : {false, true}) {
        elytra::ElytraPathFinder::Options options;
        options.customAllocator = custom;
        options.clearance = 1;
        elytra::FlightPathResult result;
        {
            elytra::ElytraPathFinder finder(world.snapshot(), options);
            result = finder.calculate({-10, 5, 0}, {10, 5, 0}, 1, 2000);
        }
        CHECK(result.reachesGoal && !result.path.empty());
        if (!previous.empty()) CHECK(previous == result.path);
        previous = result.path;
    }
}

TEST(elytra_collision_debug_records_the_tested_sweep) {
    TestWorld world(1);
    world.fill(0, 1, 2, 0, 6, 2, Blocks::get().stone);
    BlockStateInterface bsi(world.snapshot());
    std::vector<elytra::CollisionSample> samples;
    auto flight = elytra::simulate(bsi, {{0.5, 4, 0.5}, {0, 0, 10}}, {0, 0}, 1, 0, &samples);
    CHECK(!flight);
    CHECK(!samples.empty());
    CHECK(samples.back().collided);
    CHECK(samples.back().position.z < 2.5);
}

TEST(schematic_workspace_preview_is_bounded_and_uses_live_states) {
    const auto& blocks = Blocks::get();
    TestWorld world(1);
    world.set(0, 1, 0, blocks.stone); // correct: hidden
    world.set(2, 1, 0, blocks.dirt);  // wrong: red
    world.set(3, 1, 0, blocks.stone); // clear: orange
    auto source = std::make_shared<StaticSchematic>(BlockPos{5, 1, 1},
        std::vector{DesiredBlock::block("minecraft:stone"), DesiredBlock::air(), DesiredBlock::any()},
        std::vector{0, 0, 0, 1, 2});
    SchematicWorkspace work;
    work.load("test", source, {0, 1, 0});
    using D = SchematicWorkspace::Difference;
    auto preview = work.preview(*world.snapshot(), {0, 1, 0});
    CHECK(preview.size() == 3);
    CHECK(preview[0].pos == (BlockPos{1, 1, 0}) && preview[0].difference == D::Missing);
    CHECK(preview[1].difference == D::Wrong);
    CHECK(preview[2].difference == D::Remove);
    CHECK(preview[0].material.empty());
    const auto textured = work.preview(*world.snapshot(), {0, 1, 0}, 16, 2048, true);
    CHECK(textured.size() == 3);
    CHECK(textured[0].material == "minecraft:stone" && textured[1].material == "minecraft:stone" && textured[2].material.empty());
    CHECK(work.preview(*world.snapshot(), {0, 1, 0}, 16, 1).size() == 1);
    CHECK(work.preview(*world.snapshot(), {1000, 1, 0}).empty());
    work.move({15, 1, 0});
    preview = work.preview(*world.snapshot(), {15, 1, 0});
    CHECK(preview.size() == 4 && preview[1].difference == D::Unloaded);
    work.setPreview(false);
    CHECK(work.preview(*world.snapshot(), {15, 1, 0}).empty());
}

TEST(schematic_workspace_transforms_materials_layers_and_build_share_placement) {
    SettingsGuard settings;
    auto log = DesiredBlock::block("minecraft:oak_log");
    log.states = {{"pillar_axis", "x"}};
    auto source = std::make_shared<StaticSchematic>(BlockPos{2, 2, 1},
        std::vector{log, DesiredBlock::air(), DesiredBlock::any()}, std::vector{0, 1, 2, 0});
    SchematicWorkspace work;
    work.load("logs", source, {5, 2, 7});
    work.rotate(1);
    work.mirror(2);
    CHECK(work.schematic()->size() == (BlockPos{1, 2, 2}));
    auto material = work.materials();
    CHECK(material.blocks["minecraft:oak_log"] == 2 && material.air == 1 && material.ignored == 1);
    work.layer(std::pair{1, 1});
    material = work.materials();
    CHECK(material.blocks["minecraft:oak_log"] == 1 && material.ignored == 2);
    // Global file transforms must not transform the already previewed placement again.
    Settings::get().buildSchematicRotation = "CLOCKWISE_90";
    Settings::get().schematicOrientationX = true;
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {});
    bot.builder().build(work.name(), work.schematic(), work.origin(), false, false);
    CHECK(bot.builder().bounds() == std::optional(work.bounds()));
    work.layer(std::nullopt);
    CHECK(work.materials().blocks["minecraft:oak_log"] == 2);
    bool rejected = false;
    try { work.layer(std::pair{2, 2}); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected && !work.layers());
    work.clear();
    CHECK(!work.loaded() && !work.schematic());
}

TEST(schematic_invalid_dimensions_and_indices_are_rejected) {
    auto invalid = [](auto make) {
        bool rejected = false;
        try { make(); } catch (const std::exception&) { rejected = true; }
        CHECK(rejected);
    };
    invalid([] { schematicVolume({INT32_MAX, INT32_MAX, INT32_MAX}); });
    invalid([] { schematicVolume({0, 1, 1}); });
    invalid([] { StaticSchematic s({1, 1, 1}, {DesiredBlock::air()}, {99}); });
    invalid([] { StaticSchematic s({2, 1, 1}, {DesiredBlock::air()}, {0}); });
    SchematicWorkspace work;
    work.load("old", std::make_shared<FillSchematic>(BlockPos{2, 1, 1}, DesiredBlock::air()), {0, 0, 0});
    invalid([&] { work.load("bad", nullptr, {}); });
    CHECK(work.name() == "old");
    invalid([&] { work.move({INT32_MAX, 0, 0}); });
    CHECK(work.origin() == (BlockPos{}));
}

TEST(command_arguments_support_quoted_schematic_names_and_windows_paths) {
    CHECK(commandArguments("schematic load \"castle big.schem\" ~1 ~ ~-2") ==
        (std::vector<std::string>{"schematic", "load", "castle big.schem", "~1", "~", "~-2"}));
    CHECK(commandArguments("build \"C:\\My Builds\\house.schem\"")[1] == "C:\\My Builds\\house.schem");
    CHECK(commandArguments("find oak_log[pillar_axis=\"x\"]")[1] == "oak_log[pillar_axis=\"x\"]");
    bool rejected = false;
    try { commandArguments("build \"missing end"); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
    CHECK(commandArguments("build \"not finished", true)[1] == "not finished");
}

TEST(nbt_invalid_collection_lengths_are_rejected_before_allocation) {
    for (uint8_t type : {uint8_t{7}, uint8_t{9}, uint8_t{11}, uint8_t{12}}) {
        for (int32_t count : {-1, INT32_MAX}) {
            NbtWriter w;
            w.named(10, ""); w.named(type, "bad");
            if (type == 9) w.u8(10);
            w.i32(count); w.end();
            bool rejected = false;
            try { nbt::parse(w.out, true); } catch (const std::runtime_error&) { rejected = true; }
            CHECK(rejected);
        }
    }
}

TEST(sponge_v3_nested_palette_and_invalid_indices) {
    auto make = [](uint8_t index) {
        NbtWriter w; w.bigEndian = true;
        w.named(10, ""); w.named(10, "Schematic");
        w.named(3, "Version"); w.i32(3);
        w.named(2, "Width"); w.i16(1); w.named(2, "Height"); w.i16(1); w.named(2, "Length"); w.i16(1);
        w.named(10, "Blocks"); w.named(10, "Palette"); w.named(3, "minecraft:stone"); w.i32(0); w.end();
        w.named(7, "Data"); w.i32(1); w.u8(index); w.end(); w.end(); w.end();
        return w.out;
    };
    auto path = writeTemp("baritone_v3.schem", make(0));
    CHECK(loadSchematic(path)->desired(0, 0, 0, "").name == "minecraft:stone");
    writeTemp("baritone_v3.schem", make(2));
    bool rejected = false;
    try { loadSchematic(path); } catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected);
    std::filesystem::remove(path);
}

StateId auditCrop(bool mature) {
    BlockProps p;
    p.name = "minecraft:wheat";
    p.collides = false; p.pathfindable = true; p.replaceable = true;
    p.growth = mature ? 7 : 1; p.matureGrowth = 7;
    return BlockRegistry::get().add(p);
}

TEST(farm_initial_scan_with_periodic_rescans_disabled) {
    SettingsGuard settings;
    Settings::get().mineGoalUpdateInterval = 0;
    TestWorld world(1); world.set(2, 1, 0, auditCrop(true));
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {});
    bot.tick(world.snapshot()); bot.farm().farm(10, {});
    bool found = false;
    for (int i = 0; i < 100 && !found; ++i) {
        bot.controls() = {};
        bot.farm().onTick(false, true);
        found = bot.controls().target.rotation.has_value();
        if (!found) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(found);
}

TEST(builder_respects_disabled_breaking_for_nearby_wrong_blocks) {
    SettingsGuard settings;
    Settings::get().allowBreak = false; Settings::get().allowBreakAnyway.clear();
    TestWorld world(1); world.floor(0, Blocks::get().stone); world.set(2, 1, 0, Blocks::get().dirt);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    auto schematic = std::make_shared<FillSchematic>(BlockPos{1, 1, 1}, DesiredBlock::air());
    bot.builder().build("clear", schematic, {2, 1, 0});
    for (int i = 0; i < 3; ++i) {
        bot.controls() = {};
        bot.builder().onTick(false, true);
        if (bot.controls().target.rotation) player.facing = *bot.controls().target.rotation;
        CHECK(!bot.controls().input(Input::ClickLeft));
    }
}

TEST(builder_large_completed_scan_yields_before_completion) {
    struct CountingAir : Schematic {
        mutable std::size_t calls = 0;
        BlockPos size() const override { return {64, 64, 64}; }
        DesiredBlock desired(int, int, int, const BlockProps&) const override { ++calls; return DesiredBlock::air(); }
    };
    SettingsGuard settings;
    Settings::get().buildInLayers = false;
    TestWorld world(4);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    auto source = std::make_shared<CountingAir>();
    bot.builder().build("large already-complete build", source, {0, 1, 0});
    bot.builder().onTick(false, true);
    CHECK(source->calls <= 8192);
    CHECK(bot.builder().isActive());
    for (int i = 0; i < 1024 && bot.builder().isActive(); ++i) bot.builder().onTick(false, true);
    CHECK(!bot.builder().isActive());
}

TEST(builder_direct_placement_respects_disabled_fluid_replacement) {
    SettingsGuard settings;
    Settings::get().allowPlace = true;
    Settings::get().allowPlaceInFluidsSource = false;
    Settings::get().okIfWater = false;
    TestWorld world(1); world.floor(0, Blocks::get().stone); world.set(2, 1, 0, Blocks::get().water);
    test::TestPlayer player;
    player.inventory[0].name = "minecraft:stone";
    player.inventory[0].count = 32;
    player.inventory[0].isBlock = true;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.builder().build("fluid replacement disabled", std::make_shared<FillSchematic>(BlockPos{1, 1, 1}, DesiredBlock::block("minecraft:stone")), {2, 1, 0});
    for (int i = 0; i < 5; ++i) {
        bot.controls() = {};
        bot.builder().onTick(false, true);
        if (bot.controls().target.rotation) player.facing = *bot.controls().target.rotation;
        CHECK(!bot.controls().input(Input::ClickRight));
    }
}

TEST(builder_keeps_the_source_until_the_replacement_is_available) {
    SettingsGuard guard;
    auto& settings = Settings::get();
    settings.allowBreak = true;
    settings.allowPlace = true;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    const BlockPos target{2, 1, 0};
    world.set(target.x, target.y, target.z, Blocks::get().stone);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {});
    bot.tick(world.snapshot());
    bot.builder().build("replacement", std::make_shared<ReplaceSchematic>(BlockPos{1, 1, 1},
        std::unordered_set<std::string>{"minecraft:stone"}, DesiredBlock::block("minecraft:dirt")), target);
    auto command = bot.builder().onTick(false, true);
    CHECK(command && !command->goal && bot.builder().isPaused());
    CHECK(!bot.controls().input(Input::ClickLeft));
    CHECK(bot.builder().missingMaterials().contains("minecraft:dirt"));
    bot.builder().customizeContext(*bot.liveContext());
    CHECK(bot.liveContext()->breakCostMultiplierAt(target.x, target.y, target.z, BlockRegistry::get().props(Blocks::get().stone)) >= costs::COST_INF);

    player.inventory[0].name = "minecraft:dirt";
    player.inventory[0].count = 1;
    player.inventory[0].isBlock = true;
    bot.builder().resume();
    bool breaking = false;
    for (int i = 0; i < 5; ++i) {
        bot.controls() = {};
        bot.builder().onTick(false, true);
        if (bot.controls().target.rotation) player.facing = *bot.controls().target.rotation;
        breaking |= bot.controls().input(Input::ClickLeft);
    }
    CHECK(breaking);
}

TEST(paired_schematic_states_survive_import_and_count_one_item) {
    auto upper = javaToBedrock("minecraft:sunflower[half=upper]");
    auto lower = javaToBedrock("minecraft:sunflower[half=lower]");
    StaticSchematic pair({1, 2, 1}, {lower, upper}, {0, 1});
    CHECK(pair.materialCounts().blocks.at("minecraft:sunflower") == 1);
    CHECK(pair.materialCounts(1, 1).blocks.empty());
    BlockProps native;
    native.name = lower.name;
    native.states = {{"upper_block_bit", "false"}};
    CHECK(blockMatches(lower, native, false));
    CHECK(!blockMatches(upper, native, true));
    const auto door = javaToBedrock("minecraft:oak_door[half=upper,facing=east,hinge=right,open=true]");
    CHECK(door.name == "minecraft:wooden_door" && isSecondaryPlacement(door));
    const auto bed = rotateBlock(javaToBedrock("minecraft:red_bed[part=head,facing=east]"), 1);
    native.name = bed.name;
    native.states = {{"head_piece_bit", "true"}, {"direction", "0"}};
    CHECK(isSecondaryPlacement(bed) && blockMatches(bed, native, false));
    native.states[0].second = "0";
    CHECK(!blockMatches(bed, native, false));
}

TEST(builder_places_a_tall_plant_only_when_both_cells_can_be_modified) {
    SettingsGuard guard;
    Settings::get().allowPlace = true;
    Settings::get().buildInLayers = false;
    TestWorld world(1);
    world.floor(0, Blocks::get().grass);
    test::TestPlayer player;
    player.inventory[0] = {"minecraft:sunflower", 8, true};
    Baritone bot(player, [](const std::string&, bool) {});
    bot.tick(world.snapshot());
    const auto base = javaToBedrock("minecraft:sunflower[half=lower]");
    const auto top = javaToBedrock("minecraft:sunflower[half=upper]");
    const BlockPos origin{2, 1, 0};
    const auto source = std::make_shared<StaticSchematic>(BlockPos{1, 2, 1}, std::vector{base, top}, std::vector{0, 1});
    auto clicks = [&](SchematicPtr schematic) {
        bot.builder().build("paired plant", std::move(schematic), origin, false, false);
        for (int tick = 0; tick < 8; ++tick) {
            bot.controls() = {};
            bot.builder().onTick(false, true);
            CHECK(!bot.controls().input(Input::ClickLeft));
            if (bot.controls().target.rotation) player.facing = *bot.controls().target.rotation;
            if (bot.controls().input(Input::ClickRight)) return true;
        }
        return false;
    };
    CHECK(!clicks(std::make_shared<FillSchematic>(BlockPos{1, 1, 1}, base)));
    auto policy = std::make_shared<ProtectionPolicy>();
    policy->add({"above plant", {origin.above(), origin.above()}, ProtectionPolicy::NoModify});
    world.snapshot()->setProtection(policy);
    bot.tick(world.snapshot());
    CHECK(!clicks(source));
    world.snapshot()->setProtection({});
    bot.tick(world.snapshot());
    CHECK(clicks(source));
}

TEST(builder_incremental_layers_and_repeats_complete_with_a_shared_tick_budget) {
    struct CountingAny : Schematic {
        mutable std::size_t calls = 0;
        BlockPos size() const override { return {32, 4, 32}; }
        DesiredBlock desired(int, int, int, const BlockProps&) const override { ++calls; return DesiredBlock::any(); }
    };
    SettingsGuard settings;
    auto& s = Settings::get();
    s.buildInLayers = true; s.layerHeight = 1; s.startAtLayer = 0;
    s.buildRepeat = {0, 4, 0}; s.buildRepeatCount = 3;
    TestWorld world(2);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    auto source = std::make_shared<CountingAny>();
    bot.builder().build("layered repeats", source, {0, 1, 0});
    bot.builder().onTick(false, true);
    CHECK(bot.builder().isActive());
    CHECK(source->calls <= 8192);
    for (int i = 0; i < 256 && bot.builder().isActive(); ++i) bot.builder().onTick(false, true);
    CHECK(!bot.builder().isActive());
    CHECK(source->calls >= 3 * 32 * 4 * 32);
}

TEST(follow_pickup_filters_range_and_walks_into_items) {
    SettingsGuard settings;
    Settings::get().followTargetMaxDistance = 10;
    TestWorld world(1);
    test::TestPlayer player;
    EntityInfo item; item.isItem = true; item.itemName = "minecraft:diamond"; item.position = {5.5, 1, 0.5};
    EntityInfo far = item; far.position = {50.5, 1, 0.5};
    EntityInfo other = item; other.itemName = "minecraft:dirt"; other.position = {3.5, 1, 0.5};
    player.nearby = {item, far, other};
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.follow().pickup([](const std::string& name) { return name == "minecraft:diamond"; }, "diamonds");
    CHECK(bot.follow().isActive());
    auto command = bot.follow().onTick(false, true);
    CHECK(command && command->goal && command->goal->isInGoal(5, 1, 0));
    CHECK(!command->goal->isInGoal(3, 1, 0) && !command->goal->isInGoal(50, 1, 0));
    bot.cancelEverything(); CHECK(!bot.follow().isActive());
}

TEST(completed_positions_compact_sections_preserve_negative_coordinates) {
    CompletedPositions done;
    for (int x = -16; x < 0; ++x) for (int y = -16; y < 0; ++y) for (int z = -16; z < 0; ++z) done.insert({x, y, z});
    CHECK(done.sectionCount() == 1 && done.contains({-1, -1, -1}));
    CHECK(!done.contains({0, -1, -1}) && !done.contains({-1, 0, -1}));
    done.erase({-1, -1, -1}); CHECK(!done.contains({-1, -1, -1}));
    CHECK(done.contains({-2, -1, -1}));
    done.clear(); CHECK(done.sectionCount() == 0);
}

TEST(builder_place_override_cannot_bypass_permission_or_fluid_flags) {
    SettingsGuard settings;
    TestWorld world(1);
    Settings::get().allowPlace = false;
    CalculationContext disabled(world.snapshot(), {}, true);
    disabled.placeCostOverride = [](int, int, int, const BlockProps&) { return 0.0; };
    CHECK(disabled.costOfPlacingAt(1, 1, 1, BlockRegistry::get().props(kAir)) >= costs::COST_INF);
    Settings::get().allowPlace = true; Settings::get().allowPlaceInFluidsSource = false;
    CalculationContext dry(world.snapshot(), {}, true);
    dry.placeCostOverride = disabled.placeCostOverride;
    CHECK(dry.costOfPlacingAt(1, 1, 1, BlockRegistry::get().props(Blocks::get().water)) >= costs::COST_INF);
}

TEST(mine_permission_restriction_preserves_states_and_ore_allowlist) {
    BlockFilter filter({"oak_log[pillar_axis=x]", "diamond"});
    auto restricted = filter.restrictedTo({"minecraft:oak_log", "minecraft:diamond_ore"});
    BlockProps log; log.name = "minecraft:oak_log"; log.states = {{"pillar_axis", "x"}};
    CHECK(restricted.matches(log));
    log.states[0].second = "y"; CHECK(!restricted.matches(log));
    CHECK(restricted.matchesName("minecraft:diamond_ore"));
    CHECK(!restricted.matchesName("minecraft:deepslate_diamond_ore"));
}

TEST(explore_sparse_allowlist_targets_distant_chunks_without_ring_enumeration) {
    SettingsGuard settings;
    Settings::get().worldExploringChunkOffset = 0;
    TestWorld world(1);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.explore().setFilter({WorldSnapshot::key(12000, -12000)}, true);
    bot.explore().explore(0, 0);
    auto start = std::chrono::steady_clock::now();
    auto command = bot.explore().onTick(false, true);
    auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    CHECK(command && command->goal && command->goal->isInGoal(12000 * 16 + 8, 1, -12000 * 16 + 8));
    CHECK(bot.explore().isActive());
    std::printf("      sparse explore allowlist: %.3f ms\n", ms);
}

TEST(cache_background_save_keeps_concurrent_updates_and_zero_search_does_not_load_regions) {
    SettingsGuard settings;
    Settings::get().cachedChunksExpirySeconds = -1;
    TempDir tmp;
    auto cache = makeCache(tmp.path);
    for (int x = 0; x < 64; ++x) {
        auto chunk = std::make_shared<CachedChunk>(x, 0, -64, 384);
        for (std::size_t i = 0; i < chunk->bits().size(); ++i) chunk->bits()[i] = static_cast<uint8_t>(i % 251);
        cache->put(chunk);
    }
    cache->saveAsync();
    auto latest = std::make_shared<CachedChunk>(0, 0, -64, 384);
    latest->setType(1, 1, 1, PathingBlockType::Water);
    cache->put(latest);
    cache->saveAsync(); // does not wait for an earlier writer
    cache->saveNow();  // explicit barrier also persists edits made during the first save
    cache.reset();
    auto loaded = makeCache(tmp.path);
    CHECK(loaded->loadedRegions() == 0);
    CHECK(loaded->locationsOf([](const std::string&) { return true; }, {}, 0, 1).empty());
    CHECK(loaded->loadedRegions() == 0);
    CHECK(loaded->chunk(0, 0)->type(1, 1, 1) == PathingBlockType::Water);
}

TEST(farm_respects_breaking_permission_and_selection_for_drops) {
    SettingsGuard settings;
    Settings::get().mineGoalUpdateInterval = 0;
    Settings::get().allowBreak = false;
    Settings::get().allowBreakAnyway.clear();
    Settings::get().farmUsingSelection = true;
    TestWorld world(1); world.set(2, 1, 0, auditCrop(true));
    test::TestPlayer player;
    EntityInfo item; item.isItem = true; item.itemName = "minecraft:wheat"; item.position = {10.5, 1, 0.5};
    player.nearby = {item};
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.selections().add({{0, 0, 0}, {3, 3, 3}});
    bot.farm().farm(0, {});
    for (int i = 0; i < 100 && bot.farm().isActive(); ++i) {
        bot.controls() = {};
        auto command = bot.farm().onTick(false, true);
        if (bot.controls().target.rotation) player.facing = *bot.controls().target.rotation;
        CHECK(!bot.controls().input(Input::ClickLeft));
        CHECK(!command || !command->goal || !command->goal->isInGoal(10, 1, 0));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(!bot.farm().isActive());
}

TEST(builder_active_scan_is_cancelled_and_restarted_for_new_schematic) {
    SettingsGuard settings;
    Settings::get().buildInLayers = false;
    TestWorld world(4);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.builder().build("large", std::make_shared<FillSchematic>(BlockPos{64, 64, 64}, DesiredBlock::air()), {0, 1, 0});
    bot.builder().onTick(false, true);
    CHECK(bot.builder().isActive());
    bot.cancelEverything(); CHECK(!bot.builder().isActive());
    bot.builder().build("small", std::make_shared<FillSchematic>(BlockPos{1, 1, 1}, DesiredBlock::air()), {0, 1, 0});
    bot.builder().onTick(false, true);
    CHECK(!bot.builder().isActive());
}

TEST(background_schematic_loader_reports_errors_and_discards_cancelled_results) {
    NbtWriter w; w.bigEndian = true;
    w.named(10, "Schematic");
    w.named(2, "Width"); w.i16(1); w.named(2, "Height"); w.i16(1); w.named(2, "Length"); w.i16(1);
    w.named(10, "Palette"); w.named(3, "minecraft:stone"); w.i32(0); w.end();
    w.named(7, "BlockData"); w.i32(1); w.u8(0); w.end();
    const auto path = writeTemp("baritone_background_load.schem", w.out);
    SchematicLoadJob job;
    CHECK(job.start(path));
    CHECK(!job.start(path));
    job.cancel();
    std::optional<SchematicLoadJob::Result> result;
    for (int i = 0; i < 1000 && !result; ++i) {
        result = job.poll();
        if (!result) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(result && result->cancelled && result->schematic && result->error.empty());
    CHECK(!job.running());
    std::filesystem::remove(path);
    CHECK(job.start(path));
    result.reset();
    for (int i = 0; i < 1000 && !result; ++i) {
        result = job.poll();
        if (!result) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(result && !result->cancelled && !result->schematic && !result->error.empty());
    CHECK(job.start(path)); job.wait(); CHECK(!job.running());
}

TEST(nbt_deterministic_mutations_do_not_crash_or_allocate_invalid_lengths) {
    std::mt19937 rng(9371);
    for (int trial = 0; trial < 2000; ++trial) {
        std::vector<uint8_t> input(rng() % 256);
        for (auto& byte : input) byte = static_cast<uint8_t>(rng());
        if (input.size() >= 3 && trial % 2 == 0) { input[0] = 10; input[1] = input[2] = 0; }
        for (bool little : {false, true}) {
            try { nbt::parse(input, little); } catch (const std::exception&) {}
        }
    }
}

TEST(compressed_schematic_corruption_is_rejected) {
    for (auto bytes : {std::vector<uint8_t>(kGzipDynamic, kGzipDynamic + sizeof kGzipDynamic),
                       std::vector<uint8_t>(kZlibFixed, kZlibFixed + sizeof kZlibFixed)}) {
        bytes.back() ^= 1; // gzip uncompressed size or zlib Adler checksum
        bool rejected = false;
        try { decompressIfNeeded(bytes); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    }
}

TEST(schematic_survey_counts_only_live_differences_and_yields) {
    TestWorld world(1);
    world.set(0, 1, 0, Blocks::get().dirt);
    world.set(2, 1, 0, Blocks::get().dirt);
    world.set(3, 1, 0, Blocks::get().stone);
    std::vector<int> indices(49, -1);
    indices[0] = indices[1] = indices[3] = indices[48] = 0; indices[2] = 1;
    SchematicSurvey survey;
    survey.start(std::make_shared<StaticSchematic>(BlockPos{49, 1, 1},
        std::vector<DesiredBlock>{DesiredBlock::block("minecraft:stone"), DesiredBlock::air()}, indices), {0, 1, 0}, 7);
    CHECK(!survey.step(*world.snapshot(), 2)); CHECK(survey.scanned() == 2);
    while (survey.active()) survey.step(*world.snapshot(), 5);
    auto r = survey.result();
    CHECK(r.matching == 1 && r.wrong == 1 && r.missing == 1 && r.extra == 1 && r.unknown == 1);
    using D = SchematicWorkspace::Difference;
    CHECK(r.items.at("minecraft:stone") == 2);
    CHECK((r.locations(D::Wrong) == std::vector<BlockPos>{{0, 1, 0}}));
    CHECK((r.locations(D::Missing) == std::vector<BlockPos>{{1, 1, 0}}));
    CHECK((r.locations(D::Remove) == std::vector<BlockPos>{{2, 1, 0}}));
    CHECK((r.locations(D::Unloaded) == std::vector<BlockPos>{{48, 1, 0}}));
    CHECK(survey.revision() == 7);
}

TEST(gather_classifies_mineable_and_craftable_materials) {
    CHECK((baritone::GatherProcess::mineBlocksFor("minecraft:oak_log") == std::vector<std::string>{"minecraft:oak_log"}));
    CHECK(baritone::GatherProcess::mineBlocksFor("minecraft:cobblestone").front() == "minecraft:stone");
    CHECK((baritone::GatherProcess::mineBlocksFor("minecraft:diamond") == std::vector<std::string>{"minecraft:diamond_ore", "minecraft:deepslate_diamond_ore"}));
    CHECK(baritone::GatherProcess::mineBlocksFor("minecraft:planks").empty());
    const auto book = RecipeBook::vanillaBasics();
    CHECK(baritone::GatherProcess::isCraftable("minecraft:stick", book));
    CHECK(!baritone::GatherProcess::isCraftable("minecraft:bedrock", book));
}

TEST(structure_classification_uses_signature_thresholds) {
    CHECK(!baritone::classifyStructure({}).has_value());
    CHECK(!baritone::classifyStructure({{"minecraft:end_portal_frame", 3}}).has_value());
    CHECK(baritone::classifyStructure({{"minecraft:end_portal_frame", 4}}) == std::optional<std::string>("Stronghold"));
    CHECK(baritone::classifyStructure({{"minecraft:vault", 1}}) == std::optional<std::string>("Trial Chambers"));
    CHECK(baritone::classifyStructure({{"minecraft:end_gateway", 1}}) == std::optional<std::string>("End Gateway"));
    CHECK(baritone::classifyStructure({{"minecraft:nether_bricks", 48}}) == std::optional<std::string>("Nether Fortress"));
    CHECK(baritone::biomeHeuristicMatches("desert", {{"minecraft:cactus", 4}, {"minecraft:sand", 200}}));
    CHECK(!baritone::biomeHeuristicMatches("desert", {{"minecraft:cactus", 1}, {"minecraft:sand", 200}}));
    CHECK(baritone::biomeHeuristicMatches("deep_dark", {{"minecraft:sculk", 9}}));
}

TEST(schematic_survey_full_counts_the_whole_placement) {
    TestWorld world(1);
    world.set(0, 1, 0, Blocks::get().dirt);
    world.set(2, 1, 0, Blocks::get().dirt);
    world.set(3, 1, 0, Blocks::get().stone);
    std::vector<int> indices(49, -1);
    indices[0] = indices[1] = indices[3] = indices[48] = 0; indices[2] = 1;
    SchematicSurvey survey;
    survey.start(std::make_shared<StaticSchematic>(BlockPos{49, 1, 1},
        std::vector<DesiredBlock>{DesiredBlock::block("minecraft:stone"), DesiredBlock::air()}, indices), {0, 1, 0}, 9, true);
    while (survey.active()) survey.step(*world.snapshot(), 5);
    const auto r = survey.result();
    CHECK(survey.full());
    // All four stone placements count, including the matching one and the unloaded one.
    CHECK(r.items.at("minecraft:stone") == 4);
    CHECK(r.matching == 1 && r.wrong == 1 && r.missing == 1 && r.extra == 1 && r.unknown == 1);
}

TEST(schematic_survey_samples_each_issue_type_independently) {
    using D = SchematicWorkspace::Difference;
    TestWorld world(1);
    world.set(15, 10, 0, Blocks::get().dirt);
    SchematicSurvey survey;
    survey.start(std::make_shared<FillSchematic>(BlockPos{16, 10, 1},
        DesiredBlock::block("minecraft:stone")), {0, 1, 0}, 17);
    while (survey.active()) survey.step(*world.snapshot());
    const auto& result = survey.result();
    CHECK(result.missing == 159 && result.wrong == 1);
    CHECK(result.locations(D::Missing).size() == SchematicSurvey::Result::sampleLimit);
    CHECK((result.locations(D::Wrong) == std::vector<BlockPos>{{15, 10, 0}}));
    survey.clear();
    CHECK(!survey.ready() && survey.result().locations(D::Wrong).empty());
}

TEST(material_plan_reserves_exact_items_before_substitutions) {
    test::TestPlayer player;
    player.inventory[0].name = "minecraft:stone"; player.inventory[0].count = 3;
    player.inventory[9].name = "minecraft:cobblestone"; player.inventory[9].count = 5;
    auto plan = planMaterials({{"minecraft:stone", 8}, {"minecraft:cobblestone", 4}}, player, {"stone>cobblestone"});
    CHECK(plan.size() == 2);
    CHECK(plan[0].item == "minecraft:cobblestone" && plan[0].missing == 0);
    CHECK(plan[1].required == 8 && plan[1].available == 4 && plan[1].missing == 4);
}

TEST(material_plan_counts_both_missing_door_halves_once) {
    TestWorld world(1);
    auto lower = DesiredBlock::block("minecraft:oak_door"), upper = lower;
    lower.states = {{"upper_block_bit", "0"}}; upper.states = {{"upper_block_bit", "1"}};
    SchematicSurvey survey;
    survey.start(std::make_shared<StaticSchematic>(BlockPos{1, 2, 1}, std::vector<DesiredBlock>{lower, upper}, std::vector<int>{0, 1}), {0, 1, 0}, 1);
    while (survey.active()) survey.step(*world.snapshot());
    CHECK(survey.result().missing == 2 && survey.result().items.at("minecraft:oak_door") == 1);
}

TEST(mcstructure_export_roundtrip_preserves_states_and_refuses_unknown_or_overwrite) {
    TempDir dir;
    TestWorld world(1);
    BlockProps log = BlockRegistry::get().props(Blocks::get().stone);
    log.name = "minecraft:oak_log"; log.states = {{"pillar_axis", "x"}};
    world.set(0, 1, 0, BlockRegistry::get().add(log));
    auto file = dir.path / "export.mcstructure";
    exportMcStructure(*world.snapshot(), {{0, 1, 0}, {1, 1, 0}}, file);
    auto loaded = loadMcStructure(file.string());
    CHECK((loaded->size() == BlockPos{2, 1, 1}));
    CHECK(blockMatches(loaded->desired(0, 0, 0, BlockProps{}), log, false));
    CHECK(loaded->desired(1, 0, 0, BlockProps{}).kind == DesiredBlock::Kind::Air);
    bool rejected = false;
    try { exportMcStructure(*world.snapshot(), {{0, 1, 0}, {1, 1, 0}}, file); } catch (const std::exception&) { rejected = true; }
    CHECK(rejected);
    rejected = false;
    try { exportMcStructure(*world.snapshot(), {{48, 1, 0}, {48, 1, 0}}, dir.path / "unknown.mcstructure"); } catch (const std::exception&) { rejected = true; }
    CHECK(rejected && !std::filesystem::exists(dir.path / "unknown.mcstructure"));
}

TEST(protected_areas_block_crossing_and_override_costs_without_blocking_other_cells) {
    TestWorld world(1);
    auto policy = std::make_shared<ProtectionPolicy>();
    policy->add({"wall", {{2, 0, -1}, {2, 4, 1}}, ProtectionPolicy::Both});
    world.snapshot()->setProtection(policy);
    CalculationContext ctx(world.snapshot(), {}, true);
    ctx.ignoreBreakRestrictions = true;
    ctx.placeCostOverride = [](int, int, int, const BlockProps&) { return 0.0; };
    CHECK(ctx.breakCostMultiplierAt(2, 1, 0, BlockRegistry::get().props(Blocks::get().dirt)) >= costs::COST_INF);
    CHECK(ctx.costOfPlacingAt(2, 1, 0, BlockRegistry::get().props(kAir)) >= costs::COST_INF);
    CHECK(!ctx.permitsSegment({0, 1, 0}, {4, 1, 0}));
    CHECK(ctx.permitsSegment({0, 1, 3}, {4, 1, 3}));
    CHECK(policy->permitsModify({4, 1, 0}));
    auto snapshotPolicy = ctx.protection;
    world.snapshot()->setProtection(std::make_shared<ProtectionPolicy>());
    CHECK(!snapshotPolicy->permitsEntry({2, 1, 0}));
}

TEST(protected_areas_persist_and_navigation_avoids_them) {
    TempDir dir;
    ProtectionPolicy policy;
    policy.add({"protected home", {{2, 1, -1}, {4, 3, 1}}, ProtectionPolicy::Both});
    policy.save(dir.path / "zones.txt");
    auto restored = ProtectionPolicy::load(dir.path / "zones.txt");
    CHECK(restored.zones().size() == 1 && !restored.permitsModify({3, 1, 0}));
    TestWorld world(1); world.floor(0, Blocks::get().stone);
    world.snapshot()->setProtection(std::make_shared<ProtectionPolicy>(restored));
    auto result = findPath(world, {0, 1, 0}, std::make_shared<GoalBlock>(6, 1, 0));
    CHECK(result.type == PathResultType::SuccessToGoal && result.path);
    for (const auto& movement : result.path->movements()) CHECK(restored.permitsSegment(movement.src, movement.dest));
    CHECK(restored.remove("protected home") && restored.permitsEntry({3, 1, 0}));
}

TEST(task_queue_sequences_recovers_paused_and_rejects_world_mismatch) {
    TaskQueue queue; WorldIdentity world{"My world", 0}; queue.bind(world);
    queue.add({"wait", {"3"}}); queue.add({"goto", {"1", "2", "3"}});
    queue.resume(world);
    int started = 0;
    auto start = [&](const Task&) { ++started; return TaskOutcome{}; };
    auto poll = [](const Task& task) { return TaskOutcome{task.elapsedTicks >= 3 ? TaskStatus::Succeeded : TaskStatus::Running, {}}; };
    queue.tick(world, start, poll); queue.tick(world, start, poll);
    CHECK(started == 1 && queue.currentIndex() == 0);
    auto recovered = TaskQueue::decode(queue.encode());
    CHECK(!recovered.running() && recovered.tasks()[0].status == TaskStatus::Pending);
    bool rejected = false;
    try { recovered.resume({"Other world", 0}); } catch (const std::exception&) { rejected = true; }
    CHECK(rejected);
    for (int i = 0; i < 10 && queue.running(); ++i) queue.tick(world, start, poll);
    CHECK(queue.complete() && started == 2);
    recovered.resume(world); recovered.tick({"My world", 1}, start, poll);
    CHECK(!recovered.running());
}

TEST(task_queue_bounds_retries_and_blocks_following_actions_on_failure) {
    TaskQueue queue; WorldIdentity world{"world", 0}; queue.bind(world);
    Task task{"test", {}}; task.retryLimit = 1; queue.add(task); queue.add({"never", {}}); queue.resume(world);
    int started = 0;
    auto fail = [&](const Task&) { ++started; return TaskOutcome{TaskStatus::Failed, "Missing tool"}; };
    queue.tick(world, fail, {}); CHECK(queue.running());
    queue.tick(world, fail, {}); CHECK(!queue.running() && started == 2 && queue.currentIndex() == 0);
    CHECK(queue.tasks()[0].reason == "Missing tool");
    queue.retryCurrent(); CHECK(queue.tasks()[0].status == TaskStatus::Pending);
    bool rejected = false;
    try { TaskQueue::decode("BARITONE_TASKS 1 \"world\" 0 0 129"); } catch (const std::exception&) { rejected = true; }
    CHECK(rejected);
}

TEST(task_queue_remove_pending_shifts_cursor_but_protects_running_and_started_tasks) {
    TaskQueue queue; WorldIdentity world{"world", 0}; queue.bind(world);
    queue.add({"wait", {"1"}}); queue.add({"goto", {"1", "2", "3"}}); queue.add({"verify", {}});
    queue.resume(world);
    bool rejected = false;
    try { queue.removeAt(1); } catch (const std::exception&) { rejected = true; }
    CHECK(rejected && queue.tasks().size() == 3);
    queue.pause();
    auto succeed = [](const Task&) { return TaskOutcome{TaskStatus::Succeeded, {}}; };
    queue.resume(world);
    queue.tick(world, succeed, {});
    CHECK(queue.currentIndex() == 1 && queue.tasks()[0].status == TaskStatus::Succeeded);
    queue.pause();
    rejected = false;
    try { queue.removeAt(0); } catch (const std::exception&) { rejected = true; }
    CHECK(rejected && queue.tasks().size() == 3);
    queue.removeAt(2);
    CHECK(queue.currentIndex() == 1 && queue.tasks().size() == 2 && queue.tasks()[1].kind == "goto");
    queue.removeAt(1);
    CHECK(queue.currentIndex() == 1 && queue.tasks().size() == 1 && queue.complete());
    rejected = false;
    try { queue.removeAt(9); } catch (const std::exception&) { rejected = true; }
    CHECK(rejected && queue.tasks().size() == 1);
}

TEST(task_checkpoint_writer_coalesces_and_preserves_final_snapshot) {
    TempDir dir; CheckpointWriter writer; auto file = dir.path / "tasks.txt";
    writer.submit(file, "first"); writer.submit(file, "second"); writer.submit(file, "latest"); writer.wait();
    std::ifstream input(file); std::string value; input >> value; CHECK(value == "latest");
    CHECK(!std::filesystem::exists(file.string() + ".checkpoint.tmp"));
}

TEST(survival_eats_until_full_and_restores_the_original_slot) {
    SettingsGuard settings;
    TestWorld world(1); world.floor(0, Blocks::get().stone);
    test::TestPlayer player; player.hunger = 10; player.selected = 5; player.facing.pitch = -90;
    player.inventory[0].name = "minecraft:bread"; player.inventory[0].count = 8;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.survival().setEnabled(true); CHECK(bot.survival().isActive());
    bot.survival().onTick(false, true);
    CHECK(player.heldUse && player.selected == 0);
    player.hunger = 20; bot.survival().onTick(false, true);
    CHECK(!player.heldUse && player.selected == 5 && !bot.survival().isActive());
}

TEST(survival_retreats_from_threats_and_stops_holding_on_disable) {
    TestWorld world(1); world.floor(0, Blocks::get().stone);
    test::TestPlayer player;
    EntityInfo creeper; creeper.type = "minecraft:creeper"; creeper.position = {2, 1, 0}; player.nearby = {creeper};
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.survival().setEnabled(true);
    auto action = bot.survival().onTick(false, true);
    CHECK(action && action->goal && !action->goal->isInGoal({0, 1, 0}) && action->goal->isInGoal({100, 1, 100}));
    player.heldUse = true; bot.survival().setEnabled(false); CHECK(!player.heldUse);
}

TEST(storage_moves_exact_quantity_only_after_acceptance_and_returns) {
    TestWorld world(1); test::TestPlayer player;
    player.inventory[0].name = "minecraft:stone"; player.inventory[0].count = 5;
    player.externalSlots = {{"container_items", 0, false, {}}};
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.storage().addLocation("supplies", {1, 1, 0}); bot.storage().start("supplies", "stone", 2, false);
    for (int i = 0; i < 12 && bot.storage().isActive(); ++i) bot.storage().onTick(false, true);
    CHECK(bot.storage().succeeded() && !player.containerOpen());
    CHECK(player.inventory[0].count == 3 && player.externalSlots[0].stack.count == 2);
}

TEST(storage_server_refusal_never_claims_success_or_changes_items) {
    TestWorld world(1); test::TestPlayer player; player.rejectTransfer = true;
    HotbarStack stone; stone.name = "minecraft:stone"; stone.count = 8;
    player.externalSlots = {{"container_items", 0, false, stone}};
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.storage().addLocation("supplies", {1, 1, 0}); bot.storage().start("supplies", "stone", 2, true);
    for (int i = 0; i < 12 && bot.storage().isActive(); ++i) bot.storage().onTick(false, true);
    CHECK(!bot.storage().succeeded() && !bot.storage().failure().empty());
    CHECK(player.countItem("minecraft:stone") == 0 && player.externalSlots[0].stack.count == 8);
}

TEST(animal_farming_skips_babies_and_preserves_minimum_adult_population) {
    TestWorld world(1); test::TestPlayer player;
    for (int i = 0; i < 4; ++i) {
        EntityInfo animal; animal.id = i + 1; animal.type = "minecraft:cow"; animal.position = {1, 1, 0};
        animal.baby = i == 3; animal.inLove = false; animal.health = 10; player.nearby.push_back(animal);
    }
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.animals().start("cow", true, 5, 2, 16);
    for (int i = 0; i < 12 && bot.animals().isActive(); ++i) bot.animals().onTick(false, true);
    CHECK(player.attacks == 1 && !player.nearby.back().dead);
}

TEST(transfer_reconciliation_accepts_independent_native_updates_and_rejects_other_changes) {
    CHECK(transferSideCompatible(false, true, 15, 15, 0));
    CHECK(transferSideCompatible(true, false, 0, 15, 0));
    CHECK(transferSideCompatible(false, true, 15, 0, 15));
    CHECK(transferSideCompatible(true, false, 0, 0, 15));
    CHECK(!transferSideCompatible(false, false, 15, 0, 15));
    CHECK(!transferSideCompatible(false, true, 9, 0, 15));
    CHECK(!transferSideCompatible(true, false, 0, 15, 13));
}

TEST(schematic_catalog_restores_transforms_without_mutating_other_placements) {
    SchematicWorkspace work;
    work.load("test", std::make_shared<FillSchematic>(BlockPos{2, 3, 4}, DesiredBlock::block("minecraft:stone")), {2, 1, 2}, "test.mcstructure");
    work.rotate(1); work.mirror(2); work.layer(std::pair{1, 2});
    SchematicCatalog catalog; catalog.store("first", work);
    work.move({12, 1, 2}); catalog.store("second", work);
    CHECK(catalog.select("first", work) && work.origin().x == 2 && work.rotation() == 1 && work.mirrorMode() == 2);
    CHECK(work.schematic()->size() == BlockPos(4, 3, 2));
    TempDir dir; catalog.save(dir.path / "placements.txt");
    SchematicCatalog restored; restored.load(dir.path / "placements.txt");
    CHECK(!restored.select("second", work));
    restored.entry("second").preset.apply(work);
    CHECK(work.origin().x == 12 && work.layers()->first == 1);
    CHECK(catalog.entry("first").resident->origin().x == 2);
}

TEST(schematic_catalog_preview_has_a_shared_limit_and_deduplicates_cells) {
    TestWorld world(1); SchematicWorkspace work;
    work.load("test", std::make_shared<FillSchematic>(BlockPos{16, 5, 16}, DesiredBlock::block("minecraft:stone")), {0, 1, 0}, "test.mcstructure");
    SchematicCatalog catalog; catalog.store("same", work);
    auto cells = catalog.preview(*world.snapshot(), {3, 3, 3}, work, 17);
    CHECK(cells.size() == 17);
    std::set<BlockPos> positions; for (const auto& cell : cells) positions.insert(cell.pos);
    CHECK(positions.size() == cells.size());
}

TEST(portal_routes_choose_nether_shortcut_and_respect_directed_links) {
    PortalGraph graph;
    graph.add("home",0,{0,64,0}); graph.add("far",0,{8000,64,0});
    graph.add("nether-home",1,{0,64,0}); graph.add("nether-far",1,{1000,64,0});
    graph.link("home","nether-home",false); graph.link("nether-far","far",false);
    auto route = graph.route("home","far");
    CHECK(route.stops.size()==4 && route.cost==1032);
    CHECK(graph.route("far","home").stops.size()==2);
    CHECK(PortalGraph::equivalent({-1,64,-9},0,1)==BlockPos(-1,64,-2));
    TempDir dir; graph.save(dir.path/"portals.txt"); PortalGraph copy; copy.load(dir.path/"portals.txt");
    CHECK(copy.route("home","far").stops==route.stops);
    copy.remove("nether-home"); CHECK(copy.route("home","far").stops.size()==2);
}

TEST(quarry_preserves_a_continuous_supported_ramp_and_detects_boundary_liquids) {
    TestWorld world(1); world.fill(-1,0,-1,8,5,8,Blocks::get().stone);
    auto plan=std::make_shared<QuarryPlan>(Selection{{0,1,0},{6,4,6}},true);
    CHECK(plan->rampFloor(0,0)==3 && plan->rampFloor(1,0)==2 && plan->rampFloor(2,0)==1);
    CHECK(plan->desired(0,3,0,{}).kind==DesiredBlock::Kind::Any);
    CHECK(plan->desired(3,1,3,{}).kind==DesiredBlock::Kind::Air);
    QuarryPreflight survey; survey.start(plan);
    while (!survey.step(*world.snapshot(),29)) {}
    CHECK(survey.ready() && survey.failure().empty() && survey.blocks()>0);
    world.fill(-1,2,2,-1,2,2,Blocks::get().water); survey.start(plan);
    while (!survey.step(*world.snapshot(),29)) {}
    CHECK(!survey.ready() && !survey.failure().empty());
}

TEST(tree_detection_requires_soil_natural_canopy_and_a_complete_selected_tree) {
    TestWorld world(1); world.floor(0,Blocks::get().dirt);
    BlockProps log; log.name="minecraft:oak_log"; log.fullCube=log.canPlaceAgainst=true;
    auto logId=BlockRegistry::get().add(log);
    BlockProps leaves; leaves.name="minecraft:oak_leaves"; leaves.type=BlockType::Leaves; leaves.states={{"persistent_bit","0"}};
    auto leafId=BlockRegistry::get().add(leaves);
    world.fill(0,1,0,0,4,0,logId); world.fill(-1,4,-1,1,5,1,leafId); world.set(0,4,0,logId);
    Selection area{{-2,0,-2},{2,6,2}};
    auto tree=identifyTree(*world.snapshot(),area,{0,1,0});
    CHECK(tree && tree->logs.size()==4 && tree->roots.size()==1 && tree->sapling=="minecraft:oak_sapling");
    CHECK(!identifyTree(*world.snapshot(),Selection{{-2,0,-2},{2,2,2}},{0,1,0}));
    leaves.states={{"persistent_bit","1"}}; leafId=BlockRegistry::get().add(leaves);
    world.fill(-1,4,-1,1,5,1,leafId); world.set(0,4,0,logId);
    CHECK(!identifyTree(*world.snapshot(),area,{0,1,0}));
}

TEST(vehicle_routes_use_wide_corridors_and_refuse_land_or_unloaded_water) {
    TestWorld world(1); world.floor(0,Blocks::get().water);
    auto route=findVehiclePath(*world.snapshot(),{0,1,0},{8,1,0},VehicleKind::Boat);
    CHECK(route.error.empty() && route.points.front()==BlockPos(0,1,0) && route.points.back()==BlockPos(8,1,0));
    world.fill(4,1,-1,4,3,1,Blocks::get().stone);
    route=findVehiclePath(*world.snapshot(),{0,1,0},{8,1,0},VehicleKind::Boat);
    CHECK(route.error.empty());
    for (auto p:route.points) CHECK(vehicleNodeClear(*world.snapshot(),p,VehicleKind::Boat));
    CHECK(!vehicleNodeClear(*world.snapshot(),{4,1,0},VehicleKind::Boat));
    CHECK(!findVehiclePath(*world.snapshot(),{0,1,0},{16,1,0},VehicleKind::Boat).error.empty());
    CHECK(!findVehiclePath(*world.snapshot(),{0,1,0},{8,1,0},VehicleKind::Horse).error.empty());
}

StateId railState(std::string name, int shape, bool powered = false) {
    BlockProps rail;
    rail.name = std::move(name);
    rail.collides = false;
    rail.states = {{"rail_direction", std::to_string(shape)}, {"rail_data_bit", powered ? "1" : "0"}};
    return BlockRegistry::get().add(std::move(rail));
}

TEST(rail_path_follows_curves_and_slopes_and_checks_the_stopping_platform) {
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    auto flat = railState("minecraft:rail", 1);
    auto climb = railState("minecraft:rail", 2);
    auto curve = railState("minecraft:rail", 7);
    auto northSouth = railState("minecraft:rail", 0);
    auto brake = railState("minecraft:golden_rail", 0);
    const BlockPos start{0,1,0}, end{2,2,2};
    world.set(0, 1, 0, flat);
    world.set(1, 1, 0, climb);
    world.fill(2, 1, 0, 2, 1, 2, Blocks::get().stone);
    world.set(2, 2, 0, curve);
    world.set(2, 2, 1, northSouth);
    world.set(2, 2, 2, brake);
    world.set(1, 1, 2, Blocks::get().stone);
    world.set(3, 1, 2, Blocks::get().stone);
    const auto route = findRailPath(*world.snapshot(), start, end);
    CHECK_MSG(route.error.empty(), route.error);
    CHECK((route.points == std::vector<BlockPos>{start, {1,1,0}, {2,2,0}, {2,2,1}, end}));
    CHECK(railHasStoppingPlatform(*world.snapshot(), end));
    CHECK(railStoppingIssue(*world.snapshot(), {1,1,0}) == "The stopping rail must be flat");
    CHECK(railStoppingIssue(*world.snapshot(), start) == "Install an unpowered powered rail to brake the cart");
    world.set(2, 2, 2, railState("minecraft:golden_rail", 0, true));
    CHECK(!railHasStoppingPlatform(*world.snapshot(), end));
    CHECK(railStoppingIssue(*world.snapshot(), end) == "Switch off power to the stopping rail");
    world.set(2, 2, 2, brake);
    world.set(1, 2, 2, Blocks::get().stone);
    CHECK(!railHasStoppingPlatform(*world.snapshot(), end));
    CHECK(railStoppingIssue(*world.snapshot(), end) == "Both exits need two loaded, clear blocks");
    world.set(1, 2, 2, kAir);
    world.set(1, 1, 2, kAir);
    CHECK(railStoppingIssue(*world.snapshot(), end) == "Both exits need solid, dry, safe footing");
    world.set(1, 1, 2, Blocks::get().stone);
    auto exitPolicy = std::make_shared<ProtectionPolicy>();
    exitPolicy->add({"closed exit", {{1,2,2},{1,3,2}}, ProtectionPolicy::Both});
    world.snapshot()->setProtection(exitPolicy);
    CHECK(railStoppingIssue(*world.snapshot(), end) == "An exit intersects an entry-protected zone");
    world.snapshot()->setProtection({});
    world.set(2, 2, 0, flat);
    CHECK(!findRailPath(*world.snapshot(), start, end).error.empty());
    world.set(2, 2, 0, curve);
    auto policy = std::make_shared<ProtectionPolicy>();
    policy->add({"closed track", {{2,2,1},{2,4,1}}, ProtectionPolicy::Both});
    world.snapshot()->setProtection(policy);
    CHECK(!findRailPath(*world.snapshot(), start, end).error.empty());
}

TEST(minecart_waits_for_boarding_and_stops_only_after_observed_dismount) {
    SettingsGuard guard;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    auto flat = railState("minecraft:rail", 1);
    auto brake = railState("minecraft:golden_rail", 1);
    for (int x = 0; x < 4; ++x) world.set(x, 1, 0, flat);
    world.set(4, 1, 0, brake);
    test::TestPlayer player;
    player.riding = false;
    EntityInfo cart;
    cart.id = 17;
    cart.type = "minecraft:minecart";
    cart.position = player.feet;
    player.nearby.push_back(cart);
    std::string result;
    Baritone bot(player, [&](const std::string& line, bool) { result = line; });
    bot.tick(world.snapshot());
    bot.rail().start({0,1,0}, {4,1,0});
    for (int i = 0; i < 11; ++i) bot.tick(world.snapshot());
    CHECK(player.interactions == 1 && bot.rail().displayName() == "Boarding minecart");
    player.riding = true;
    player.nearby.front().position = player.feet = {1.5, 1, .5};
    bot.tick(world.snapshot());
    CHECK(bot.rail().displayName() == "Minecart route: rail 2/5");
    for (int x = 2; x <= 4; ++x) {
        player.nearby.front().position = player.feet = {x + .5, 1, .5};
        bot.tick(world.snapshot());
        CHECK(!bot.controls().input(Input::Sneak));
    }
    for (int i = 0; i < 5; ++i) bot.tick(world.snapshot());
    CHECK(bot.rail().isActive() && bot.controls().input(Input::Sneak));
    player.riding = false;
    bot.tick(world.snapshot());
    CHECK(!bot.rail().isActive() && result == "Rail destination reached and dismount confirmed");
}

TEST(portable_shulker_checks_contents_and_confirms_withdrawal_and_recovery) {
    SettingsGuard guard;
    Settings::get().allowPlace = Settings::get().allowBreak = true;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    BlockProps boxBlock;
    boxBlock.name = "minecraft:red_shulker_box";
    boxBlock.fullCube = boxBlock.canPlaceAgainst = true;
    const auto state = BlockRegistry::get().add(boxBlock);
    const BlockPos target{2, 1, 0};
    struct Player : test::TestPlayer {
        TestWorld& world;
        const BlockPos target;
        const StateId block;
        PortableShulker box{"minecraft:red_shulker_box", {{0, {"minecraft:diamond", 14}}, {5, {"minecraft:coal", 6}}}};
        int placements = 0, recoveries = 0;
        bool substitute = false;
        Player(TestWorld& w, BlockPos p, StateId id) : world(w), target(p), block(id) {
            inventory[0] = {box.block, 1, true};
        }
        std::optional<PortableShulker> portableShulker(int i) const override {
            return i == 0 && !inventory[0].empty() ? std::optional<PortableShulker>(box) : std::nullopt;
        }
        void useItemOn(const BlockPos& support, Direction side, const Vec3d&) override {
            CHECK(support == target.below() && side == Direction::Up && selected == 0);
            ++placements;
            inventory[0] = {};
            auto& container = workstationInventories[target];
            for (int i = 0; i < 27; ++i) container.push_back({"shulker", i, false, {}, 7});
            for (const auto& [index, item] : box.items) {
                container[index].stack = {item.name, item.count};
                container[index].stack.stackKey = item.name + ":0";
            }
            if (substitute) container[5].stack.count = 7;
            world.set(target.x, target.y, target.z, block);
        }
        bool startOrContinueBreaking(const BlockPos& pos, Direction) override {
            CHECK(pos == target && !containerOpen());
            ++recoveries;
            const auto& container = workstationInventories[target];
            box.items.clear();
            for (const auto& part : container)
                if (!part.stack.empty()) box.items.emplace(part.slot, ShulkerItem{part.stack.name, part.stack.count});
            inventory[0] = {box.block, 1, true};
            world.set(target.x, target.y, target.z, Blocks::get().air);
            return true;
        }
    };
    auto run = [&](Player& player) {
        std::string last;
        Baritone bot(player, [&](const std::string& line, bool) { last = line; });
        bot.tick(world.snapshot());
        bot.shulker().start(0, "diamond", 10, target);
        for (int tick = 0; tick < 120 && bot.shulker().isActive(); ++tick) bot.tick(world.snapshot());
        CHECK_MSG(!bot.shulker().isActive(), last);
        return last;
    };
    Player player(world, target, state);
    CHECK(run(player).starts_with("Portable shulker withdrawal complete"));
    CHECK(player.placements == 1 && player.transferRequests == 1 && player.recoveries == 1);
    CHECK(player.countItem("minecraft:diamond") == 10 && player.box.items.at(0).count == 4 && player.box.items.at(5).count == 6);
    Player changed(world, target, state);
    changed.substitute = true;
    CHECK(run(changed).contains("recovery was not confirmed"));
    CHECK(changed.placements == 1 && changed.transferRequests == 0 && changed.recoveries == 0);
}

TEST(quarry_path_calculations_cannot_destroy_the_access_ramp) {
    TestWorld world(1); world.fill(-1,0,-1,8,5,8,Blocks::get().stone);
    test::TestPlayer player; Baritone bot(player,[](const std::string&,bool) {}); bot.tick(world.snapshot());
    auto plan=std::make_shared<QuarryPlan>(Selection{{0,1,0},{6,4,6}},false);
    bot.builder().build("quarry",std::make_shared<MaskSchematic>(plan,[](int,int,int) { return true; }),plan->origin(),false,false);
    CalculationContext ctx(world.snapshot(),{},false); bot.builder().customizeContext(ctx);
    CHECK(ctx.breakCostMultiplierAt(0,4,0,BlockRegistry::get().props(Blocks::get().stone))>=costs::COST_INF);
    CHECK(ctx.breakCostMultiplierAt(3,2,3,BlockRegistry::get().props(Blocks::get().stone))<costs::COST_INF);
}

TEST(crafting_waits_for_server_acceptance_and_output_and_stops_on_refusal) {
    TestWorld world(1); test::TestPlayer player;
    player.recipeOptions={{"recipe_items","minecraft:stick",0,4}};
    Baritone bot(player,[](const std::string&,bool) {}); bot.tick(world.snapshot());
    bot.craft().start({1,1,0},"stick",3);
    for (int i=0;i<15;++i) bot.craft().onTick(false,true);
    CHECK(player.craftRequests==1 && bot.craft().isActive() && !bot.craft().succeeded());
    player.inventory[0].name="minecraft:stick"; player.inventory[0].count=4; player.crafting=TransferState::Accepted;
    for (int i=0;i<5 && bot.craft().isActive();++i) bot.craft().onTick(false,true);
    CHECK(bot.craft().succeeded() && !player.containerOpen());
    bot.craft().start({1,1,0},"stick",1);
    for (int i=0;i<8;++i) bot.craft().onTick(false,true);
    player.crafting=TransferState::Rejected; bot.craft().onTick(false,true);
    CHECK(!bot.craft().isActive() && !bot.craft().succeeded() && !bot.craft().failure().empty());
    CHECK(player.countItem("minecraft:stick")==4);
}

TEST(smelting_collects_confirmed_output_and_preserves_preexisting_furnace_items) {
    TestWorld world(1); test::TestPlayer player;
    player.inventory[0].name="minecraft:raw_iron"; player.inventory[0].count=8;
    player.inventory[1].name="minecraft:coal"; player.inventory[1].count=1;
    player.externalSlots={{"furnace_input",0,false,{},25},{"furnace_fuel",0,false,{},24},{"furnace_output",0,false,{},26}};
    Baritone bot(player,[](const std::string&,bool) {}); bot.tick(world.snapshot());
    bot.smelt().start({1,1,0},"raw_iron","iron_ingot",8,"coal",1);
    for (int i=0;i<8;++i) bot.smelt().onTick(false,true);
    CHECK(!bot.smelt().succeeded() && player.externalSlots[0].stack.count==8);
    player.externalSlots[0].stack.count=0; player.externalSlots[1].stack.count=0;
    player.externalSlots[2].stack.name="minecraft:iron_ingot"; player.externalSlots[2].stack.count=8;
    for (int i=0;i<8 && bot.smelt().isActive();++i) bot.smelt().onTick(false,true);
    CHECK(bot.smelt().succeeded() && player.countItem("minecraft:iron_ingot")==8);
    CHECK(transferTargetReceiptValid(24,1,0) && !transferTargetReceiptValid(7,1,0));
    player.inventory[0].name="minecraft:raw_iron"; player.inventory[0].count=8;
    player.inventory[1].name="minecraft:coal"; player.inventory[1].count=1;
    player.externalSlots[0].stack.name="minecraft:sand"; player.externalSlots[0].stack.count=3;
    bot.smelt().start({1,1,0},"raw_iron","iron_ingot",8,"coal",1);
    for (int i=0;i<4 && bot.smelt().isActive();++i) bot.smelt().onTick(false,true);
    CHECK(!bot.smelt().succeeded() && player.externalSlots[0].stack.count==3 && player.countItem("minecraft:raw_iron")==8);
}

TEST(recursive_recipe_planning_reserves_surplus_and_chooses_available_wood) {
    auto book = RecipeBook::vanillaBasics();
    auto plan = book.plan("torch", 4, {{"minecraft:spruce_log", 1}, {"minecraft:coal", 1}, {"minecraft:torch", 8}});
    CHECK(plan.ready() && plan.steps.size() == 3);
    CHECK(plan.steps[0].item == "minecraft:spruce_planks" && plan.steps[0].amount == 4);
    CHECK(plan.steps[1].item == "minecraft:stick" && plan.steps[1].amount == 4);
    CHECK(plan.steps[2].item == "minecraft:torch" && plan.steps[2].amount == 4);
    CHECK(plan.remaining.at("minecraft:spruce_planks") == 2);
    CHECK(plan.remaining.at("minecraft:stick") == 3);
    CHECK(plan.remaining.at("minecraft:torch") == 12);
    auto missing = book.plan("torch", 8, {{"minecraft:oak_log", 1}, {"minecraft:coal", 1}});
    CHECK(!missing.ready() && missing.missing.at("minecraft:coal") == 1);
    RecipeBook branching;
    branching.set({"result", 1, {{{"stick"}, 1}, {{"stick"}, 2}}});
    branching.set({"stick", 4, {{{"oak_planks"}, 2}}});
    const auto reserved = branching.plan("result", 1, {{"oak_planks", 2}});
    CHECK(reserved.ready() && reserved.steps.size() == 2 && reserved.remaining.at("minecraft:stick") == 1);
}

TEST(loadout_profiles_preserve_reserves_and_reject_conflicting_hotbar_roles) {
    LoadoutStore profiles;
    profiles.set("mining", {"torch", 5, 32, 0, 0});
    profiles.set("mining", {"diamond_pickaxe", 1, 1, 1, 25});
    profiles.activate("mining");
    CHECK(profiles.reserved("minecraft:torch") == 5 && profiles.reserved("minecraft:dirt") == 0);
    bool rejected = false;
    try { profiles.set("mining", {"bread", 1, 16, 0, 0}); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected && profiles.profile("mining").size() == 2);
    test::TestPlayer player;
    player.inventory[3] = {"minecraft:torch", 12};
    player.inventory[9] = {"minecraft:diamond_pickaxe", 1}; player.inventory[9].maxDamage = 100; player.inventory[9].damage = 95;
    player.inventory[12] = player.inventory[9]; player.inventory[12].damage = 20;
    const auto needs = profiles.check("mining", player);
    const auto torches = std::ranges::find_if(needs, [](const LoadoutNeed& n) { return n.rule.item == "minecraft:torch"; });
    CHECK(torches != needs.end() && torches->missing == 20 && !torches->hotbarReady);
    TestWorld world(1); Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.loadout().start("mining", profiles.profile("mining"));
    for (int tick = 0; tick < 8 && bot.loadout().isActive(); ++tick) bot.loadout().onTick(false, true);
    CHECK_MSG(bot.loadout().succeeded(), bot.loadout().failure());
    CHECK(player.inventory[0].name == "minecraft:torch" && player.inventory[0].count == 12);
    CHECK(player.inventory[1].name == "minecraft:diamond_pickaxe" && player.inventory[1].damage == 20);
    CHECK(player.inventory[9].damage == 95 && player.countItem("minecraft:diamond_pickaxe") == 2);
}

TEST(loadout_policy_roundtrip_and_failed_reload_blocks_deposits) {
    LoadoutStore store; store.set("builder", {"stone", 8, 64, 2, 0}); store.activate("builder");
    TempDir tmp; const auto file = tmp.path / "loadouts.txt"; store.save(file);
    LoadoutStore restored; restored.load(file);
    CHECK(restored.active() == "builder" && restored.reserved("minecraft:stone") == 8);
    { std::ofstream invalid(file); invalid << "BARITONE_LOADOUTS 1 \"builder\"\n\"builder\" \"stone\" 8 64 2 0\n\"builder\" \"stone\" 0 64 3 0\n"; }
    bool rejected = false;
    try { restored.load(file); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected && !restored.healthy());
    rejected = false;
    try { (void)restored.reserved("minecraft:stone"); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
    TestWorld world(1); test::TestPlayer player; player.inventory[0] = {"minecraft:stone", 10};
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.loadouts() = store; bot.storage().addLocation("supplies", {1, 1, 0});
    rejected = false;
    try { bot.storage().start("supplies", "stone", 3, false); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected && !bot.storage().isActive() && player.countItem("minecraft:stone") == 10);
    player.externalSlots = {{"container_items", 0, false, {}}};
    bot.storage().start("supplies", "stone", 2, false);
    for (int i = 0; i < 8 && bot.storage().isActive(); ++i) bot.storage().onTick(false, true);
    CHECK(bot.storage().succeeded() && player.countItem("minecraft:stone") == 8);
}

TEST(recursive_recipe_planning_rejects_cycles_and_restores_catalog_transactionally) {
    RecipeBook cyclic;
    cyclic.set({"a", 1, {{{"b"}, 1}}}); cyclic.set({"b", 1, {{{"a"}, 1}}});
    bool refused = false;
    try { (void)cyclic.plan("a", 1, {}); } catch (const std::invalid_argument&) { refused = true; }
    CHECK(refused);
    TempDir tmp;
    const auto file = tmp.path / "recipes.txt";
    auto original = RecipeBook::vanillaBasics(); original.save(file);
    RecipeBook restored; restored.load(file);
    CHECK(restored.plan("stick", 4, {{"oak_log", 1}}).ready());
    { std::ofstream bad(file); bad << "BARITONE_RECIPES 1\n\"stick\" 4 1 2 1 \"oak_planks\"\n\"minecraft:stick\" 1 1 1 1 \"dirt\"\n"; }
    refused = false;
    try { restored.load(file); } catch (const std::invalid_argument&) { refused = true; }
    CHECK(refused && restored.recipes().at("minecraft:stick").count == 4);
}

TEST(recursive_production_drives_native_recipe_adapter_and_confirms_each_step) {
    TestWorld world(1); world.floor(0, Blocks::get().stone);
    test::TestPlayer player;
    player.inventory[0] = {"minecraft:spruce_log", 1};
    player.inventory[1] = {"minecraft:coal", 1};
    player.inventory[2] = {"minecraft:torch", 8};
    player.recipeOptions = {{"recipes", "minecraft:spruce_planks", 0, 4}, {"recipes", "minecraft:stick", 1, 4}, {"recipes", "minecraft:torch", 2, 4}};
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.production().start(RecipeBook::vanillaBasics(), {1, 1, 0}, "torch", 4, true);
    int handled = 0;
    std::vector<std::string> order;
    for (int tick = 0; tick < 400 && bot.production().isActive(); ++tick) {
        bot.tick(world.snapshot());
        if (player.craftRequests > handled) {
            ++handled; const auto& item = player.lastCraft.item; order.push_back(item);
            if (item == "minecraft:spruce_planks") {
                --player.inventory[0].count; player.inventory[10] = {item, 4};
            } else if (item == "minecraft:stick") {
                player.inventory[10].count -= 2; player.inventory[11] = {item, 4};
            } else if (item == "minecraft:torch") {
                --player.inventory[1].count; --player.inventory[11].count; player.inventory[2].count += 4;
            }
            player.crafting = TransferState::Accepted;
        }
        if (order.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK_MSG(bot.production().succeeded(), bot.production().failure());
    CHECK(order == std::vector<std::string>({"minecraft:spruce_planks", "minecraft:stick", "minecraft:torch"}));
    CHECK(player.countItem("minecraft:torch") == 12 && player.countItem("minecraft:stick") == 3);
    CHECK(!player.containerOpen());
    bot.production().start(RecipeBook::vanillaBasics(), {1, 1, 0}, "diamond_pickaxe", 1, true);
    for (int tick = 0; tick < 400 && bot.production().isActive(); ++tick) {
        bot.tick(world.snapshot()); std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(!bot.production().succeeded() && player.craftRequests == 3 && !bot.production().failure().empty());
}

TEST(storage_merges_only_supported_identities_and_respects_stack_capacity) {
    HotbarStack pearls; pearls.name = "minecraft:ender_pearl"; pearls.count = 12; pearls.maxStackSize = 16; pearls.stackKey = "plain-pearl";
    auto target = pearls; target.count = 15;
    CHECK(mergeRoom(pearls, target) == 1);
    target.stackKey = "custom-pearl"; CHECK(mergeRoom(pearls, target) == 0);
    target.stackKey.clear(); CHECK(mergeRoom(pearls, target) == 0);
    CHECK(mergeRoom(pearls, {}) == 16);
    target = pearls; target.count = 10;
    std::vector<ContainerSlot> slots{{"container", 0, false, pearls}, {"player", 0, true, {}}, {"player", 1, true, target}};
    auto move = planStorageTransfer(slots, pearls.name, 12, true);
    CHECK(move && move->destination == 2 && move->count == 6);
    slots[0].networkName = 26; // A furnace is not a general storage source.
    CHECK(!planStorageTransfer(slots, pearls.name, 12, true));
}

TEST(storage_sort_uses_scratch_space_and_preserves_unknown_metadata) {
    TestWorld world(1); test::TestPlayer player;
    HotbarStack stone; stone.name = "minecraft:stone"; stone.count = 30; stone.stackKey = "stone";
    auto more = stone; more.count = 40;
    HotbarStack apples; apples.name = "minecraft:apple"; apples.count = 3; // Unknown data: move intact, never merge.
    player.externalSlots = {{"container", 0, false, stone}, {"container", 1, false, more}, {"container", 2, false, apples}};
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.storage().addLocation("test", {1, 1, 0}); bot.storage().sort("test");
    for (int tick = 0; tick < 80 && bot.storage().isActive(); ++tick) bot.storage().onTick(false, true);
    CHECK_MSG(bot.storage().succeeded(), bot.storage().failure());
    CHECK(player.externalSlots[0].stack.name == "minecraft:apple" && player.externalSlots[0].stack.count == 3);
    CHECK(player.externalSlots[1].stack.count + player.externalSlots[2].stack.count == 70);
    CHECK(player.countItem("minecraft:stone") == 0 && player.countItem("minecraft:apple") == 0);
    CHECK(bot.storage().observations().at("test").items.at("minecraft:stone") == 70);
}

TEST(logistics_scans_supply_then_confirms_absolute_inventory_targets) {
    TestWorld world(1); test::TestPlayer player;
    HotbarStack stone; stone.name = "minecraft:stone"; stone.count = 12; stone.stackKey = "stone";
    player.externalSlots = {{"container", 0, false, stone}};
    player.inventory[0] = stone; player.inventory[0].count = 3;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.storage().addLocation("test", {1, 1, 0}); bot.logistics().start({{"stone", 10}});
    for (int tick = 0; tick < 80 && bot.logistics().isActive(); ++tick) {
        bot.logistics().onTick(false, true);
        if (bot.storage().isActive()) bot.storage().onTick(false, true);
    }
    CHECK_MSG(bot.logistics().succeeded(), bot.logistics().failure());
    CHECK(player.countItem("minecraft:stone") == 10 && player.externalSlots[0].stack.count == 5 && !player.containerOpen());
    bot.logistics().start({{"stone", 20}});
    for (int tick = 0; tick < 100 && bot.logistics().isActive(); ++tick) {
        bot.logistics().onTick(false, true);
        if (bot.storage().isActive()) bot.storage().onTick(false, true);
    }
    CHECK(!bot.logistics().succeeded() && !bot.logistics().failure().empty());
    CHECK(player.countItem("minecraft:stone") == 15); // Partial supply is retained, not invented.
}

TEST(storage_survey_skips_a_workstation_before_opening_it) {
    TestWorld world(1);
    BlockProps furnace = BlockRegistry::get().props(Blocks::get().stone);
    furnace.name = "minecraft:furnace";
    world.set(1, 1, 0, BlockRegistry::get().add(furnace));
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {});
    bot.tick(world.snapshot());
    bot.storage().addLocation("furnace", {1, 1, 0});
    bot.logistics().survey();
    bot.logistics().onTick(false, true);
    CHECK(bot.storage().isActive());
    bot.storage().onTick(false, true);
    CHECK(bot.storage().succeeded() && !player.containerOpen());
    CHECK(bot.storage().observations().empty());
    bot.logistics().onTick(false, true);
    CHECK(bot.logistics().succeeded());
}

TEST(portal_journey_continues_only_after_confirmed_world_link_and_arrival) {
    PortalGraph graph; graph.add("entry", 0, {0, 1, 0}); graph.add("exit", 1, {10, 64, 10}); graph.add("home", 1, {100, 64, 10});
    graph.link("entry", "exit", true);
    PortalJourney journey; journey.start(graph, {"world", 0}, {0, 1, 0}, "home");
    CHECK(journey.step({"world", 0}, {0, 1, 0}, true).has_value() && journey.awaitingTransition());
    CHECK(journey.transition({"world", 1}, {11, 64, 10}));
    for (int tick = 0; tick < 20; ++tick) CHECK(!journey.step({"world", 1}, {11, 64, 10}, true));
    auto goal = journey.step({"world", 1}, {11, 64, 10}, false);
    CHECK(goal && (*goal == BlockPos{100, 64, 10}));
    journey.step({"world", 1}, {100, 64, 10}, false); CHECK(!journey.active() && journey.failure().empty());
    journey.start(graph, {"world", 0}, {0, 1, 0}, "home"); journey.step({"world", 0}, {0, 1, 0}, true);
    CHECK(!journey.transition({"another world", 1}, {10, 64, 10}) && !journey.active());
    journey.start(graph, {"world", 0}, {0, 1, 0}, "home");
    CHECK(!journey.transition({"world", 1}, {10, 64, 10})); // Not armed merely because a route exists.
    journey.start(graph, {"world", 0}, {0, 1, 0}, "home"); journey.step({"world", 0}, {0, 1, 0}, true);
    CHECK(!journey.transition({"world", 1}, {100, 64, 10})); // Unrelated teleport.
}

TEST(workflow_branches_on_results_and_limits_cycles_and_recovers_paused) {
    Workflow flow; flow.bind({"world", 0});
    flow.set(0, {{"ifitem", {"stone", "4"}}, -1, 1, 3});
    flow.set(1, {{"restock", {"stone", "4"}}, 0, -2, 1});
    flow.resume({"world", 0}); int have = 0;
    auto start = [&](const Task& task) -> TaskOutcome {
        if (task.kind == "ifitem") return {have >= 4 ? TaskStatus::Succeeded : TaskStatus::Failed, "Condition"};
        have = 4; return {TaskStatus::Succeeded, {}};
    };
    auto poll = [](const Task&) -> TaskOutcome { return {}; };
    for (int i = 0; i < 5 && flow.running(); ++i) flow.tick({"world", 0}, start, poll);
    CHECK(flow.complete() && have == 4 && flow.nodes()[0].visits == 2 && flow.nodes()[1].visits == 1);
    flow = Workflow::decode(flow.encode()); CHECK(flow.complete() && !flow.running());
    flow.clear(); flow.set(0, {{"wait", {"1"}}, 0, -2, 2}); flow.resume({"world", 0});
    for (int i = 0; i < 8 && flow.running(); ++i) flow.tick({"world", 0}, [](const Task&) -> TaskOutcome { return {TaskStatus::Succeeded, {}}; }, poll);
    CHECK(!flow.complete() && !flow.running() && flow.nodes()[0].visits == 2 && !flow.reason().empty());
    flow.restart(); flow.resume({"world", 0}); flow.tick({"different", 0}, start, poll);
    CHECK(!flow.running() && flow.nodes()[0].visits == 0);
    bool rejected = false;
    try { Workflow::decode("BARITONE_WORKFLOW 1 \"world\" 0 0 0 0 1\n5 -2 1 0 \"wait\" 10 0 1 \"1\"\n"); } catch (...) { rejected = true; }
    CHECK(rejected);
}

TEST(construction_plans_grounded_supports_and_conditionally_cleans_temporary_columns) {
    TestWorld world(1); world.floor(0, Blocks::get().stone);
    auto source = std::make_shared<FillSchematic>(BlockPos{1, 1, 1}, DesiredBlock::block("minecraft:stone"));
    ConstructionPlan plan; plan.start(source, {2, 3, 2}, "minecraft:cobblestone", 4, false);
    for (int i = 0; i < 20 && !plan.ready() && plan.failure().empty(); ++i) plan.step(*world.snapshot(), 1);
    CHECK_MSG(plan.ready(), plan.failure()); CHECK(plan.supports().size() == 2 && plan.dependencies().size() == 2);
    CHECK((plan.phaseOrigin() == BlockPos{2, 1, 2}));
    CHECK(plan.phase(0)->desired(0, 0, 0, BlockProps{}).name == "minecraft:cobblestone");
    BlockProps support; support.name = "minecraft:cobblestone";
    CHECK(plan.phase(2)->desired(0, 0, 0, support).kind == DesiredBlock::Kind::Air);
    support.name = "minecraft:chest"; CHECK(plan.phase(2)->desired(0, 0, 0, support).kind == DesiredBlock::Kind::Any);
    CHECK(!plan.phase(1)->mayBreak(0, 0, 0));
    plan.start(source, {2, 10, 2}, "minecraft:stone", 2, false);
    for (int i = 0; i < 10 && plan.failure().empty(); ++i) plan.step(*world.snapshot());
    CHECK(!plan.ready() && !plan.failure().empty());
    auto policy = std::make_shared<ProtectionPolicy>(); policy->add({"foundation", {{2, 1, 2}, {2, 1, 2}}, ProtectionPolicy::NoModify}); world.snapshot()->setProtection(policy);
    plan.start(source, {2, 3, 2}, "minecraft:cobblestone", 4, false);
    for (int i = 0; i < 10 && plan.failure().empty(); ++i) plan.step(*world.snapshot());
    CHECK(!plan.ready() && !plan.failure().empty());
}

TEST(planned_construction_rejects_substitutions_before_any_builder_action) {
    SettingsGuard settings;
    TestWorld world(1); world.floor(0, Blocks::get().stone); test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    auto source = std::make_shared<FillSchematic>(BlockPos{1,1,1}, DesiredBlock::block("minecraft:stone"));
    for (bool acceptedSubstitute : {false, true}) {
        Settings::get().buildSubstitutes.clear(); Settings::get().buildValidSubstitutes.clear();
        auto& rules = acceptedSubstitute ? Settings::get().buildValidSubstitutes : Settings::get().buildSubstitutes;
        rules.push_back("minecraft:stone>minecraft:cobblestone");
        bool rejected = false;
        try { bot.construction().start(source, {2,3,2}, "minecraft:stone", 4, false, true); }
        catch (const std::invalid_argument&) { rejected = true; }
        CHECK(rejected && !bot.construction().isActive() && !bot.builder().isActive());
    }
    // A read-only preflight remains useful even while normal building uses substitutes.
    bot.construction().start(source, {2,3,2}, "minecraft:stone", 4, false, false);
    CHECK(bot.construction().isActive());
}

TEST(tool_maintenance_preserves_worn_tool_and_pauses_without_suitable_spares) {
    TestWorld world(1); test::TestPlayer player; HotbarStack pick;
    pick.name = "minecraft:diamond_pickaxe"; pick.count = 1; pick.tool = Tool::Pickaxe; pick.toolTier = 4; pick.maxDamage = 1561; pick.damage = 1500;
    player.inventory[0] = pick; pick.damage = 100; player.inventory[12] = pick;
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot());
    bot.maintenance().enable(10); CHECK(bot.maintenance().isActive()); bot.maintenance().onTick(false, true); bot.maintenance().onTick(false, true);
    CHECK(player.inventory[0].damage == 100 && player.inventory[12].damage == 1500 && !bot.maintenance().isActive());
    player.inventory[0].damage = 1500; bot.maintenance().onTick(false, true); CHECK(bot.pauser().paused());
    CHECK(player.inventory[0].damage == 1500 && !bot.maintenance().permits(player.inventory[0]));
    player.inventory[12].damage = 0; bot.pauser().setPaused(false); bot.maintenance().onTick(false, true); bot.maintenance().onTick(false, true);
    CHECK(player.inventory[0].damage == 0 && !bot.pauser().paused());
}

TEST(mining_plans_preserve_floor_and_prevent_navigation_modifications_outside_layout) {
    TestWorld world(1); world.floor(0, Blocks::get().stone); world.fill(0,1,0,7,2,7,Blocks::get().stone); test::TestPlayer player;
    auto plan = std::make_shared<MiningPlan>(Selection{{0,1,0},{7,2,7}}, "branch", BlockFilter({"stone"}));
    for (int i = 0; i < 20 && !plan->ready() && plan->failure().empty(); ++i) plan->step(*world.snapshot(), player);
    CHECK_MSG(plan->ready(), plan->failure()); CHECK(plan->blocks() == 44 && plan->objectives() == 44);
    CHECK(!plan->mayBreak(1,0,0) && plan->mayBreak(0,0,0) && !plan->mayPlace(0,0,0));
    Baritone bot(player, [](const std::string&, bool) {}); bot.tick(world.snapshot()); bot.builder().build("Mining", plan, plan->origin(),false,false);
    CalculationContext ctx(world.snapshot(), {}, false); bot.builder().customizeContext(ctx);
    CHECK(ctx.breakMultiplierOverride(-1,1,0,BlockProps{}) >= costs::COST_INF);
    CHECK(ctx.placeCostOverride(-1,1,0,BlockProps{}) >= costs::COST_INF);
    world.set(1,1,4,Blocks::get().water); MiningPlan liquid({{0,1,0},{7,2,7}}, "tunnel", BlockFilter({"stone"}));
    for (int i = 0; i < 20 && liquid.failure().empty(); ++i) liquid.step(*world.snapshot(),player);
    CHECK(!liquid.ready() && !liquid.failure().empty());
}

TEST(action_history_records_stable_observations_and_conditional_undo_skips_changed_cells) {
    ActionHistory history; history.bind({"world",0}); history.intent({2,1,2},Blocks::get().stone,1);
    StateId current = kAir; auto reader = [&](BlockPos) -> std::optional<StateId> { return current; };
    history.observe(2,reader); current = Blocks::get().stone; history.observe(3,reader); history.observe(7,reader); CHECK(history.entries().empty());
    current = kAir; history.observe(8,reader); history.observe(11,reader); CHECK(history.entries().size() == 1 && history.entries()[0].before == Blocks::get().stone);
    TestWorld world(1); test::TestPlayer player; Baritone bot(player,[](const std::string&,bool){}); bot.tick(world.snapshot()); bot.history() = history;
    world.set(2,1,2,Blocks::get().dirt); bot.undo().start(history.recent(1)); bot.undo().onTick(false,true); bot.undo().onTick(false,true);
    CHECK(!bot.undo().isActive() && !bot.builder().isActive() && !bot.history().entries()[0].undone);
    world.set(2,1,2,kAir); bot.undo().start(history.recent(1)); bot.undo().onTick(false,true); CHECK(bot.builder().isActive());
    world.set(2,1,2,Blocks::get().stone); bot.undo().onTick(false,true); bot.undo().onTick(false,true);
    CHECK(!bot.undo().isActive() && bot.history().entries()[0].undone);
    history.bind({"another world",0}); CHECK(history.entries().empty() && history.pending().empty());
}

TEST(action_history_checkpoint_roundtrips_by_world_without_session_state_ids) {
    ActionHistory history; history.bind({"world",0}); history.intent({2,1,2},Blocks::get().stone,1);
    StateId current = kAir; auto reader = [&](BlockPos) -> std::optional<StateId> { return current; };
    history.observe(2,reader); current = Blocks::get().stone; history.observe(3,reader); history.observe(7,reader);
    current = kAir; history.observe(8,reader); history.observe(11,reader);
    CHECK(history.entries().size() == 1);
    history.markUndone(history.entries()[0].id);

    TempDir dir; const auto file = dir.path / "history.txt"; history.save(file);
    ActionHistory restored;
    CHECK(restored.load(file,{"world",0}));
    const BlockPos expectedPos{2,1,2};
    CHECK(restored.entries().size() == 1 && restored.entries()[0].position == expectedPos);
    CHECK(restored.entries()[0].before == Blocks::get().stone && restored.entries()[0].after == kAir);
    CHECK(restored.entries()[0].undone && restored.recent(1).empty());
    restored.intent({4,1,4},Blocks::get().stone,20);
    current = kAir; restored.observe(21,reader); restored.observe(24,reader); restored.observe(25,reader);
    CHECK(restored.entries().size() == 2 && restored.entries().back().id > restored.entries()[0].id);
    bool rejected = false;
    try { (void)ActionHistory::decode(history.encode(),{"another world",0}); } catch (const std::exception&) { rejected = true; }
    CHECK(rejected);
}

TEST(textured_preview_export_is_script_safe_and_keeps_transformed_states) {
    auto block = DesiredBlock::block("minecraft:oak_log"); block.states = {{"pillar_axis","x"}};
    auto source = std::make_shared<FillSchematic>(BlockPos{1,1,2},block); RotatedSchematic rotated(source,1);
    std::ostringstream out; writePreviewJson(out,rotated,{10,64,-3},"</script><script>alert(1)</script>");
    const auto json = out.str(); CHECK(json.find("</script>") == json.npos && json.find("\\u003c") != json.npos);
    CHECK(json.find("\"pillar_axis\":\"z\"") != json.npos && json.find("\"origin\":[10,64,-3]") != json.npos);
    bool rejected = false; try { FillSchematic huge({256,256,256},block); writePreviewJson(out,huge,{},"huge"); } catch (...) { rejected = true; } CHECK(rejected);
}

TEST(action_history_placement_intent_tracks_the_changed_cell_and_excludes_its_support) {
    BlockProps support; support.name = "minecraft:grass_block";
    CHECK((ActionHistory::placementTarget({3,4,5},Direction::Up,support) == BlockPos{3,5,5}));
    BlockProps plant; plant.name = "minecraft:fern"; plant.replaceable = true;
    CHECK((ActionHistory::placementTarget({3,4,5},Direction::Up,plant) == BlockPos{3,4,5}));
    BlockProps air; air.type = BlockType::Air;
    CHECK((ActionHistory::placementTarget({3,4,5},Direction::West,air) == BlockPos{3,4,5}));
}

TEST(builder_completes_conditional_cleanup_when_a_former_mismatch_becomes_ignored) {
    class ConditionalRemoval : public Schematic {
    public:
        BlockPos size() const override { return {1,1,1}; }
        DesiredBlock desired(int,int,int,const BlockProps& current) const override {
            return current.type == BlockType::Air ? DesiredBlock::any() : DesiredBlock::air();
        }
    };
    SettingsGuard settings; TestWorld world(1); world.floor(0,Blocks::get().stone); world.set(2,1,2,Blocks::get().stone);
    test::TestPlayer player; Baritone bot(player,[](const std::string&,bool){}); bot.tick(world.snapshot());
    bot.builder().build("Conditional cleanup",std::make_shared<ConditionalRemoval>(),{2,1,2},false,false);
    bot.builder().onTick(false,true); CHECK(bot.builder().isActive());
    world.set(2,1,2,kAir); bot.builder().onTick(false,true);
    CHECK(!bot.builder().isActive() && !bot.builder().isPaused());
}

TEST(automatic_restock_preserves_and_resumes_the_interrupted_builder_session) {
    SettingsGuard settings; Settings::get().allowInventory=false;
    TestWorld world(1); world.floor(0,Blocks::get().stone); test::TestPlayer player;
    HotbarStack stone; stone.name="minecraft:stone"; stone.count=4; stone.isBlock=true; stone.stackKey="stone";
    player.externalSlots={{"container",0,false,stone}};
    Baritone bot(player,[](const std::string&,bool){}); bot.tick(world.snapshot());
    bot.storage().addLocation("supplies",{1,1,0});
    bot.builder().build("Interrupted build",std::make_shared<FillSchematic>(BlockPos{1,1,1},DesiredBlock::block("minecraft:stone")),{2,1,2},false,false);
    const auto session=bot.builder().session(); bot.autoRestock(true,"supplies");
    bool sawPaused=false, resumed=false;
    for(int tick=0;tick<100;++tick){
        bot.tick(world.snapshot()); sawPaused|=bot.builder().isPaused();
        if(sawPaused&&!bot.builder().isPaused()&&player.countItem("minecraft:stone")==1){resumed=true;break;}
    }
    CHECK(sawPaused&&resumed&&bot.builder().isActive()&&bot.builder().session()==session);
    CHECK(player.externalSlots[0].stack.count==3&&!player.containerOpen());
    bot.cancelEverything(); CHECK(!bot.autoRestockEnabled());

    // Trip ceiling: with zero trips allowed the builder stays paused and off.
    Settings::get().buildAutoSupplyMaxTrips=0;
    player.inventory={}; player.externalSlots[0].stack={};
    bot.builder().build("Capped build",std::make_shared<FillSchematic>(BlockPos{1,1,1},DesiredBlock::block("minecraft:stone")),{2,1,2},false,false);
    bot.autoRestock(true,"supplies");
    for(int tick=0;tick<100&&bot.autoRestockEnabled();++tick)bot.tick(world.snapshot());
    CHECK(!bot.autoRestockEnabled()&&bot.builder().isActive()&&bot.builder().isPaused());
    Settings::get().buildAutoSupplyMaxTrips=16;

    player.inventory={}; player.externalSlots[0].stack={};
    bot.builder().build("Empty supplies",std::make_shared<FillSchematic>(BlockPos{1,1,1},DesiredBlock::block("minecraft:stone")),{2,1,2},false,false);
    bot.autoRestock(true,"supplies");
    for(int tick=0;tick<100&&bot.autoRestockEnabled();++tick)bot.tick(world.snapshot());
    CHECK(!bot.autoRestockEnabled()&&bot.builder().isActive()&&bot.builder().isPaused());
    CHECK(player.countItem("minecraft:stone")==0&&!player.containerOpen());
}

TEST(repair_policy_preserves_names_enchantments_and_checks_native_costs) {
    HotbarStack tool; tool.name="minecraft:diamond_pickaxe"; tool.count=1; tool.damage=1000; tool.maxDamage=1561;
    tool.enchantments={{15,5},{26,1}}; tool.customName="My pick";
    HotbarStack diamonds; diamonds.name="minecraft:diamond"; diamonds.count=4;
    validateRepairInputs("anvil",tool,diamonds,2,10);
    RepairPreview preview{"anvil",tool,4,2,true}; preview.output.damage=220;
    validateRepairOutput(preview,"anvil",tool,2,10);
    auto rejects=[&](auto action) { bool refused=false; try { action(); } catch(const std::invalid_argument&) { refused=true; } CHECK(refused); };
    rejects([&]{validateRepairOutput(preview,"anvil",tool,2,3);});
    rejects([&]{validateRepairOutput(preview,"anvil",tool,1,10);});
    preview.output.enchantments.clear(); rejects([&]{validateRepairOutput(preview,"anvil",tool,2,10);});
    preview.output=tool; preview.output.damage=220; preview.output.customName.clear(); rejects([&]{validateRepairOutput(preview,"anvil",tool,2,10);});
    rejects([&]{validateRepairInputs("grindstone",tool,tool,1,0);});
    tool.customName.clear(); tool.enchantments.clear(); validateRepairInputs("grindstone",tool,tool,1,0);
    HotbarStack book; book.name="minecraft:enchanted_book"; book.count=1;
    rejects([&]{validateRepairInputs("anvil",tool,book,1,39);});
}

TEST(repair_process_previews_returns_inputs_and_requires_accepted_improved_output) {
    TestWorld world(1); world.floor(0,Blocks::get().stone); test::TestPlayer player;
    HotbarStack tool; tool.name="minecraft:iron_pickaxe"; tool.count=1; tool.damage=160; tool.maxDamage=250;
    tool.enchantments={{15,3}}; tool.customName="Kept name";
    HotbarStack ingots; ingots.name="minecraft:iron_ingot"; ingots.count=4;
    player.inventory[0]=tool; player.inventory[12]=ingots; player.returnRepairInputs=true;
    player.externalSlots={{"anvil_input_items",0,false,{},0},{"anvil_material_items",0,false,{},1}};
    auto output=tool; output.damage=35; player.repairResult={"anvil",output,3,2,true};
    Baritone bot(player,[](const std::string&,bool){}); bot.tick(world.snapshot());
    auto run=[&] { for(int tick=0;tick<150&&bot.repair().isActive();++tick)bot.repair().onTick(false,true); };
    bot.repair().start("anvil",{1,1,0},0,12,2,3,false); run();
    CHECK_MSG(bot.repair().succeeded(),bot.repair().failure());
    CHECK(player.repairRequests==0&&player.countItem(ingots.name)==4&&player.hotbar(0).damage==160&&!player.containerOpen());
    // Recovered material may occupy another free inventory slot.
    int materialSlot=-1; for(int i=0;i<36;++i)if(player.hotbar(i).name==ingots.name&&player.hotbar(i).count>=2)materialSlot=i;
    bot.repair().start("anvil",{1,1,0},0,materialSlot,2,2,true); run();
    CHECK(!bot.repair().succeeded()&&player.repairRequests==0&&player.countItem(ingots.name)==4);
    materialSlot=-1; for(int i=0;i<36;++i)if(player.hotbar(i).name==ingots.name&&player.hotbar(i).count>=2)materialSlot=i;
    player.rejectRepair=true; bot.repair().start("anvil",{1,1,0},0,materialSlot,2,3,true); run();
    CHECK(!bot.repair().succeeded()&&player.repairRequests==1&&player.countItem(ingots.name)==4);
    materialSlot=-1; for(int i=0;i<36;++i)if(player.hotbar(i).name==ingots.name&&player.hotbar(i).count>=2)materialSlot=i;
    player.rejectRepair=false; bot.repair().start("anvil",{1,1,0},0,materialSlot,2,3,true); run();
    CHECK_MSG(bot.repair().succeeded(),bot.repair().failure());
    CHECK(player.repairRequests==2&&player.countItem(ingots.name)==2&&player.hotbar(0).damage==35);
    CHECK(player.hotbar(0).enchantments==tool.enchantments&&player.hotbar(0).customName==tool.customName&&!player.containerOpen());
}

TEST(mending_waits_for_real_durability_progress_and_restores_borrowed_hotbar) {
    TestWorld world(1); world.floor(0,Blocks::get().stone); test::TestPlayer player;
    HotbarStack tool; tool.name="minecraft:diamond_pickaxe"; tool.count=1; tool.damage=90; tool.maxDamage=100; tool.enchantments={{15,4},{26,1}}; tool.customName="Mending tool";
    player.inventory[20]=tool; player.inventory[2]={"minecraft:dirt",3}; player.selected=2;
    Baritone bot(player,[](const std::string&,bool){}); bot.tick(world.snapshot());
    bot.mending().start({0,1,0},20,90,120);
    bot.mending().onTick(false,true); bot.mending().onTick(false,true);
    CHECK(player.inventory[2].name==tool.name&&player.inventory[20].name=="minecraft:dirt");
    // The native main-inventory swap briefly owns an inventory screen. It must
    // settle before that screen is considered an unrelated interruption.
    player.pendingInventory=player.containerOpened=true;
    bot.mending().onTick(false,true); CHECK(bot.mending().isActive());
    player.pendingInventory=player.containerOpened=false;
    for(int tick=0;tick<6;++tick)bot.mending().onTick(false,true);
    CHECK(bot.mending().isActive()&&!bot.mending().succeeded()&&player.inventory[2].damage==90);
    player.inventory[2].damage=9;
    for(int tick=0;tick<20&&bot.mending().isActive();++tick)bot.mending().onTick(false,true);
    CHECK_MSG(bot.mending().succeeded(),bot.mending().failure());
    CHECK(player.selected==2&&player.inventory[2].name=="minecraft:dirt"&&player.inventory[2].count==3);
    CHECK(player.inventory[20].damage==9&&player.inventory[20].customName==tool.customName&&player.inventory[20].enchantments==tool.enchantments);
}

TEST(mending_refuses_missing_enchantment_and_stops_on_damage_or_missing_xp) {
    TestWorld world(1); world.floor(0,Blocks::get().stone); test::TestPlayer player;
    HotbarStack tool; tool.name="minecraft:iron_pickaxe"; tool.count=1; tool.damage=200; tool.maxDamage=250;
    player.inventory[0]=tool;
    Baritone bot(player,[](const std::string&,bool){}); bot.tick(world.snapshot());
    bool refused=false;try{bot.mending().start({0,1,0},0,100,120);}catch(const std::invalid_argument&){refused=true;}
    CHECK(refused&&!bot.mending().isActive());
    player.inventory[0].enchantments={{26,1}};
    bot.mending().start({0,1,0},0,100,120); bot.mending().onTick(false,true); bot.mending().onTick(false,true);
    player.hitpoints=19;bot.mending().onTick(false,true);
    CHECK(!bot.mending().isActive()&&!bot.mending().succeeded()&&player.inventory[0].damage==200);
    player.hitpoints=20;bot.mending().start({0,1,0},0,100,120);
    for(int tick=0;tick<1300&&bot.mending().isActive();++tick)bot.mending().onTick(false,true);
    CHECK(!bot.mending().isActive()&&!bot.mending().succeeded());
    CHECK(bot.mending().failure().find("sixty seconds")!=std::string::npos&&player.inventory[0].damage==200&&player.inventory[0].count==1);
}

TEST(grindstone_repair_combines_only_the_explicit_unenchanted_donor) {
    TestWorld world(1); world.floor(0,Blocks::get().stone); test::TestPlayer player;
    HotbarStack tool; tool.name="minecraft:stone_pickaxe"; tool.count=1; tool.damage=110; tool.maxDamage=131; tool.maxStackSize=1;
    player.inventory[0]=tool; player.inventory[19]=tool; player.inventory[19].damage=100;
    player.externalSlots={{"grindstone_input_items",0,false,{},50},{"grindstone_additional_items",0,false,{},51}}; player.returnRepairInputs=true;
    auto output=tool;output.damage=72;player.repairResult={"grindstone",output,0,1,true};
    Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());
    bot.repair().start("grindstone",{1,1,0},0,19,1,0,true);
    for(int tick=0;tick<100&&bot.repair().isActive();++tick)bot.repair().onTick(false,true);
    CHECK_MSG(bot.repair().succeeded(),bot.repair().failure());
    CHECK(player.repairRequests==1&&player.countItem(tool.name)==1&&player.inventory[0].damage==72&&!player.containerOpen());
}

TEST(production_objective_gathers_replans_crafts_and_preserves_existing_output) {
    SettingsGuard guard; Settings::get().exploreForBlocks=true;
    TestWorld world(1); world.floor(0,Blocks::get().stone);
    test::TestPlayer player; player.inventory[0]={"minecraft:torch",8}; player.inventory[1]={"minecraft:oak_log",1};
    player.recipeOptions={{"recipes","minecraft:oak_planks",0,4},{"recipes","minecraft:stick",1,4},{"recipes","minecraft:torch",2,4}};
    Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());
    bot.produce().start(RecipeBook::vanillaBasics(),{1,1,0},"torch",4);
    for(int i=0;i<500 && !bot.mine().isActive() && bot.produce().isActive();++i){bot.produce().onTick(false,true);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    CHECK(bot.mine().isActive());
    player.inventory[2]={"minecraft:coal",1};
    int handled=0;
    for(int tick=0;tick<500 && bot.produce().isActive();++tick) {
        bot.tick(world.snapshot());
        if(player.craftRequests>handled) {
            ++handled; const auto item=player.lastCraft.item;
            if(item=="minecraft:oak_planks") {player.inventory[1].count=0;player.inventory[10]={item,4};}
            else if(item=="minecraft:stick") {player.inventory[10].count-=2;player.inventory[11]={item,4};}
            else if(item=="minecraft:torch") {--player.inventory[2].count;--player.inventory[11].count;player.inventory[0].count+=4;}
            player.crafting=TransferState::Accepted;
        }
        if(!handled)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK_MSG(bot.produce().succeeded(),bot.produce().failure());
    CHECK(player.countItem("minecraft:torch")==12 && handled==3 && !bot.mine().isActive());
}

TEST(production_objective_refuses_unsupported_inputs_and_cancels_owned_children) {
    SettingsGuard guard; Settings::get().exploreForBlocks=true;
    TestWorld world(1);world.floor(0,Blocks::get().stone);test::TestPlayer player;
    Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());
    bot.produce().start(RecipeBook::vanillaBasics(),{1,1,0},"iron_pickaxe",1);
    for(int i=0;i<500 && bot.produce().isActive();++i){bot.produce().onTick(false,true);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    CHECK(!bot.produce().isActive() && !bot.mine().isActive());
    CHECK(bot.produce().failure().find("iron_ingot")!=std::string::npos && player.craftRequests==0);
    bot.produce().start(RecipeBook::vanillaBasics(),{1,1,0},"torch",4);
    for(int i=0;i<500 && !bot.mine().isActive() && bot.produce().isActive();++i){bot.produce().onTick(false,true);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    CHECK(bot.mine().isActive());
    bot.cancelEverything();CHECK(!bot.produce().isActive() && !bot.mine().isActive());
    player.inventory[0]={"minecraft:diamond_pickaxe",1};player.inventory[0].tool=Tool::Pickaxe;player.inventory[0].silkTouch=true;
    bot.produce().start(RecipeBook::vanillaBasics(),{1,1,0},"torch",4);
    for(int i=0;i<500 && bot.produce().isActive();++i){bot.produce().onTick(false,true);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    CHECK(!bot.produce().isActive() && !bot.mine().isActive() && player.craftRequests==0);
}

TEST(production_objective_restocks_then_delivers_and_respects_deposit_reserves) {
    SettingsGuard guard;TestWorld world(1);world.floor(0,Blocks::get().stone);test::TestPlayer player;
    const BlockPos supply{1,1,0},delivery{2,1,0},table{0,1,1};
    player.inventory[0]={"minecraft:torch",8};
    const auto refill=[&]{player.workstationInventories[supply]={{"container_items",0,false,{"minecraft:coal",1},7},{"container_items",1,false,{"minecraft:oak_log",1},7}};};
    refill();player.workstationInventories[delivery]={{"container_items",0,false,{},7},{"container_items",1,false,{},7}};player.workstationInventories[table]={};
    player.recipeOptions={{"recipes","minecraft:oak_planks",0,4},{"recipes","minecraft:stick",1,4},{"recipes","minecraft:torch",2,4}};
    Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());bot.storage().addLocation("supply",supply);bot.storage().addLocation("delivery",delivery);
    int handled=0;
    const auto run=[&] {
        for(int tick=0;tick<1500 && bot.produce().isActive();++tick) {
            bot.tick(world.snapshot());
            if(player.craftRequests>handled) {
                ++handled;const auto item=player.lastCraft.item;
                if(item=="minecraft:oak_planks") {for(auto& slot:player.inventory)if(slot.name=="minecraft:oak_log" && slot.count){--slot.count;break;}player.inventory[20]={item,4};}
                else if(item=="minecraft:stick") {player.inventory[20].count-=2;player.inventory[21]={item,4};}
                else if(item=="minecraft:torch") {for(auto& slot:player.inventory)if(slot.name=="minecraft:coal" && slot.count){--slot.count;break;}--player.inventory[21].count;player.inventory[0].count+=4;}
                player.crafting=TransferState::Accepted;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    bot.produce().start(RecipeBook::vanillaBasics(),table,"torch",4,"supply","delivery");run();
    CHECK_MSG(bot.produce().succeeded(),bot.produce().failure());CHECK(player.countItem("minecraft:torch")==8 && !bot.mine().isActive());
    CHECK(player.workstationInventories[delivery][0].stack.name=="minecraft:torch" && player.workstationInventories[delivery][0].stack.count==4);
    refill();player.inventory[20]={};player.inventory[21]={};
    bot.loadouts().set("reserve",{"torch",13,13,-1,0});bot.loadouts().activate("reserve");
    bot.produce().start(RecipeBook::vanillaBasics(),table,"torch",4,"supply","delivery");run();
    CHECK(!bot.produce().succeeded() && !bot.produce().isActive() && !bot.produce().failure().empty());
    CHECK(player.countItem("minecraft:torch")==12 && player.workstationInventories[delivery][0].stack.count==4 && !player.containerOpen());
}

TEST(production_objective_smelts_a_missing_crafting_ingredient_and_preserves_reserves) {
    SettingsGuard guard;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    test::TestPlayer player;
    const BlockPos table{1, 1, 0}, furnace{0, 1, 1};
    player.inventory[0] = {"minecraft:raw_iron", 4};
    player.inventory[1] = {"minecraft:coal", 2};
    player.inventory[2] = {"minecraft:stick", 2};
    player.workstationInventories[table] = {};
    player.workstationInventories[furnace] = {{"input", 0, false, {}, 25}, {"fuel", 0, false, {}, 24}, {"output", 0, false, {}, 26}};
    player.recipeOptions = {{"recipes", "minecraft:iron_pickaxe", 0, 1}};
    Baritone bot(player, [](const std::string&, bool) {});
    bot.loadouts().set("reserve", {"raw_iron", 1, 1, -1, 0});
    bot.loadouts().set("reserve", {"coal", 1, 1, -1, 0});
    bot.loadouts().activate("reserve");
    bot.tick(world.snapshot());
    bot.produce().start(RecipeBook::vanillaBasics(), table, "iron_pickaxe", 1, {}, {}, furnace);
    bool cooked = false, crafted = false;
    for (int tick = 0; tick < 1200 && bot.produce().isActive(); ++tick) {
        bot.tick(world.snapshot());
        auto& slots = player.workstationInventories[furnace];
        if (!cooked && slots[0].stack.count == 3 && slots[1].stack.count == 1) {
            slots[0].stack = {};
            slots[1].stack = {};
            slots[2].stack = {"minecraft:iron_ingot", 3};
            cooked = true;
        }
        if (!crafted && player.craftRequests != 0) {
            CHECK(player.lastCraft.item == "minecraft:iron_pickaxe");
            CHECK(player.countItem("minecraft:iron_ingot") == 3);
            for (auto& stack : player.inventory)
                if (stack.name == "minecraft:iron_ingot" || stack.name == "minecraft:stick") stack = {};
            player.inventory[20] = {"minecraft:iron_pickaxe", 1};
            player.crafting = TransferState::Accepted;
            crafted = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK_MSG(bot.produce().succeeded(), bot.produce().failure());
    CHECK(cooked && crafted && player.countItem("minecraft:iron_pickaxe") == 1);
    CHECK(player.countItem("minecraft:raw_iron") == 1 && player.countItem("minecraft:coal") == 1);
}

TEST(production_objective_harvests_a_missing_crop_and_cancels_its_farm_task) {
    SettingsGuard guard;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {});
    bot.tick(world.snapshot());
    bot.produce().start(RecipeBook::vanillaBasics(), {1, 1, 0}, "paper", 3, {}, {}, {}, 8);
    for (int tick = 0; tick < 300 && !bot.farm().isActive() && bot.produce().isActive(); ++tick) {
        bot.produce().onTick(false, true);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(bot.farm().isActive() && !bot.mine().isActive());
    bot.produce().onLostControl();
    CHECK(!bot.produce().isActive() && !bot.farm().isActive());
}

TEST(workflow_templates_capture_absolute_targets_and_load_paused) {
    auto flow=instantiateWorkflow("produce-store",{"table","torch","16","supply","output"},{"test",0},{{"minecraft:torch",8}});
    CHECK(!flow.running() && flow.nodes().size()==2);
    CHECK(flow.nodes()[0].task.kind=="produce" && flow.nodes()[0].task.arguments[2]=="24");
    CHECK(flow.nodes()[1].task.kind=="deposit" && flow.nodes()[1].task.arguments[3]=="8");
    auto restored=Workflow::decode(flow.encode());restored.bind({"test",0});restored.resume({"test",0});
    int dispatch=0;
    for(int i=0;i<4 && restored.running();++i)restored.tick({"test",0},[&](const Task&){++dispatch;return TaskOutcome{TaskStatus::Succeeded,{}};},[](const Task&){return TaskOutcome{};});
    CHECK(restored.complete() && dispatch==2);
    bool refused=false;try{(void)instantiateWorkflow("produce-store",{"table","torch","2304","supply","output"},{"test",0},{{"minecraft:torch",1}});}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
    refused=false;try{(void)instantiateWorkflow("mine-store",{"iron_ore","iron_ingot","8","output"},{"test",0},{});}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
    auto mining=instantiateWorkflow("mine-store",{"coal_ore","coal","8","output"},{"test",0},{});CHECK(mining.nodes()[0].task.kind=="gather");
    auto build=instantiateWorkflow("prepare-build",{"house.mcstructure","0","64","0","supply","stone","64"},{"test",0},{});
    CHECK(build.nodes().size()==3 && build.nodes()[1].task.kind=="placementbuild" && build.nodes()[2].task.kind=="verify");
}

TEST(diagnostic_archive_preserves_existing_files_and_bounds_entries_and_log_tail) {
    TempDir tmp;const auto file=tmp.path/"report.zip";
    writeDiagnosticBundle(file,{{"events.txt","123456789"},{"status.txt","version=test\n"}});
    std::ifstream input(file,std::ios::binary);std::string bytes(std::istreambuf_iterator<char>(input),{});input.close();
    CHECK(bytes.substr(0,4)==std::string("PK\x03\x04",4));
    CHECK(bytes.substr(bytes.size()-22,4)==std::string("PK\x05\x06",4));
    // Standard CRC-32 check vector 123456789 => CBF43926 (little endian).
    CHECK(bytes.substr(14,4)==std::string("\x26\x39\xf4\xcb",4));
    CHECK(bytes.find("123456789")!=std::string::npos);
    bool refused=false;try{writeDiagnosticBundle(file,{{"status.txt","overwrite"}});}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
    refused=false;try{writeDiagnosticBundle(tmp.path/"bad.zip",{{"../outside.txt","data"}});}catch(const std::invalid_argument&){refused=true;}CHECK(refused && !std::filesystem::exists(tmp.path/"bad.zip"));
    {std::ofstream log(tmp.path/"log.txt",std::ios::binary);log<<"before\nrecent\n";}
    CHECK(diagnosticFileTail(tmp.path/"log.txt",7)=="recent\n");
    CHECK(diagnosticFileTail(tmp.path/"missing.txt",7)=="File is not present.\n");
}

TEST(imported_recipe_catalog_supports_more_than_starter_size_and_refuses_truncation) {
    TempDir tmp;RecipeBook book;
    for(int i=0;i<512;++i)book.set({"item_"+std::to_string(i),1,{{{"dirt"},1}}});
    const auto file=tmp.path/"imported.txt";book.save(file);RecipeBook restored;restored.load(file);
    CHECK(restored.recipes().size()==512 && restored.plan("item_511",1,{{"dirt",1}}).ready());
    {std::ofstream bad(file);bad<<"BARITONE_RECIPES 1\n\"torch\" 4 1 1 1";}
    bool refused=false;try{restored.load(file);}catch(const std::invalid_argument&){refused=true;}CHECK(refused && restored.recipes().size()==512);
}

TEST(loaded_recipe_catalog_keeps_the_builtin_basics) {
    TempDir tmp;RecipeBook imported;
    imported.set({"minecraft:glass",1,{{{"minecraft:sand"},1}}});
    const auto file=tmp.path/"imported.txt";imported.save(file);
    RecipeBook book=RecipeBook::vanillaBasics();
    book.load(file);
    CHECK(book.recipes().contains("minecraft:glass"));        // from the file
    CHECK(book.recipes().contains("minecraft:stick"));        // builtin basic kept
    CHECK(book.plan("stick",1,{{"minecraft:oak_planks",2}}).ready());
}

TEST(manual_build_hints_skip_matching_protected_unloaded_and_unsupported_blocks) {
    TestWorld world(1);world.floor(0,Blocks::get().stone);SchematicWorkspace work;
    work.load("guide",std::make_shared<FillSchematic>(BlockPos{2,1,1},DesiredBlock::block("minecraft:stone")),{2,1,0});
    auto hint=nextBuildHint(work,*world.snapshot(),{0,1,0});CHECK((hint && hint->position==BlockPos{2,1,0} && hint->item=="minecraft:stone"));
    world.set(2,1,0,Blocks::get().stone);hint=nextBuildHint(work,*world.snapshot(),{0,1,0});CHECK((hint && hint->position==BlockPos{3,1,0}));
    auto policy=std::make_shared<ProtectionPolicy>();policy->add({"protected",{{3,1,0},{3,1,0}},ProtectionPolicy::Both});world.snapshot()->setProtection(policy);
    CHECK(!nextBuildHint(work,*world.snapshot(),{0,1,0}));
    world.snapshot()->setProtection({});work.move({30,1,0});CHECK(!nextBuildHint(work,*world.snapshot(),{30,1,0}));
    auto block=DesiredBlock::block("minecraft:observer");block.states={{"facing_direction","2"}};
    work.load("technical",std::make_shared<FillSchematic>(BlockPos{1,1,1},block),{2,1,0});world.set(2,1,0,Blocks::get().air);
    CHECK(!nextBuildHint(work,*world.snapshot(),{0,1,0}));
}

TEST(technical_audit_reports_unplaceable_states_and_block_entities_with_bounded_output) {
    auto observer=DesiredBlock::block("minecraft:observer");observer.states={{"facing_direction","2"}};
    auto sign=DesiredBlock::block("minecraft:oak_wall_sign");
    StaticSchematic source({3,1,1},{observer,DesiredBlock::block("minecraft:stone"),sign},{0,1,2});
    const auto result=auditTechnicalPlacement(source,{10,64,20});
    CHECK(result.cells==3 && result.technical==1 && result.stateChecks==1 && result.issues.size()==3);
    CHECK((result.issues[0].position==BlockPos{10,64,20} && result.issues[1].reason.find("facing_direction")!=std::string::npos));
    FillSchematic many({1024,1,1},observer);const auto capped=auditTechnicalPlacement(many,{});CHECK(capped.truncated && capped.issues.size()==512 && capped.cells==1024);
}

TEST(road_preview_connects_endpoints_clears_headroom_and_bounds_grade_and_materials) {
    const auto road=planRoad({-8,1,-4},{8,3,4},3,"cobblestone",8);
    CHECK(road.paving>0 && road.lights>0 && road.schematic->restrictOutside());
    auto at=[&](BlockPos world){auto p=world-road.origin;return road.schematic->desired(p.x,p.y,p.z,BlockProps{});};
    CHECK(at({-8,1,-4}).name=="minecraft:cobblestone" && at({8,3,4}).name=="minecraft:cobblestone");
    CHECK(at({8,4,4}).kind==DesiredBlock::Kind::Air && at({8,5,4}).kind==DesiredBlock::Kind::Air);
    bool refused=false;try{(void)planRoad({0,1,0},{4,4,0},3,"stone");}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
    refused=false;try{(void)planRoad({0,1,0},{8,1,0},2,"stone");}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
    refused=false;try{(void)planRoad({0,1,0},{8,1,0},3,"sand");}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
    TestWorld world(2);world.floor(0,Blocks::get().stone);const auto bridge=planRoad({0,3,0},{8,3,0},3,"stone");
    ConstructionPlan foundations;foundations.start(bridge.schematic,bridge.origin,"minecraft:cobblestone",8,true);
    while(!foundations.step(*world.snapshot())){}
    CHECK_MSG(foundations.ready() && foundations.failure().empty(),foundations.failure());CHECK(!foundations.supports().empty());
}

TEST(construction_checkpoint_preserves_support_cleanup_and_recovery_checks_current_protection) {
    SettingsGuard guard;TestWorld world(1);world.floor(0,Blocks::get().stone);ConstructionPlan plan;
    plan.start(std::make_shared<FillSchematic>(BlockPos{1,1,1},DesiredBlock::block("minecraft:stone")),{2,3,0},"minecraft:cobblestone",8,false);
    while(!plan.step(*world.snapshot())){}
    CHECK(plan.ready() && plan.supports().size()==2);
    auto restored=ConstructionPlan::recover(plan.checkpoint({"world",0},1));
    CHECK((restored.identity==WorldIdentity{"world",0} && restored.phase==1 && restored.plan.supports().size()==2));
    BlockProps support;support.name="minecraft:cobblestone";
    auto cleanup=restored.plan.phase(2);CHECK(cleanup->desired(0,0,0,support).kind==DesiredBlock::Kind::Air);
    BlockProps changed;changed.name="minecraft:glass";CHECK(cleanup->desired(0,0,0,changed).kind==DesiredBlock::Kind::Any);
    bool refused=false;try{(void)ConstructionPlan::recover(plan.checkpoint({"world",0},0)+"junk");}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
    auto policy=std::make_shared<ProtectionPolicy>();policy->add({"new protection",{{2,1,0},{2,3,0}},ProtectionPolicy::Both});world.snapshot()->setProtection(policy);
    test::TestPlayer player;Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());bot.construction().resume(std::move(restored));
    bot.construction().onTick(false,true);CHECK(!bot.construction().isActive() && !bot.builder().isActive());
    auto wrongDimension=ConstructionPlan::recover(plan.checkpoint({"world",1},0));
    refused=false;try{bot.construction().resume(std::move(wrongDimension));}catch(const std::invalid_argument&){refused=true;}CHECK(refused && !bot.construction().isActive());
    refused=false;try{bot.construction().resume({});}catch(const std::invalid_argument&){refused=true;}CHECK(refused && !bot.construction().isActive());
}

TEST(construction_waits_for_its_own_checkpoint_before_enabling_builder) {
    SettingsGuard guard;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    test::TestPlayer player;
    Baritone bot(player, [](const std::string&, bool) {});
    bot.tick(world.snapshot());
    auto& process = bot.construction();
    auto source = std::make_shared<FillSchematic>(BlockPos{1, 1, 1}, DesiredBlock::block("minecraft:stone"));
    process.start(source, {2, 3, 0}, "minecraft:cobblestone", 8, false, true);

    const auto waiting = process.onTick(false, true);
    CHECK(waiting && waiting->type == PathingCommandType::RequestPause && process.journalPlan());
    CHECK(!bot.builder().isActive());
    process.checkpointWritten(process.session() - 1, process.phase());
    process.checkpointWritten(process.session(), process.phase() + 1);
    process.onTick(false, true);
    CHECK(!bot.builder().isActive());

    process.checkpointFailed(process.session());
    process.onTick(false, true);
    CHECK(!process.isActive() && !bot.builder().isActive());

    process.start(source, {2, 3, 0}, "minecraft:cobblestone", 8, false, true);
    process.onTick(false, true);
    auto restored = ConstructionPlan::recover(process.journalPlan()->checkpoint({"world", 0}, 0));
    process.onLostControl();
    process.resume(std::move(restored));
    process.onTick(false, true);
    CHECK(!bot.builder().isActive());
    process.checkpointWritten(process.session(), process.phase());
    process.onTick(false, true);
    CHECK(bot.builder().isActive());
}

TEST(path_preview_reports_required_changes_and_nearby_hazards) {
    SettingsGuard guard;
    TestWorld world(1);
    world.floor(0, Blocks::get().stone);
    world.set(1, 1, 0, Blocks::get().stone);
    world.set(2, 0, 0, Blocks::get().air);
    world.set(1, 1, 1, Blocks::get().lava);
    const BlockPos start{0, 1, 0}, blocked{1, 1, 0}, gap{2, 1, 0};
    auto path = Path::fromParts({start, blocked, gap},
        {{MovementType::Traverse, start, blocked, 4.0, true}, {MovementType::Traverse, blocked, gap, 4.0, false}},
        std::make_shared<GoalBlock>(gap), 2);
    CalculationContext context(world.snapshot(), {}, false);
    auto preview = describePath(path, context);
    CHECK(preview.path == path);
    CHECK(preview.toBreak == std::vector<BlockPos>{blocked});
    CHECK(preview.toPlace == std::vector<BlockPos>{gap.below()});
    CHECK((preview.hazards == std::vector<BlockPos>{{1, 1, 1}}));
    CHECK(preview.cachedMoves == 1 && preview.largestDrop == 0);
}

TEST(map_frames_distinguish_unknown_loaded_and_visited_without_loading_cache_regions) {
    TestWorld world(1);auto frame=surveyMap(*world.snapshot(),{"test",0},{0,1,0});
    CHECK(frame.chunks.size()==625 && std::ranges::count(frame.chunks,'2')==4 && std::ranges::count(frame.chunks,'1')==0);
    auto mutableWorld=std::const_pointer_cast<WorldSnapshot>(world.snapshot());mutableWorld->remove(0,0);
    frame=surveyMap(*world.snapshot(),{"test",0},{0,1,0});CHECK(frame.chunks[12*25+12]=='1');
    frame.markers.push_back({'S',"supplies",{4,1,0}});frame.path={{0,1,0},{1,1,0}};frame.zones.push_back({{5,0,0},{6,3,2}});
    auto decoded=MapFrame::decode(frame.encode());CHECK(decoded.identity==frame.identity && decoded.markers[0].label=="supplies" && decoded.zones.size()==1);
    bool refused=false;try{(void)MapFrame::decode(frame.encode()+"junk");}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
    frame.markers[0].label=std::string(49,'x');refused=false;try{(void)frame.encode();}catch(const std::invalid_argument&){refused=true;}CHECK(refused);
}

TEST(furnace_pool_loads_multiple_stations_before_collecting_and_returns_unused_fuel) {
    TestWorld world(1);world.floor(0,Blocks::get().stone);test::TestPlayer player;
    player.inventory[0]={"minecraft:raw_iron",32};player.inventory[0].stackKey="raw iron";
    player.inventory[1]={"minecraft:coal",4};player.inventory[1].stackKey="coal";
    const std::vector<ContainerSlot> empty={{"input",0,false,{},25},{"fuel",0,false,{},24},{"output",0,false,{},26}};
    player.workstationInventories[{1,1,0}]=empty;player.workstationInventories[{2,1,0}]=empty;
    Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());
    bot.workshop().start({{1,1,0},{2,1,0}},"raw_iron","iron_ingot",32,"coal",4);
    bool cooked=false;
    for(int tick=0;tick<1000 && bot.workshop().isActive();++tick) {
        bot.workshop().onTick(false,true);
        const bool loaded=std::ranges::all_of(player.workstationInventories,[](const auto& entry){return entry.second[0].stack.count==16 && entry.second[1].stack.count==2;});
        if(!cooked && loaded) {
            cooked=true;
            for(auto& [pos,slots]:player.workstationInventories){slots[0].stack={};slots[1].stack.count=1;slots[2].stack={"minecraft:iron_ingot",16};}
        }
    }
    CHECK_MSG(bot.workshop().succeeded(),bot.workshop().failure());CHECK(cooked && player.countItem("minecraft:iron_ingot")==32 && player.countItem("minecraft:raw_iron")==0 && player.countItem("minecraft:coal")==2);
    CHECK(!player.containerOpen());
}

TEST(furnace_pool_refuses_occupied_stations_and_never_retries_a_rejected_transfer) {
    TestWorld world(1);world.floor(0,Blocks::get().stone);test::TestPlayer player;
    player.inventory[0]={"minecraft:raw_iron",8};player.inventory[1]={"minecraft:coal",1};
    player.externalSlots={{"input",0,false,{"minecraft:sand",1},25},{"fuel",0,false,{},24},{"output",0,false,{},26}};
    Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());
    bot.workshop().start({{1,1,0}},"raw_iron","iron_ingot",8,"coal",1);
    for(int i=0;i<10 && bot.workshop().isActive();++i)bot.workshop().onTick(false,true);
    CHECK(!bot.workshop().succeeded() && player.transferRequests==0 && player.countItem("minecraft:raw_iron")==8);
    player.externalSlots[0].stack={};player.rejectTransfer=true;
    bot.workshop().start({{1,1,0}},"raw_iron","iron_ingot",8,"coal",1);
    for(int i=0;i<20 && bot.workshop().isActive();++i)bot.workshop().onTick(false,true);
    CHECK(!bot.workshop().succeeded() && player.transferRequests==1 && player.countItem("minecraft:raw_iron")==8 && player.countItem("minecraft:coal")==1);
}

TEST(furnace_pool_does_not_resend_an_unconfirmed_inventory_request) {
    struct UnconfirmedPlayer: test::TestPlayer {
        bool transferContainerItem(const ContainerSlot&,const ContainerSlot&,int) override {++transferRequests;transfer=TransferState::Pending;return true;}
    } player;
    TestWorld world(1);world.floor(0,Blocks::get().stone);player.inventory[0]={"minecraft:raw_iron",8};player.inventory[1]={"minecraft:coal",1};
    player.externalSlots={{"input",0,false,{},25},{"fuel",0,false,{},24},{"output",0,false,{},26}};
    Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());bot.workshop().start({{1,1,0}},"raw_iron","iron_ingot",8,"coal",1);
    for(int tick=0;tick<200 && bot.workshop().isActive();++tick)bot.workshop().onTick(false,true);
    CHECK(!bot.workshop().isActive() && !bot.workshop().succeeded() && player.transferRequests==1 && player.countItem("minecraft:raw_iron")==8 && player.countItem("minecraft:coal")==1);
}

TEST(specialized_harvest_keeps_base_stems_even_when_generic_replanting_is_disabled) {
    SettingsGuard guard;Settings::get().replantCrops=false;Settings::get().farmUsingSelection=false;
    TestWorld world(1);world.floor(0,Blocks::get().stone);BlockProps reeds;reeds.name="minecraft:reeds";reeds.collides=false;reeds.hardness=0;
    const auto state=BlockRegistry::get().add(reeds);world.set(2,1,0,state);world.set(2,2,0,state);world.set(3,1,0,state);world.set(3,2,0,state);
    test::TestPlayer player;player.feet={10.5,1,0.5};player.inventory[0]={"minecraft:sugar_cane",8};
    Baritone bot(player,[](const std::string&,bool){});bot.tick(world.snapshot());bot.selections().add({{2,1,0},{2,2,0}});
    bot.farm().harvest("sugar_cane",4,16,{2,1,0});
    std::shared_ptr<const GoalComposite> goals;
    for(int i=0;i<500 && !goals && bot.farm().isActive();++i){const auto command=bot.farm().onTick(false,true);if(command && command->goal)goals=std::dynamic_pointer_cast<const GoalComposite>(command->goal);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    CHECK(goals && goals->goals().size()==1);const auto target=std::dynamic_pointer_cast<const GoalBreak>(goals->goals().front());CHECK((target && target->pos()==BlockPos{2,2,0}));
    player.inventory[0].count=12;bot.farm().onTick(false,true);CHECK(bot.farm().succeeded() && !bot.farm().isActive());
    CHECK(FarmProcess::cropDrop("melon")=="minecraft:melon_slice");
    const auto flow=instantiateWorkflow("harvest-store",{"melon","16","output","16"},{"test",0},{{"minecraft:melon_slice",3}});
    CHECK(flow.nodes()[0].task.kind=="harvest" && flow.nodes()[0].task.arguments[1]=="19" && flow.nodes()[1].task.arguments[3]=="3");
}

TEST(performance_random_terrain) {
    const Blocks& b = Blocks::get();
    TestWorld w(8);  // 256x256
    std::mt19937 rng(42);
    std::uniform_int_distribution<int> h(0, 4);
    for (int x = -128; x < 128; ++x)
        for (int z = -128; z < 128; ++z) {
            int height = h(rng) == 0 ? 2 : 1;
            w.fill(x, -3, z, x, height - 1, z, b.dirt);
        }
    auto start = std::chrono::steady_clock::now();
    auto r = findPath(w, {-100, 3, -100}, std::make_shared<GoalXZ>(100, 100), true, 4000);
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("      random terrain: %s in %.0f ms, %d nodes (%.0f nodes/s)\n",
                r.type == PathResultType::SuccessToGoal ? "goal reached" : "segment", ms,
                r.path ? r.path->numNodesConsidered() : 0, r.path ? r.path->numNodesConsidered() / ms * 1000 : 0);
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
}

}  // namespace


// Dev tool, skipped unless BARITONE_TERRAIN names a #terrain dump file: replays a path
// problem found in game. BARITONE_GOAL="x y z" (default: none, only lists the moves from
// the start). Example (PowerShell):
//   $env:BARITONE_TERRAIN="...	errain_56_-33_8.txt"; $env:BARITONE_GOAL="60 -22 4"; baritone_tests.exe
TEST(dev_replay_terrain_dump) {
    const char* file = std::getenv("BARITONE_TERRAIN");
    if (!file || !*file) return;
    std::ifstream in(file);
    CHECK_MSG(in.good(), std::string("cannot open ") + file);
    if (!in) return;
    const TerrainDump dump = readTerrainDump(in);
    auto world = buildTerrainWorld(dump);
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    BlockPos start{static_cast<int>(std::floor(dump.player.x)), static_cast<int>(std::floor(dump.player.y + 0.01)),
                   static_cast<int>(std::floor(dump.player.z))};
    if (const char* from = std::getenv("BARITONE_START"); from && *from) std::istringstream(from) >> start.x >> start.y >> start.z;
    std::printf("      %zu states, %zu blocks, start %s\n", dump.states.size(), dump.blocks.size(), std::format("{}", start).c_str());
    CalculationContext probe(world, PlayerAbilities{}, false);
    MoveResult res;
    for (const auto& move : allMoves()) {
        res.reset();
        move.apply(move, probe, start.x, start.y, start.z, res);
        if (res.cost < costs::COST_INF)
            std::printf("        %s -> %d %d %d cost %.2f\n", move.name, res.x, res.y, res.z, res.cost);
    }
    // BARITONE_SWEEP="x0 x1 z0 z1": which standing places above the start can be reached
    if (const char* sweep = std::getenv("BARITONE_SWEEP"); sweep && *sweep) {
        int x0, x1, z0, z1;
        std::istringstream(sweep) >> x0 >> x1 >> z0 >> z1;
        for (int y = start.y + 1; y <= dump.max.y - 2; ++y)
            for (int x = x0; x <= x1; ++x)
                for (int z = z0; z <= z1; ++z) {
                    if (!probe.props(x, y - 1, z).collides || probe.props(x, y, z).collides || probe.props(x, y + 1, z).collides) continue;
                    AStarPathFinder finder(start, std::make_shared<GoalBlock>(x, y, z),
                                           std::make_unique<CalculationContext>(world, PlayerAbilities{}, true), Favoring{});
                    const auto result = finder.calculate(300, 600);
                    std::printf("        %s %d %d %d on %s\n", result.type == PathResultType::SuccessToGoal ? "R" : "-", x, y, z,
                                probe.props(x, y - 1, z).name.c_str());
                }
        return;
    }
    const char* goalText = std::getenv("BARITONE_GOAL");
    if (!goalText || !*goalText) return;
    BlockPos goal;
    std::istringstream(goalText) >> goal.x >> goal.y >> goal.z;
    AStarPathFinder finder(start, std::make_shared<GoalBlock>(goal), std::make_unique<CalculationContext>(world, PlayerAbilities{}, true),
                           Favoring{});
    auto result = finder.calculate(4000, 8000);
    std::printf("      result %d, %d nodes: %s\n", static_cast<int>(result.type), result.nodes, describe(result).c_str());
}
// Runs a #goto with the simulated player: the bot plans, the simulation applies its keys.
struct SimRun {
    bool arrived = false, fell = false;
    int ticks = 0;
    Vec3d end;
    std::vector<std::string> messages;
    std::vector<Vec3d> trace;          // feet after each tick
    std::vector<std::string> inputs;   // the bot's keys and yaw at each tick
    std::string describe() const {
        std::string out = std::format("{} after {} ticks at {:.2f} {:.2f} {:.2f}", arrived ? "arrived" : fell ? "fell" : "stopped",
                                      ticks, end.x, end.y, end.z);
        for (const auto& m : messages) out += "\n          " + m;
        return out;
    }
};

SimRun simulateGoto(std::shared_ptr<const WorldSnapshot> world, Vec3d start, BlockPos goal, int maxTicks = 3000) {
    SettingsGuard guard;
    Settings::get().chatDebug = true;
    test::SimPlayer player(world);
    player.feet = start;
    player.grounded = true;
    SimRun run;
    Baritone bot(player, [&](const std::string& message, bool) { run.messages.push_back(std::format("[{}] {}", player.ticks, message)); });
    bot.tick(world);
    bot.customGoal().setGoalAndPath(std::make_shared<GoalBlock>(goal));
    const bool goalInLadder = BlockStateInterface(world).props(goal.x, goal.y, goal.z).type == BlockType::Ladder;
    for (int tick = 0; tick < maxTicks; ++tick) {
        // the path is calculated on its own thread: give it the time it would have in game
        for (int wait = 0; wait < 200 && bot.pathing().hasInProgress() && !bot.pathing().isPathing(); ++wait)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        bot.tick(world);
        const MovementState& out = bot.controls();
        std::string keys;
        static constexpr const char* names[] = {"F", "B", "L", "R", "click", "use", "J", "S", "Spr"};
        for (int i = 0; i < static_cast<int>(Input::Count); ++i)
            if (out.inputs.test(i)) keys += std::string(names[i]) + " ";
        if (out.target.rotation) keys += std::format("yaw {:.0f} ", out.target.rotation->yaw);
        keys += bot.pathing().debugState();
        run.inputs.push_back(keys);
        player.step(out);
        // a goal in a ladder that only holds us while the bot sneaks counts once the feet are in it
        if (std::ranges::any_of(run.messages, [](const std::string& m) { return m.contains("Arrived!"); }) ||
            goalInLadder && BlockPos{static_cast<int>(std::floor(player.feet.x)), static_cast<int>(std::floor(player.feet.y + 0.1251)),
                     static_cast<int>(std::floor(player.feet.z))} == goal) {
            run.arrived = true;
            break;
        }
        if (player.feet.y < start.y - 12 && player.feet.y < goal.y - 12) {
            run.fell = true;
            break;
        }
        if (!bot.customGoal().isActive()) break;
    }
    run.ticks = player.ticks;
    run.end = player.feet;
    run.trace = player.trace;
    bot.cancelEverything();
    return run;
}

// Dev tool, skipped unless BARITONE_SIMULATE is set: plays BARITONE_GOAL from BARITONE_START
// (or the dump's player) on the BARITONE_TERRAIN dump with the simulated player.
TEST(dev_simulate_terrain_dump) {
    const char* file = std::getenv("BARITONE_TERRAIN");
    const char* enabled = std::getenv("BARITONE_SIMULATE");
    const char* goalText = std::getenv("BARITONE_GOAL");
    if (!file || !*file || !enabled || !*enabled || !goalText || !*goalText) return;
    std::ifstream in(file);
    const TerrainDump dump = readTerrainDump(in);
    auto world = buildTerrainWorld(dump);
    Vec3d start = dump.player;
    if (const char* from = std::getenv("BARITONE_START"); from && *from) {
        BlockPos p;
        std::istringstream(from) >> p.x >> p.y >> p.z;
        start = {p.x + 0.5, static_cast<double>(p.y), p.z + 0.5};
    }
    BlockPos goal;
    std::istringstream(goalText) >> goal.x >> goal.y >> goal.z;
    SettingsGuard guard;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const SimRun run = simulateGoto(world, start, goal, 6000);
    std::printf("      %s\n", run.describe().c_str());
    if (const char* trace = std::getenv("BARITONE_TRACE"); trace && *trace) {
        int from = 0, count = 120;
        std::istringstream(trace) >> from >> count;
        for (std::size_t i = from; i < run.trace.size() && i < static_cast<std::size_t>(from + count); ++i)
            std::printf("        t%zu %.3f %.3f %.3f %s\n", i + 1, run.trace[i].x, run.trace[i].y, run.trace[i].z, run.inputs[i].c_str());
    }
}

TEST(momentum_jump_clears_a_four_block_gap) {
    // Dean's Terrible Towers: a 4 block gap at the end of a one block wide strip. A sprint jump
    // from the ground falls just short; a hop on the run-up first gives the speed for it.
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(0, 0, 0, 0, 0, 6, b.stone);  // run-up z 0..5, takeoff block z 6
    w.set(0, 0, 11, b.stone);           // 4 blocks of air, then the landing block
    CalculationContext ctx(w.snapshot(), {}, true);
    const auto jump = movement_costs::momentumJump(ctx, {0, 1, 6}, {0, 1, 11});
    CHECK(jump && jump->runUp == 6);
    auto r = findPath(w, {0, 1, 3}, std::make_shared<GoalBlock>(0, 1, 11));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::MomentumJump), describe(r));
    const SimRun run = simulateGoto(w.snapshot(), {0.5, 1, 3.5}, {0, 1, 11});
    CHECK_MSG(run.arrived, run.describe());

    // The hop needs headroom and at least four clear blocks behind takeoff.
    TestWorld low = w;
    low.set(0, 4, 3, b.stone);
    CalculationContext lowCtx(low.snapshot(), {}, true);
    CHECK(!movement_costs::momentumJump(lowCtx, {0, 1, 6}, {0, 1, 11}));
    TestWorld shortRun;
    shortRun.fill(0, 0, 2, 0, 0, 6, b.stone);
    shortRun.set(0, 0, 11, b.stone);
    CalculationContext shortCtx(shortRun.snapshot(), {}, true);
    const auto shortJump = movement_costs::momentumJump(shortCtx, {0, 1, 6}, {0, 1, 11});
    CHECK(shortJump && shortJump->runUp == 4);
    const auto shortFlight = simulateGoto(shortRun.snapshot(), {0.5, 1, 6.5}, {0, 1, 11});
    CHECK_MSG(shortFlight.arrived, shortFlight.describe());
    // Reproduce losing horizontal momentum against a side wall during the first hop.
    test::SimPlayer player(shortRun.snapshot());
    player.feet = {0.5, 1, 6.5};
    player.grounded = true;
    InventoryBehavior inventory(player);
    ExecContext exec{player, shortCtx, inventory, {0, 1, 6}};
    auto move = Movement::create({MovementType::MomentumJump, {0, 1, 6}, {0, 1, 11}, 80, true});
    bool tookOff = false, brakedOnLanding = false;
    for (int tick = 0; tick < 250 && !brakedOnLanding; ++tick) {
        move->update(exec);
        const auto& out = move->state();
        if (tookOff && player.grounded) {
            brakedOnLanding = out.input(Input::Sneak) && out.input(Input::MoveBack) && !out.input(Input::Jump);
            break;
        }
        player.step(out);
        if (!player.grounded && out.input(Input::Jump)) tookOff = true;
        if (tookOff && !player.grounded) player.motion.z = 0.;
    }
    CHECK(tookOff && brakedOnLanding);
    shortRun.set(0, 0, 2, b.air);
    CalculationContext tooShort(shortRun.snapshot(), {}, true);
    CHECK(!movement_costs::momentumJump(tooShort, {0, 1, 6}, {0, 1, 11}));
}

TEST(simulated_climb_up_a_ladder_zigzag_on_one_wall) {
    // single ladders 2 apart and 2 up on one wall: climb one, take off from the outer edge of
    // its top (the body has to pass beside the next one's plate) and jump into the next
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    const StateId north = testLadder("2");  // hangs on the block south of it
    TestWorld w;
    w.fill(-1, 0, -2, 3, 0, 0, b.stone);  // the floor
    w.fill(-1, 0, 1, 3, 12, 1, b.stone);  // the wall
    w.set(0, 1, 0, north);
    w.set(2, 3, 0, north);
    w.set(0, 5, 0, north);
    w.set(2, 7, 0, north);
    const SimRun run = simulateGoto(w.snapshot(), {0.5, 1, -0.5}, {2, 8, 0});
    CHECK_MSG(run.arrived, run.describe());
    CHECK_MSG(run.end.y > 7.9, run.describe());
}

TEST(simulated_jump_from_a_ladder_top_onto_its_block) {
    // the end of the spiral: from the top of a ladder onto the block it hangs on. Above the
    // ladder's cell the Bedrock client takes the jump for a climb: take off from the end of
    // the plate, the feet past the cell
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(-2, 0, -2, 2, 0, 2, b.stone);  // the floor
    w.fill(1, 1, 0, 1, 3, 0, b.stone);    // the pillar, its top at 4
    w.set(0, 1, 0, testLadder("4"));      // hangs on the block east of it
    w.set(0, 2, 0, testLadder("4"));
    const SimRun run = simulateGoto(w.snapshot(), {-1.5, 1, 0.5}, {1, 4, 0});
    CHECK_MSG(run.arrived, run.describe());
    CHECK_MSG(run.end.y > 3.9, run.describe());
}

TEST(parkour_jumps_down_over_a_gap) {
    // Dean's Terrible Towers (60 6 12 -> 58 5 12): a one block gap with the landing a block
    // lower. Walking off the edge falls into the gap, and Baritone has no jump that goes down.
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    TestWorld w;
    w.fill(-2, 0, 0, 0, 0, 0, b.stone);  // the upper ledge, its edge at x 1
    w.fill(2, -1, 0, 4, -1, 0, b.stone);  // the lower one past a gap
    auto r = findPath(w, {-1, 1, 0}, std::make_shared<GoalBlock>(3, 0, 0));
    CHECK_MSG(r.type == PathResultType::SuccessToGoal, describe(r));
    CHECK_MSG(uses(r, MovementType::Parkour), describe(r));
    const SimRun run = simulateGoto(w.snapshot(), {-0.5, 1, 0.5}, {3, 0, 0});
    CHECK_MSG(run.arrived, run.describe());

    // a step down onto the next block is a descend, not a jump
    TestWorld steps;
    steps.fill(-2, 0, 0, 0, 0, 0, b.stone);
    steps.fill(1, -1, 0, 4, -1, 0, b.stone);
    CalculationContext ctx(steps.snapshot(), {}, true);
    CHECK(!movement_costs::parkourJump(ctx, {0, 1, 0}, {2, 0, 0}));
}

TEST(simulated_climb_up_a_staircase_of_ladders) {
    // Dean's Terrible Towers near 58 18 7: single ladders on one wall, each one along and one up.
    // The next one's plate stands beside the top of each: no jump from there (the takeoff could
    // not leave the ladder's cell). Climb from inside and step across at the top.
    SettingsGuard guard;
    Settings::get().allowParkour = true;
    Settings::get().allowBreak = false;
    Settings::get().allowPlace = false;
    const Blocks& b = Blocks::get();
    const StateId north = testLadder("3");  // hangs on the block north of it
    TestWorld w;
    w.fill(-2, 0, -1, 5, 6, -1, b.stone);  // the wall
    w.set(3, 1, 0, north);
    w.set(2, 2, 0, north);
    w.set(1, 3, 0, north);
    w.fill(-2, 3, 0, 0, 3, 0, b.stone);  // a ledge to finish on, past the last one
    CalculationContext ctx(w.snapshot(), {}, true);
    CHECK(movement_costs::ladderHop(ctx, {3, 2, 0}, {1, 3, 0}) >= costs::COST_INF);  // plate in the way
    CHECK(movement_costs::ladderShimmy(ctx, {3, 1, 0}, {2, 2, 0}) < costs::COST_INF);
    const SimRun run = simulateGoto(w.snapshot(), {3.5, 2, 0.5}, {-1, 4, 0});  // from the first top
    CHECK_MSG(run.arrived, run.describe());
}

std::string memoryProbeSelfTest();  // MemoryProbeTest.cpp: needs Windows.h, kept out of this file
TEST(memory_probe_rejects_unmapped_and_keeps_guard_pages) {
    const std::string failure = memoryProbeSelfTest();
    CHECK_MSG(failure.empty(), failure);
}

int main(int argc, char** argv) {
    std::string filter;
    if (argc == 3 && std::string_view(argv[1]) == "--filter") filter = argv[2];
    else if (argc != 1) { std::printf("Usage: baritone_tests [--filter substring]\n"); return 2; }
    Blocks::get();
    int failed = 0;
    std::size_t executed = 0;
    for (const TestCase& t : tests()) {
        if (!filter.empty() && std::string_view(t.name).find(filter) == std::string_view::npos) continue;
        ++executed;
        try {
            t.fn();
            std::printf("  PASS  %s\n", t.name);
        } catch (const Failure& f) {
            std::printf("  FAIL  %s\n        %s\n", t.name, f.message.c_str());
            failed++;
        } catch (const std::exception& e) {
            std::printf("  FAIL  %s (exception: %s)\n", t.name, e.what());
            failed++;
        }
    }
    std::printf("\n%zu tests, %d failed\n", executed, failed);
    return executed && failed == 0 ? 0 : 1;
}

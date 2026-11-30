#include "baritone/pathing/movement/CalculationContext.h"

#include <limits>
#include <algorithm>

#include "baritone/Settings.h"

namespace baritone {

namespace {

std::unordered_set<std::string> toSet(const BlockList& list) {
    return {list.begin(), list.end()};
}

// Vanilla break speed with bare hands: 1/(hardness*30) per tick if harvestable,
// 1/(hardness*100) otherwise.
double handBreakSpeed(const BlockProps& block) {
    if (block.hardness < 0 || block.unbreakable) return 0;
    if (block.hardness == 0) return std::numeric_limits<double>::infinity();
    return 1.0 / (block.hardness * (block.requiresTool ? 100.0 : 30.0));
}

}  // namespace

CalculationContext::CalculationContext(std::shared_ptr<const WorldSnapshot> world, PlayerAbilities abilities, bool)
    : bsi(std::move(world)), breakSpeed_(std::move(abilities.breakSpeed)) {
    const Settings& s = Settings::get();
    protection = bsi.world().protection();
    hasWaterBucket = s.allowWaterBucketFall && abilities.hasWaterBucket && bsi.world().dimension() != 1;
    hasThrowaway = s.allowPlace && abilities.hasThrowaway;
    canSprint = s.allowSprint && abilities.foodLevel > 6;
    frostWalker = abilities.frostWalker;
    placeBlockCost = s.blockPlacementPenalty;
    allowBreak = s.allowBreak;
    allowPlace = s.allowPlace;
    allowPlaceInFluidsSource = s.allowPlaceInFluidsSource;
    allowPlaceInFluidsFlow = s.allowPlaceInFluidsFlow;
    allowBreakAnyway = toSet(s.allowBreakAnyway);
    allowParkour = s.allowParkour;
    allowParkourPlace = s.allowParkourPlace;
    allowJumpAtBuildLimit = s.allowJumpAtBuildLimit || s.allowJumpAt256;
    allowWalkOnMagmaBlocks = s.allowWalkOnMagmaBlocks;
    allowParkourAscend = s.allowParkourAscend;
    assumeWalkOnWater = s.assumeWalkOnWater;
    assumeWalkOnLava = s.assumeWalkOnLava;
    allowFallIntoLava = s.allowFallIntoLava;
    allowDiagonalDescend = s.allowDiagonalDescend;
    allowDiagonalAscend = s.allowDiagonalAscend;
    allowDownward = s.allowDownward;
    allowVines = s.allowVines;
    allowWalkOnBottomSlab = s.allowWalkOnBottomSlab;
    avoidUpdatingFallingBlocks = s.avoidUpdatingFallingBlocks;
    strictLiquidCheck = s.strictLiquidCheck;
    minFallHeight = 3;  // Math.min(maxFallHeightNoWater, 3) in Baritone
    maxFallHeightNoWater = s.maxFallHeightNoWater;
    maxFallHeightBucket = s.maxFallHeightBucket;
    // Java CalculationContext: interpolate water and ground movement costs using
    // the boots' water movement efficiency. Bedrock encodes it as Depth Strider.
    const double waterEfficiency = std::clamp(abilities.depthStrider, 0, 3) / 3.0;
    waterWalkSpeed = costs::WALK_ONE_IN_WATER_COST * (1 - waterEfficiency) +
                     costs::WALK_ONE_BLOCK_COST * waterEfficiency;
    breakBlockAdditionalCost = s.blockBreakAdditionalPenalty;
    jumpPenalty = s.jumpPenalty;
    walkOnWaterOnePenalty = s.walkOnWaterOnePenalty;
    avoidBreakingMultiplier = s.avoidBreakingMultiplier;
    backtrackCostFavoringCoefficient = s.backtrackCostFavoringCoefficient;
    blocksToAvoid = toSet(s.blocksToAvoid);
    blocksToDisallowBreaking = toSet(s.blocksToDisallowBreaking);
    blocksToAvoidBreaking = toSet(s.blocksToAvoidBreaking);
    if (abilities.adventure) restrictTerrainChanges();
}

void CalculationContext::restrictTerrainChanges() {
    movementOnly = true;
    allowBreak = allowPlace = allowParkourPlace = false;
    hasWaterBucket = hasThrowaway = false;
    allowBreakAnyway.clear();
}

double CalculationContext::costOfPlacingAt(int x, int y, int z, const BlockProps& current) const {
    if (!permitsModify({x, y, z})) return costs::COST_INF;
    if (!allowPlace || y < bsi.minY() || y >= bsi.maxY()) return costs::COST_INF;
    if (current.hasFluid() && ((current.fluidLevel == 0 && !allowPlaceInFluidsSource) ||
        (current.fluidLevel != 0 && !allowPlaceInFluidsFlow))) return costs::COST_INF;
    if (placeCostOverride) return placeCostOverride(x, y, z, current);
    if (!hasThrowaway) return costs::COST_INF;
    // source blocks / flowing fluid (Java FluidState.isSource: level 0)
    if (y < bsi.minY() || y >= bsi.maxY()) return costs::COST_INF;
    if (placeOverride && placeOverride(x, y, z, current) >= costs::COST_INF) return costs::COST_INF;
    return placeBlockCost;
}

double CalculationContext::breakCostMultiplierAt(int x, int y, int z, const BlockProps& current) const {
    if (!permitsModify({x, y, z})) return costs::COST_INF;
    if (ignoreBreakRestrictions) return 1;
    if (breakMultiplierOverride) return breakMultiplierOverride(x, y, z, current);
    if (!allowBreak && !allowBreakAnyway.contains(current.name)) return costs::COST_INF;
    if (breakOverride && breakOverride(x, y, z, current) >= costs::COST_INF) return costs::COST_INF;
    return 1;
}

double CalculationContext::breakTime(const BlockProps& block) const {
    double speed = breakSpeed_ ? breakSpeed_(block) : handBreakSpeed(block);
    // Java ToolSet.avoidanceMultiplier: blocksToAvoidBreaking break avoidBreakingMultiplier times as fast
    if (blocksToAvoidBreaking.contains(block.name)) speed *= avoidBreakingMultiplier;
    if (speed <= 0) return costs::COST_INF;
    return 1.0 / speed;  // 0 for instantly broken blocks, like Baritone
}

}  // namespace baritone

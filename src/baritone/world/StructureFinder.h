#pragma once
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace baritone {

// Signature blocks counted per chunk column while scanning loaded chunks.
// Counts are exact block-state counts in the column, so thresholds stay
// conservative: a missed structure only means no waypoint, never a wrong one
// beyond the "suspected" heuristics marked as such.
inline const std::vector<std::string>& structureSignatureBlocks() {
    static const std::vector<std::string> blocks = {
        "minecraft:end_portal_frame", "minecraft:trial_spawner", "minecraft:vault", "minecraft:end_gateway",
        "minecraft:prismarine_bricks", "minecraft:nether_bricks", "minecraft:polished_blackstone_bricks",
        "minecraft:sculk",
    };
    return blocks;
}

// Display name of the structure a chunk column's signature counts point to.
inline std::optional<std::string> classifyStructure(const std::map<std::string, int>& counts) {
    const auto count = [&](const char* name) {
        const auto found = counts.find(name);
        return found == counts.end() ? 0 : found->second;
    };
    if (count("minecraft:end_portal_frame") >= 4) return std::string("Stronghold");
    if (count("minecraft:trial_spawner") >= 1 || count("minecraft:vault") >= 1) return std::string("Trial Chambers");
    if (count("minecraft:end_gateway") >= 1) return std::string("End Gateway");
    if (count("minecraft:prismarine_bricks") >= 24) return std::string("Ocean Monument (suspected)");
    if (count("minecraft:nether_bricks") >= 48) return std::string("Nether Fortress");
    if (count("minecraft:polished_blackstone_bricks") >= 24) return std::string("Bastion Remnant (suspected)");
    return std::nullopt;
}

// Rough block-presence heuristics for #findbiome (biome data is not in the
// chunk cache), evaluated over the scanned area around the player.
inline bool biomeHeuristicMatches(const std::string& biome, const std::map<std::string, int>& counts) {
    const auto count = [&](const char* name) {
        const auto found = counts.find(name);
        return found == counts.end() ? 0 : found->second;
    };
    if (biome == "snowy") return count("minecraft:snow_layer") >= 20 || count("minecraft:packed_ice") >= 5 || count("minecraft:blue_ice") >= 5;
    if (biome == "desert") return count("minecraft:cactus") >= 3 && count("minecraft:sand") >= 150;
    if (biome == "jungle") return count("minecraft:jungle_log") >= 12 && (count("minecraft:melon_block") >= 1 || count("minecraft:cocoa") >= 1);
    if (biome == "savanna") return count("minecraft:acacia_log") >= 8 && count("minecraft:dead_bush") >= 3;
    if (biome == "badlands") return count("minecraft:terracotta") >= 40 || count("minecraft:red_sand") >= 100;
    if (biome == "mushroom") return count("minecraft:mycelium") >= 10;
    if (biome == "deep_dark") return count("minecraft:sculk") >= 8;
    if (biome == "taiga") return count("minecraft:spruce_log") >= 12 && (count("minecraft:fern") >= 3 || count("minecraft:podzol") >= 3);
    if (biome == "mangrove") return count("minecraft:mangrove_log") >= 8 && count("minecraft:mangrove_roots") >= 4;
    if (biome == "cherry") return count("minecraft:cherry_log") >= 8;
    if (biome == "pale_garden") return count("minecraft:pale_oak_log") >= 8;
    return false;
}

inline const std::vector<std::string>& biomeHeuristicBlocks() {
    static const std::vector<std::string> blocks = {
        "minecraft:snow_layer", "minecraft:packed_ice", "minecraft:blue_ice", "minecraft:cactus", "minecraft:sand",
        "minecraft:jungle_log", "minecraft:melon_block", "minecraft:cocoa", "minecraft:acacia_log",
        "minecraft:dead_bush", "minecraft:terracotta", "minecraft:red_sand", "minecraft:mycelium", "minecraft:sculk",
        "minecraft:spruce_log", "minecraft:fern", "minecraft:podzol", "minecraft:mangrove_log",
        "minecraft:mangrove_roots", "minecraft:cherry_log", "minecraft:pale_oak_log",
    };
    return blocks;
}

}  // namespace baritone

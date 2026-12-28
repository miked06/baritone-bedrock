#include "core/Bot.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <initializer_list>
#include <limits>
#include <map>
#include <unordered_set>

#include "baritone/Settings.h"
#include "baritone/cache/WorldScanner.h"
#include "baritone/utils/RayTrace.h"
#include "baritone/world/BlockStateInterface.h"
#include "baritone/world/StructureFinder.h"
#include "core/Chat.h"
#include "core/Log.h"
#include "hooks/GameHooks.h"
#include "platform/WorldTracker.h"
#include "sdk/Game.h"

namespace {

using namespace baritone;

// Hunger restored per item; only safe foods are eaten automatically.
int foodNutrition(std::string_view name) {
    static const std::map<std::string_view, int> foods = {
        {"minecraft:cooked_beef", 8}, {"minecraft:cooked_porkchop", 8}, {"minecraft:cooked_mutton", 6},
        {"minecraft:cooked_rabbit", 5}, {"minecraft:cooked_chicken", 6}, {"minecraft:cooked_cod", 5},
        {"minecraft:cooked_salmon", 6}, {"minecraft:beef", 3}, {"minecraft:porkchop", 3},
        {"minecraft:mutton", 2}, {"minecraft:rabbit", 3}, {"minecraft:cod", 2}, {"minecraft:salmon", 2},
        {"minecraft:bread", 5}, {"minecraft:pumpkin_pie", 8}, {"minecraft:cookie", 2},
        {"minecraft:melon_slice", 2}, {"minecraft:sweet_berries", 2}, {"minecraft:glow_berries", 2},
        {"minecraft:carrot", 3}, {"minecraft:golden_carrot", 6}, {"minecraft:potato", 1},
        {"minecraft:baked_potato", 5}, {"minecraft:beetroot", 1}, {"minecraft:dried_kelp", 1},
        {"minecraft:mushroom_stew", 6}, {"minecraft:rabbit_stew", 10}, {"minecraft:beetroot_soup", 6},
        {"minecraft:suspicious_stew", 6}, {"minecraft:golden_apple", 4}, {"minecraft:enchanted_golden_apple", 4},
        {"minecraft:chorus_fruit", 4}, {"minecraft:apple", 4}, {"minecraft:tropical_fish", 1},
    };
    const auto found = foods.find(name);
    return found == foods.end() ? 0 : found->second;
}

std::pair<int, int> bestFoodSlot(const PlayerContext& player) {
    int bestSlot = -1, bestNutrition = 0;
    for (int slot = 0; slot < 9; ++slot) {
        const auto stack = player.hotbar(slot);
        if (stack.empty()) continue;
        const int nutrition = foodNutrition(stack.name);
        if (nutrition > bestNutrition) {
            bestNutrition = nutrition;
            bestSlot = slot;
        }
    }
    return {bestSlot, bestNutrition};
}

std::string prettyBlockName(std::string_view name) {
    if (name.starts_with("minecraft:")) name.remove_prefix(10);
    std::string out;
    bool capitalize = true;
    for (char c : name) {
        if (c == '_') {
            out += ' ';
            capitalize = true;
            continue;
        }
        out += capitalize ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
        capitalize = false;
    }
    return out.empty() ? std::string(name) : out;
}

Color oreDropColor(std::string_view name) {
    struct Ore {
        std::string_view needle;
        Color color;
    };
    static constexpr Ore ores[] = {
        {"diamond", {93, 236, 231}}, {"emerald", {23, 216, 80}}, {"gold", {255, 200, 60}},
        {"iron", {216, 175, 147}}, {"copper", {200, 110, 70}}, {"lapis", {52, 92, 218}},
        {"redstone", {255, 30, 30}}, {"coal", {140, 140, 140}}, {"ancient_debris", {180, 105, 85}},
        {"netherite", {120, 90, 80}}, {"quartz", {235, 225, 215}},
    };
    for (const auto& ore : ores)
        if (name.contains(ore.needle)) return ore.color;
    return {255, 255, 255};
}

BOOL CALLBACK largestGameWindow(HWND hwnd, LPARAM param) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    wchar_t className[64]{};
    GetClassNameW(hwnd, className, 64);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd) ||
        std::wstring_view(className) == platform::LookingAtHud::kClassName)
        return TRUE;
    RECT rect{};
    if (!GetClientRect(hwnd, &rect)) return TRUE;
    const long long area = 1LL * (rect.right - rect.left) * (rect.bottom - rect.top);
    auto* best = reinterpret_cast<std::pair<RECT, long long>*>(param);
    if (area > 200 * 200 && area > best->second) {
        POINT origin{rect.left, rect.top};
        ClientToScreen(hwnd, &origin);
        const int width = rect.right - rect.left, height = rect.bottom - rect.top;
        best->first = {origin.x, origin.y, origin.x + width, origin.y + height};
        best->second = area;
    }
    return TRUE;
}

std::optional<RECT> gameClientRect() {
    std::pair<RECT, long long> best{{0, 0, 0, 0}, 0};
    EnumWindows(largestGameWindow, reinterpret_cast<LPARAM>(&best));
    if (!best.second) return std::nullopt;
    return best.first;
}

bool gameWindowForeground() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

}  // namespace

// ---------------------------------------------------------------- autoEat

bool Bot::beginAutoEat(bool forced) {
    auto& player = player_;
    if (eating_ || !player.valid() || player.isCreative() || player.containerOpen() ||
        player.inventoryMovePending() || player.slotChangePending())
        return false;
    const auto [slot, nutrition] = bestFoodSlot(player);
    if (slot < 0 || nutrition <= 0) return false;
    eatPrevSlot_ = player.selectedSlot();
    eatSlot_ = slot;
    eating_ = true;
    eatForced_ = forced;
    eatStartedTick_ = ticks_;
    releaseControl();  // interrupt whatever the bot was doing while eating
    player.selectSlot(slot);
    logger::debug("autoEat: eating {} from slot {} (hunger {})", player.hotbar(slot).name, slot, player.foodLevel());
    return true;
}

bool Bot::tickAutoEat() {
    const auto& settings = Settings::get();
    auto& player = player_;
    if (!player.valid()) {
        eating_ = false;
        return false;
    }
    if (eating_) {
        if ((!settings.autoEat && !eatForced_) || player.isCreative()) {
            player.holdUseItem(false);
            if (eatPrevSlot_ >= 0 && player.selectedSlot() == eatSlot_) player.selectSlot(eatPrevSlot_);
            eating_ = false;
            eatForced_ = false;
            eatPrevSlot_ = eatSlot_ = -1;
            return false;
        }
        if (player.containerOpen()) {
            player.holdUseItem(false);
            return true;  // paused while a screen is open
        }
        const bool slotEmpty = eatSlot_ < 0 || player.hotbar(eatSlot_).empty();
        const bool full = player.foodLevel() >= 20;
        const bool timedOut = ticks_ - eatStartedTick_ > 200;
        if (full || timedOut || slotEmpty) {
            if (!full && !timedOut && slotEmpty && player.foodLevel() < settings.autoEatBelow &&
                !player.slotChangePending()) {
                const auto [slot, nutrition] = bestFoodSlot(player);
                if (slot >= 0 && nutrition > 0) {
                    eatSlot_ = slot;
                    player.selectSlot(slot);
                    return true;
                }
            }
            player.holdUseItem(false);
            if (eatPrevSlot_ >= 0) player.selectSlot(eatPrevSlot_);
            eating_ = false;
            eatForced_ = false;
            eatPrevSlot_ = eatSlot_ = -1;
            return false;
        }
        if (!player.slotChangePending() && player.selectedSlot() == eatSlot_) player.holdUseItem(true);
        return true;  // consume the tick: other processes wait while eating
    }
    if (!settings.autoEat || player.isCreative() || player.containerOpen() || player.inventoryMovePending() ||
        player.slotChangePending())
        return false;
    if (player.foodLevel() >= settings.autoEatBelow) return false;
    return beginAutoEat(false);
}

// ---------------------------------------------------------------- autoTotem

void Bot::tickAutoTotem() {
    const auto& settings = Settings::get();
    auto& player = player_;
    if (!settings.autoTotem || !player.valid() || player.isCreative()) return;
    if (player.offhand().name == "minecraft:totem_of_undying") return;
    if (ticks_ < totemCooldownUntil_) return;
    int slot = -1;
    for (int pass = 0; pass < 2 && slot < 0; ++pass)
        for (int i = pass ? 9 : 0; i < (pass ? 36 : 9); ++i)
            if (player.hotbar(i).name == "minecraft:totem_of_undying") { slot = i; break; }
    if (slot < 0) return;
    if (!player.moveToOffhand(slot)) {
        totemCooldownUntil_ = ticks_ + 100;
        logger::debug("autoTotem: moving totem from slot {} failed; backing off", slot);
        return;
    }
    logger::debug("autoTotem: moving totem from slot {} into the offhand", slot);
}

// ----------------------------------------------------------- autoEffects

bool Bot::tickAutoEffects() {
    const auto& settings = Settings::get();
    auto& player = player_;
    const auto finish = [&] {
        player.holdUseItem(false);
        if (effectPrevSlot_ >= 0 && player.selectedSlot() == effectSlot_) player.selectSlot(effectPrevSlot_);
        effectBusy_ = false;
        effectPrevSlot_ = effectSlot_ = -1;
        effectCooldownUntil_ = ticks_ + 100;
    };
    if (effectBusy_) {
        if (!settings.autoEffects || !player.valid() || player.isCreative()) {
            finish();
            return false;
        }
        if (player.containerOpen()) {
            player.holdUseItem(false);
            effectStartedTick_ = ticks_;  // an open screen pauses drinking, not the timeout budget
            return true;  // paused while a screen is open
        }
        static constexpr const char* negatives[] = {"slowness", "mining_fatigue", "blindness", "hunger",
                                                    "weakness", "poison", "wither", "fatal_poison", "nausea"};
        const bool satisfied = effectMilk_
            ? std::ranges::none_of(negatives, [&](const char* e) { return player.effectAmplifier(e) >= 0; })
            : player.effectDuration(effectName_) >= 0;
        const bool consumed = player.countItem(effectItemName_) < effectCountBefore_;
        const bool timedOut = ticks_ - effectStartedTick_ > 200;
        const bool slotEmpty = effectSlot_ < 0 || player.hotbar(effectSlot_).empty();
        if (satisfied || consumed || timedOut || slotEmpty) {
            logger::debug("autoEffects: {} finished (satisfied={} consumed={} timeout={} slotEmpty={} inWater={} containerOpen={})",
                          effectName_.empty() ? effectItemName_ : effectName_, satisfied, consumed, timedOut, slotEmpty,
                          player.isInWater(), player.containerOpen());
            finish();
            return false;
        }
        if (!player.slotChangePending() && player.selectedSlot() == effectSlot_) player.holdUseItem(true);
        return true;  // drinking consumes the tick, like eating
    }
    if (!settings.autoEffects || !player.valid() || player.isCreative() || player.containerOpen() ||
        player.inventoryMovePending() || player.slotChangePending() || ticks_ < effectCooldownUntil_)
        return false;

    const auto findHotbar = [&](const auto& pred) {
        for (int slot = 0; slot < 9; ++slot) {
            const auto stack = player.hotbar(slot);
            if (!stack.empty() && pred(stack)) return slot;
        }
        return -1;
    };
    static constexpr const char* negatives[] = {"slowness", "mining_fatigue", "blindness", "hunger",
                                                "weakness", "poison", "wither", "fatal_poison", "nausea"};
    const bool anyNegative = std::ranges::any_of(negatives, [&](const char* e) { return player.effectAmplifier(e) >= 0; });
    const bool anyManagedBuff = player.effectAmplifier("fire_resistance") >= 0 ||
                                player.effectAmplifier("water_breathing") >= 0 ||
                                player.effectAmplifier("night_vision") >= 0;
    const int dimension = platform::WorldTracker::get().dimension();
    const auto undergroundDark = [&] {
        auto snapshot = platform::WorldTracker::get().snapshot();
        if (!snapshot) return false;
        BlockStateInterface blocks(snapshot);
        const BlockPos feet = baritone_->playerFeet();
        for (int y = feet.y + 3; y <= feet.y + 18; ++y)
            if (blocks.props(feet.x, y, feet.z).type == BlockType::Air) return false;
        return true;
    };
    const auto isPotion = [](const HotbarStack& s, std::initializer_list<int> datas) {
        return s.name == "minecraft:potion" &&
               std::ranges::find(datas, s.potionData) != datas.end();
    };

    int slot = -1;
    std::string effect, why;
    bool milk = false;
    if (anyNegative && !anyManagedBuff) {
        slot = findHotbar([](const HotbarStack& s) { return s.name == "minecraft:milk_bucket"; });
        if (slot >= 0) { milk = true; why = "drinking milk to clear negative effects"; }
    }
    if (slot < 0 && dimension == 1 && player.effectAmplifier("fire_resistance") < 0) {
        slot = findHotbar([&](const HotbarStack& s) { return isPotion(s, {12, 13}); });
        if (slot >= 0) { effect = "fire_resistance"; why = "drinking fire resistance for the Nether"; }
    }
    if (slot < 0 && player.isInWater() && player.effectAmplifier("water_breathing") < 0) {
        slot = findHotbar([&](const HotbarStack& s) { return isPotion(s, {19, 20}); });
        if (slot >= 0) { effect = "water_breathing"; why = "drinking water breathing"; }
    }
    if (slot < 0 && player.effectAmplifier("night_vision") < 0 && (dimension != 0 || undergroundDark())) {
        slot = findHotbar([&](const HotbarStack& s) { return isPotion(s, {5, 6}); });
        if (slot >= 0) { effect = "night_vision"; why = "drinking night vision"; }
    }
    if (slot < 0) return false;

    effectPrevSlot_ = player.selectedSlot();
    effectSlot_ = slot;
    effectMilk_ = milk;
    effectName_ = effect;
    effectItemName_ = player.hotbar(slot).name;
    effectCountBefore_ = player.countItem(player.hotbar(slot).name);
    effectBusy_ = true;
    effectStartedTick_ = ticks_;
    releaseControl();
    player.selectSlot(slot);
    logger::debug("autoEffects: {} ({} from slot {})", why, player.hotbar(slot).name, slot);
    return true;
}

// ------------------------------------------------------------ autoEquip

namespace {
// Armor piece info: which worn slot it belongs to and its defense value.
struct ArmorInfo {
    int slot = -1;     // 0 head, 1 chest, 2 legs, 3 feet
    int defense = 0;
};

ArmorInfo armorInfo(std::string_view name) {
    if (name == "minecraft:turtle_helmet") return {0, 2};
    static constexpr std::pair<std::string_view, std::array<int, 4>> materials[] = {
        {"leather", {1, 3, 2, 1}},   {"copper", {2, 5, 4, 2}},     {"chainmail", {2, 5, 4, 1}},
        {"golden", {2, 5, 3, 1}},    {"iron", {2, 6, 5, 2}},       {"diamond", {3, 8, 6, 3}},
        {"netherite", {3, 8, 6, 3}},
    };
    constexpr std::pair<std::string_view, int> suffixes[] = {
        {"_helmet", 0}, {"_chestplate", 1}, {"_leggings", 2}, {"_boots", 3},
    };
    std::string_view base = name.starts_with("minecraft:") ? name.substr(10) : name;
    for (auto [suffix, slot] : suffixes) {
        if (!base.ends_with(suffix)) continue;
        const std::string_view material = base.substr(0, base.size() - suffix.size());
        for (auto [matName, def] : materials)
            if (matName == material) return {slot, def[slot]};
        return {slot, 0};  // armor-shaped but unknown material (pumpkin, mob heads...)
    }
    return {};
}

int armorRemaining(const HotbarStack& s) { return s.maxDamage > 0 ? s.maxDamage - s.damage : 1 << 28; }
}  // namespace

bool Bot::tickAutoEquip() {
    const auto& settings = Settings::get();
    auto& player = player_;
    const auto finish = [&] {
        if (equipPrevSlot_ >= 0 && equipHandSlot_ >= 0 && player.valid() &&
            player.selectedSlot() == equipHandSlot_)
            player.selectSlot(equipPrevSlot_);
        equipBusy_ = false;
        equipPhase_ = 0;
        equipArmorSlot_ = equipHandSlot_ = equipPrevSlot_ = -1;
        equipClicked_ = false;
    };
    if (equipBusy_) {
        if (!settings.autoEquip || !player.valid() || player.isCreative()) {
            finish();
            return false;
        }
        if (player.containerOpen()) {
            equipStartedTick_ = ticks_;  // a screen pauses equipping, not the timeout budget
            return true;
        }
        if (ticks_ - equipStartedTick_ > 160) {
            logger::debug("autoEquip: equipping {} timed out; backing off", equipItemName_);
            equipCooldownUntil_ = ticks_ + 200;
            finish();
            return false;
        }
        if (equipPhase_ == 0) {  // waiting for the swap out of the main inventory
            if (player.inventoryMovePending()) return true;
            if (player.hotbar(equipHandSlot_).name == equipItemName_) {
                equipPhase_ = 1;
                player.selectSlot(equipHandSlot_);
                return true;
            }
            if (ticks_ - equipStartedTick_ > 100) {
                logger::debug("autoEquip: could not bring {} to the hand; backing off", equipItemName_);
                equipCooldownUntil_ = ticks_ + 200;
                finish();
            }
            return true;
        }
        if (equipPhase_ == 1) {  // piece in hand: right-click equips it (the game swaps with the worn piece)
            if (player.slotChangePending()) return true;
            if (player.selectedSlot() == equipHandSlot_) {
                if (player.useHeldItem()) {
                    equipClicked_ = true;
                    equipPhase_ = 2;
                }
                return true;
            }
            player.selectSlot(equipHandSlot_);
            return true;
        }
        // phase 2: confirm the worn piece changed
        const std::string wornNow = player.armor(equipArmorSlot_).name;
        if (wornNow == equipItemName_ || wornNow != equipWornBefore_) {
            logger::debug("autoEquip: wearing {} (slot {})", equipItemName_, equipArmorSlot_);
            equipCooldownUntil_ = ticks_ + 20;
            finish();
            return false;
        }
        if (ticks_ % 10 == 0 && !player.slotChangePending() && player.selectedSlot() == equipHandSlot_)
            player.useHeldItem();  // the click may have been swallowed; retry until the timeout
        return true;
    }
    if (!settings.autoEquip || !player.valid() || player.isCreative() || player.containerOpen() ||
        player.inventoryMovePending() || player.slotChangePending() || ticks_ < equipCooldownUntil_)
        return false;

    static constexpr const char* slotNames[] = {"helmet", "chestplate", "leggings", "boots"};
    for (int armorSlot = 0; armorSlot < 4; ++armorSlot) {
        const HotbarStack worn = player.armor(armorSlot);
        if (armorSlot == 1 && worn.name == "minecraft:elytra") continue;  // elytra swaps are ElytraProcess's job
        const ArmorInfo wornInfo = armorInfo(worn.name);
        // best candidate in the whole inventory: defense, then mending, then remaining durability
        int bestSlot = -1, bestDef = -1;
        bool bestMending = false;
        int bestRemaining = -1;
        HotbarStack best;
        for (int i = 0; i < 36; ++i) {
            const HotbarStack s = player.hotbar(i);
            const ArmorInfo info = armorInfo(s.name);
            if (info.slot != armorSlot || info.defense <= 0) continue;
            const int remaining = armorRemaining(s);
            if (info.defense > bestDef || (info.defense == bestDef && s.mending && !bestMending) ||
                (info.defense == bestDef && s.mending == bestMending && remaining > bestRemaining)) {
                bestSlot = i;
                bestDef = info.defense;
                bestMending = s.mending;
                bestRemaining = remaining;
                best = s;
            }
        }
        if (bestSlot < 0) continue;
        const int wornRemaining = armorRemaining(worn);
        bool better = false;
        if (worn.empty() || bestDef > wornInfo.defense) {
            better = true;
        } else if (bestDef == wornInfo.defense) {
            if (best.mending && !worn.mending && bestRemaining >= wornRemaining)
                better = true;  // mending order: XP then repairs the worn piece
            else if (best.mending == worn.mending && worn.maxDamage > 0 &&
                     wornRemaining * 100 < worn.maxDamage * 15 && bestRemaining > wornRemaining * 2)
                better = true;  // worn piece below 15%: replace it with a much fresher spare
        }
        if (!better) continue;

        equipPrevSlot_ = player.selectedSlot();
        equipArmorSlot_ = armorSlot;
        equipItemName_ = best.name;
        equipWornBefore_ = worn.name;
        equipClicked_ = false;
        if (bestSlot < 9) {
            equipHandSlot_ = bestSlot;
            equipPhase_ = 1;
        } else {
            equipHandSlot_ = equipPrevSlot_;
            equipPhase_ = 0;
            if (!player.swapSlots(bestSlot, equipHandSlot_)) {
                equipCooldownUntil_ = ticks_ + 100;
                logger::debug("autoEquip: swap for {} could not be submitted; backing off", best.name);
                return false;
            }
        }
        equipBusy_ = true;
        equipStartedTick_ = ticks_;
        releaseControl();
        if (equipPhase_ == 1) player.selectSlot(equipHandSlot_);
        logger::debug("autoEquip: wearing {} ({}) over {}", best.name, slotNames[armorSlot],
                      worn.empty() ? std::string{"nothing"} : worn.name);
        return true;
    }
    return false;
}

// --------------------------------------------------------- shieldAssist

bool Bot::tickShieldAssist() {
    const auto& settings = Settings::get();
    auto& player = player_;
    const auto lower = [&](bool restoreSlot) {
        player.holdUseItem(false);
        if (restoreSlot && !shieldOffhand_ && shieldPrevSlot_ >= 0 && shieldSlot_ >= 0 &&
            player.valid() && player.selectedSlot() == shieldSlot_)
            player.selectSlot(shieldPrevSlot_);
        shieldBlocking_ = false;
        shieldOffhand_ = false;
        shieldSlot_ = shieldPrevSlot_ = -1;
        shieldNoThreatTicks_ = 0;
    };
    if (!settings.shieldAssist || !player.valid() || player.isCreative()) {
        if (shieldBlocking_) lower(true);
        shieldPrevPos_.clear();
        shieldOverride_ = false;
        return false;
    }

    // --- threat scan (also keeps the per-entity positions for projectile velocity)
    static const std::unordered_set<std::string> hostiles = {
        "minecraft:zombie", "minecraft:husk", "minecraft:drowned", "minecraft:zombie_villager",
        "minecraft:skeleton", "minecraft:stray", "minecraft:wither_skeleton", "minecraft:spider",
        "minecraft:cave_spider", "minecraft:creeper", "minecraft:enderman", "minecraft:blaze",
        "minecraft:ghast", "minecraft:phantom", "minecraft:pillager", "minecraft:vindicator",
        "minecraft:ravager", "minecraft:evoker", "minecraft:vex", "minecraft:warden",
        "minecraft:silverfish", "minecraft:endermite", "minecraft:zombified_piglin",
        "minecraft:magma_cube", "minecraft:hoglin", "minecraft:piglin", "minecraft:breeze",
    };
    const auto isProjectile = [](std::string_view type) {
        return type.contains("arrow") || type == "minecraft:thrown_trident" || type == "minecraft:fireball" ||
               type == "minecraft:small_fireball" || type == "minecraft:dragon_fireball" ||
               type == "minecraft:wither_skull" || type == "minecraft:shulker_bullet" ||
               type == "minecraft:llama_spit" || type == "minecraft:breeze_wind_charge";
    };
    const Vec3d me = player.position();
    bool threat = false;
    std::string label;
    std::unordered_map<uint64_t, Vec3d> next;
    for (const auto& e : player.entities()) {
        if (e.dead || e.isPlayer || e.id == 0) continue;
        next[e.id] = e.position;
        const double dx = me.x - e.position.x, dy = me.y + 1.0 - (e.position.y + 0.9), dz = me.z - e.position.z;
        const double dist2 = dx * dx + dy * dy + dz * dz;
        if (!threat && isProjectile(e.type) && dist2 < 64.0) {
            bool incoming = dist2 < 9.0;
            if (const auto it = shieldPrevPos_.find(e.id); it != shieldPrevPos_.end()) {
                const double vx = e.position.x - it->second.x, vy = e.position.y - it->second.y,
                             vz = e.position.z - it->second.z;
                incoming = incoming || vx * dx + vy * dy + vz * dz > 0.0;  // moving toward the player
            }
            if (incoming) {
                threat = true;
                label = e.type;
            }
        }
        if (!threat && hostiles.contains(e.type) && dist2 < 20.25) {  // within 4.5 blocks
            threat = true;
            label = e.type;
        }
    }
    shieldPrevPos_ = std::move(next);
    shieldThreat_ = threat ? label : std::string{};

    if (shieldBlocking_) {
        if (player.containerOpen()) {
            lower(true);
            return false;
        }
        if (player.offhand().name != "minecraft:shield") {
            // manual override: the shield left the offhand (swap key F, autoTotem, ...)
            lower(false);
            shieldOverride_ = true;
            logger::debug("shieldAssist: lowered after the shield left the offhand");
            return false;
        }
        if (threat) {
            shieldNoThreatTicks_ = 0;
            player.holdUseItem(true);
            return true;
        }
        if (++shieldNoThreatTicks_ > 10) {
            lower(true);
            shieldOverride_ = false;
            logger::debug("shieldAssist: lowered, no threat");
            return false;
        }
        player.holdUseItem(true);  // grace period: keep the shield up briefly
        return true;
    }

    if (shieldOverride_) {
        if (!threat) shieldOverride_ = false;
        return false;  // stay lowered while the overridden threat persists
    }
    if (!threat || player.containerOpen()) return false;

    // Bedrock shields only block from the offhand (verified live: a main-hand
    // shield never raises), so the shield must already be in the offhand. With
    // autoTotem on, the totem owns the offhand and the shield stays lowered.
    if (player.offhand().name != "minecraft:shield") return false;
    const HotbarStack held = player.hotbar(player.selectedSlot());
    // holding use with a tool/empty main hand is safe (no placing/eating); with a
    // block or food it would trigger that item instead of the offhand shield
    if (!held.empty() && held.tool == Tool::None) return false;

    shieldBlocking_ = true;
    shieldOffhand_ = true;
    shieldNoThreatTicks_ = 0;
    releaseControl();
    player.holdUseItem(true);
    logger::debug("shieldAssist: raising shield against {} (offhand)", label);
    return true;
}

// ------------------------------------------------------- emergencyEscape

bool Bot::tickEmergencyEscape() {
    const auto& settings = Settings::get();
    auto& player = player_;
    const auto cleanup = [&] {
        if (escapeKind_ == 3) player.stopBreaking();
        releaseControl();
        if (escapePrevSlot_ >= 0 && escapeSlot_ >= 0 && player.valid() && player.selectedSlot() == escapeSlot_)
            player.selectSlot(escapePrevSlot_);
        escapeKind_ = 0;
        escapePrevSlot_ = escapeSlot_ = -1;
        escapeHazard_.clear();
    };
    if (!settings.emergencyEscape || !player.valid() || player.isCreative()) {
        submergedTicks_ = 0;
        if (escapeKind_) cleanup();
        return false;
    }
    auto snapshot = platform::WorldTracker::get().snapshot();
    if (!snapshot) return false;
    BlockStateInterface blocks(snapshot);
    const BlockPos feet = baritone_->playerFeet();
    const Vec3d eye = player.eyePosition();
    const auto at = [&](const BlockPos& p) { return blocks.props(p.x, p.y, p.z); };
    const BlockProps feetP = at(feet);
    const BlockProps headP = at({feet.x, feet.y + 1, feet.z});
    const BlockProps eyeP = at({static_cast<int>(std::floor(eye.x)), static_cast<int>(std::floor(eye.y)),
                                static_cast<int>(std::floor(eye.z))});
    submergedTicks_ = eyeP.fluid == Fluid::Water ? submergedTicks_ + 1 : 0;

    const bool lava = feetP.fluid == Fluid::Lava || headP.fluid == Fluid::Lava;
    const bool powder = feetP.type == BlockType::PowderSnow || headP.type == BlockType::PowderSnow;
    const bool cobweb = feetP.type == BlockType::Cobweb || headP.type == BlockType::Cobweb;
    bool voidFall = false;
    if (!player.onGround() && player.velocity().y < -0.8) {
        voidFall = true;
        for (int dy = 1; dy <= 10 && voidFall; ++dy)
            if (at({feet.x, feet.y - dy, feet.z}).collides) voidFall = false;
    }
    int hazardKind = 0;
    std::string label;
    if (lava) {
        hazardKind = 1;
        label = "lava";
    } else if (cobweb || powder) {
        hazardKind = 3;
        label = cobweb ? "cobweb" : "powder snow";
    } else if (voidFall) {
        hazardKind = 4;
        label = "void fall";
    } else if (submergedTicks_ > 40) {
        hazardKind = 2;
        label = "drowning";
    }
    if (!label.empty() || !escapeKind_) escapeHazard_ = label;

    const auto engage = [&](int kind) {
        escapeKind_ = kind;
        escapeStartedTick_ = ticks_;
        escapePrevSlot_ = -1;
        escapeSlot_ = -1;
        if (kind == 3) {  // break out: hold the best tool for the job
            escapePrevSlot_ = player.selectedSlot();
            int bestRank = -1;
            for (int i = 0; i < 9; ++i) {
                const HotbarStack s = player.hotbar(i);
                const int rank = s.tool == Tool::Shears ? 3 : s.tool == Tool::Sword ? 2 : s.tool != Tool::None ? 1 : -1;
                if (rank > bestRank) {
                    bestRank = rank;
                    escapeSlot_ = i;
                }
            }
            if (escapeSlot_ >= 0 && escapeSlot_ != escapePrevSlot_) player.selectSlot(escapeSlot_);
        } else if (kind == 4) {  // void fall: hold a placeable block (not gravity-fed)
            static constexpr const char* gravity[] = {"_sand", "gravel", "concrete_powder", "_powder_snow"};
            escapePrevSlot_ = player.selectedSlot();
            for (int i = 0; i < 9 && escapeSlot_ < 0; ++i) {
                const HotbarStack s = player.hotbar(i);
                if (!s.isBlock || s.count <= 0) continue;
                bool gravityFed = false;
                for (const char* g : gravity)
                    if (s.name.ends_with(g) || s.name == g) gravityFed = true;
                if (!gravityFed) escapeSlot_ = i;
            }
            if (escapeSlot_ < 0) {
                escapeKind_ = 0;
                return false;  // nothing to place: let the fall happen (water clutch may still save)
            }
            if (escapeSlot_ != escapePrevSlot_) player.selectSlot(escapeSlot_);
        }
        releaseControl();
        logger::debug("emergencyEscape: {} detected, escaping", label);
        return true;
    };

    if (escapeKind_) {
        if (player.containerOpen()) {
            cleanup();
            return false;
        }
        if (ticks_ - escapeStartedTick_ > 200) {
            logger::debug("emergencyEscape: {} escape timed out; backing off", escapeHazard_);
            escapeCooldownUntil_ = ticks_ + 100;
            cleanup();
            return false;
        }
        if (escapeKind_ == 2) {
            // drowning: bobbing at the surface flickers the eye in/out of water;
            // only finish after the head stayed out for a sustained stretch
            if (eyeP.fluid == Fluid::Water) {
                escapeSurfaceTicks_ = 0;
            } else if (++escapeSurfaceTicks_ > 20) {
                logger::debug("emergencyEscape: escaped {}", escapeHazard_);
                escapeSurfaceTicks_ = 0;
                cleanup();
                return false;
            }
        } else if (hazardKind == 0) {
            logger::debug("emergencyEscape: escaped {}", escapeHazard_);
            cleanup();
            return false;
        }
        if (hazardKind != 0 && hazardKind != escapeKind_) {
            cleanup();
            if (!engage(hazardKind)) return false;
        }
    } else {
        if (!hazardKind || player.containerOpen() || ticks_ < escapeCooldownUntil_) return false;
        if (!engage(hazardKind)) return false;
    }

    if (escapeKind_ == 1) {  // lava: hop forward out of the pool
        input_.clear();
        input_.set(Key::Jump, true);
        input_.set(Key::MoveForward, true);
        input_.setControlling(true);
        return true;
    }
    if (escapeKind_ == 2) {  // drowning: swim up (hold jump) until the head clears the surface
        input_.clear();
        input_.set(Key::Jump, true);
        input_.setControlling(true);
        return true;
    }
    if (escapeKind_ == 3) {  // cobweb / powder snow: break the block trapping the player
        const bool feetTrapped = cobweb ? feetP.type == BlockType::Cobweb : feetP.type == BlockType::PowderSnow;
        const BlockPos target = feetTrapped ? feet : BlockPos{feet.x, feet.y + 1, feet.z};
        const Vec3d center{target.x + 0.5, target.y + 0.5, target.z + 0.5};
        const Rotation wanted = rotation_utils::calcRotationFromVec3d(eye, center, player.rotation());
        look_.updateTarget(Rotation{wanted.yaw, std::clamp(wanted.pitch, -90.f, 90.f)}, true, false, player.rotation());
        if (auto hit = rayTrace(blocks, eye, player.rotation(), player.blockReachDistance());
            hit && hit->pos == target && !player.slotChangePending())
            player.startOrContinueBreaking(hit->pos, hit->face);
        return true;
    }
    // void fall: place a block under the feet
    const BlockPos below{feet.x, feet.y - 1, feet.z};
    if (at(below).type == BlockType::Air && player.selectedSlot() == escapeSlot_ && !player.slotChangePending())
        player.useItemOn(below, Direction::Up, Vec3d{});
    return true;
}

// ------------------------------------------------------------------ rules

void Bot::addRule(Rule rule) { rules_.push_back(std::move(rule)); }

bool Bot::removeRule(std::size_t index) {
    if (index >= rules_.size()) return false;
    rules_.erase(rules_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

void Bot::clearRules() { rules_.clear(); }

void Bot::tickRules() {
    if (!rulesEnabled_ || rules_.empty() || !player_.valid()) return;
    auto& player = player_;
    static const std::unordered_set<std::string> hostiles = {
        "minecraft:zombie", "minecraft:husk", "minecraft:drowned", "minecraft:zombie_villager",
        "minecraft:skeleton", "minecraft:stray", "minecraft:wither_skeleton", "minecraft:spider",
        "minecraft:cave_spider", "minecraft:creeper", "minecraft:enderman", "minecraft:blaze",
        "minecraft:ghast", "minecraft:phantom", "minecraft:pillager", "minecraft:vindicator",
        "minecraft:ravager", "minecraft:evoker", "minecraft:vex", "minecraft:warden",
        "minecraft:silverfish", "minecraft:endermite", "minecraft:zombified_piglin",
        "minecraft:magma_cube", "minecraft:hoglin", "minecraft:piglin", "minecraft:breeze",
    };
    const Vec3d me = player.position();
    std::optional<Vec3d> nearestHostile;
    double nearestHostileDist2 = 1e100;
    for (const auto& e : player.entities()) {
        if (e.dead || e.isPlayer || e.isItem || !hostiles.contains(e.type)) continue;
        const double d2 = (e.position - me).lengthSq();
        if (d2 < nearestHostileDist2) {
            nearestHostileDist2 = d2;
            nearestHostile = e.position;
        }
    }
    int emptySlots = 0;
    for (int i = 0; i < 36; ++i)
        if (player.hotbar(i).empty()) ++emptySlots;

    for (auto& rule : rules_) {
        bool trig = false;
        switch (rule.triggerKind) {
            case 1: trig = player.health() < static_cast<float>(rule.triggerValue); break;
            case 2: trig = player.foodLevel() < rule.triggerValue; break;
            case 3: trig = emptySlots == 0; break;
            case 4: trig = nearestHostile.has_value() &&
                           nearestHostileDist2 <= static_cast<double>(rule.triggerValue) * rule.triggerValue;
                break;
            case 5: trig = player.countItem(rule.triggerItem) > 0; break;
            case 6: trig = player.countItem(rule.triggerItem) == 0; break;
        }
        if (trig && !rule.wasTriggered && ticks_ >= rule.lastFireTick + 200) {
            rule.lastFireTick = ticks_;
            chat::info(std::format("Rule fired: {} -> {}", rule.triggerText, rule.action));
            if (rule.action == "eat") {
                if (!beginAutoEat(true)) logger::debug("rule eat: no food available");
            } else if (rule.action == "stop") {
                cancelAll();
            } else if (rule.action == "goto") {
                cancelAll();
                baritone_->customGoal().setGoalAndPath(std::make_shared<baritone::GoalBlock>(rule.actionPos));
            } else if (rule.action == "flee" && nearestHostile) {
                double dx = me.x - nearestHostile->x, dz = me.z - nearestHostile->z;
                const double len = std::sqrt(dx * dx + dz * dz);
                if (len < 0.01) {
                    dx = 1.0;
                    dz = 0.0;
                } else {
                    dx /= len;
                    dz /= len;
                }
                const BlockPos target{static_cast<int>(std::floor(me.x + dx * 12.0)),
                                      static_cast<int>(std::floor(me.y)), static_cast<int>(std::floor(me.z + dz * 12.0))};
                cancelAll();
                baritone_->customGoal().setGoalAndPath(std::make_shared<baritone::GoalBlock>(target));
            } else if (rule.action == "deposit") {
                cancelAll();
                baritone_->storage().start(rule.actionLocation, rule.actionItem, rule.actionCount, false);
            }
        }
        rule.wasTriggered = trig;
    }
}

// ------------------------------------------------------------ pearlThrow

namespace {
// Ender-pearl ballistics (Minecraft throwable constants): fixed launch speed,
// gravity per tick, air drag. The pitch is scanned against a small simulation
// so the pearl lands on the target block top.
constexpr double kPearlSpeed = 1.5, kPearlGravity = 0.03, kPearlDrag = 0.99;

Rotation pearlAim(const Vec3d& eye, const Vec3d& aim, const Vec3d& playerVel, float yaw) {
    const float directPitch = rotation_utils::calcRotationFromVec3d(eye, aim).pitch;
    float bestPitch = directPitch, bestScore = 1e18;
    for (float pitch = -85.f; pitch <= 85.f; pitch += 0.5f) {
        const Vec3d dir = rotation_utils::calcLookDirection(Rotation{yaw, pitch});
        Vec3d pos{eye.x + dir.x * 0.5, eye.y + dir.y * 0.5, eye.z + dir.z * 0.5};
        Vec3d vel{dir.x * kPearlSpeed + playerVel.x * 0.25, dir.y * kPearlSpeed + playerVel.y * 0.25,
                  dir.z * kPearlSpeed + playerVel.z * 0.25};
        double err = 1e12;
        for (int t = 0; t < 400; ++t) {
            vel.y -= kPearlGravity;
            vel.x *= kPearlDrag;
            vel.y *= kPearlDrag;
            vel.z *= kPearlDrag;
            pos.x += vel.x;
            pos.y += vel.y;
            pos.z += vel.z;
            if (pos.y <= aim.y) {
                const double dx = pos.x - aim.x, dz = pos.z - aim.z;
                err = dx * dx + dz * dz;
                break;
            }
            if (pos.y < eye.y - 80.0) break;
        }
        const double score = err + 0.001 * std::abs(pitch - directPitch);  // tie-break toward the direct arc
        if (score < bestScore) {
            bestScore = score;
            bestPitch = pitch;
        }
    }
    return {yaw, bestPitch};
}
}  // namespace

bool Bot::startPearlThrow(const BlockPos& target, std::string& error) {
    if (pearlBusy_) {
        error = "a pearl throw is already in progress";
        return false;
    }
    if (!player_.valid()) {
        error = "no player in a world";
        return false;
    }
    if (player_.countItem("minecraft:ender_pearl") <= 0) {
        error = "no ender pearls in your inventory";
        return false;
    }
    if (auto snapshot = platform::WorldTracker::get().snapshot()) {
        BlockStateInterface blocks(snapshot);
        // fall-damage-aware landing: never pearl onto lava or fire (the teleport
        // itself resets fall distance, so height alone is not a hazard)
        const BlockProps atTarget = blocks.props(target.x, target.y, target.z);
        const BlockProps belowTarget = blocks.props(target.x, target.y - 1, target.z);
        if (atTarget.fluid == Fluid::Lava || belowTarget.fluid == Fluid::Lava || atTarget.type == BlockType::Fire) {
            error = "refusing to pearl onto lava or fire";
            return false;
        }
    }
    pearlTarget_ = target;
    pearlBusy_ = true;
    pearlPhase_ = 0;
    pearlStartedTick_ = ticks_;
    pearlPrevSlot_ = pearlSlot_ = -1;
    return true;
}

bool Bot::tickPearlThrow() {
    if (!pearlBusy_) return false;
    auto& player = player_;
    const auto finish = [&] {
        if (pearlPrevSlot_ >= 0 && pearlSlot_ >= 0 && player.valid() && player.selectedSlot() == pearlSlot_)
            player.selectSlot(pearlPrevSlot_);
        pearlBusy_ = false;
        pearlPhase_ = 0;
        pearlPrevSlot_ = pearlSlot_ = -1;
    };
    if (!player.valid()) {
        finish();
        return false;
    }
    if (ticks_ - pearlStartedTick_ > 300) {
        chat::error(std::format("Pearl throw to {} timed out", pearlTarget_));
        finish();
        return false;
    }
    if (pearlPhase_ == 0) {  // prepare: bring a pearl into the hand
        if (player.inventoryMovePending()) return true;
        const int selected = player.selectedSlot();
        if (player.hotbar(selected).name == "minecraft:ender_pearl") {
            pearlPrevSlot_ = selected;
            pearlSlot_ = selected;
            pearlPhase_ = 1;
            return true;
        }
        if (pearlPrevSlot_ < 0) pearlPrevSlot_ = selected;
        for (int i = 0; i < 9; ++i) {
            if (player.hotbar(i).name != "minecraft:ender_pearl") continue;
            pearlSlot_ = i;
            player.selectSlot(i);
            pearlPhase_ = 1;
            return true;
        }
        for (int i = 9; i < 36; ++i) {  // swap one up from the main inventory
            if (player.hotbar(i).name != "minecraft:ender_pearl") continue;
            pearlSlot_ = selected;
            if (!player.swapSlots(i, selected)) {
                chat::error("Pearl throw: could not bring a pearl to the hand");
                finish();
                return false;
            }
            return true;
        }
        chat::error("Pearl throw: no ender pearl found");
        finish();
        return false;
    }
    if (pearlPhase_ == 1) {  // aiming: turn to the ballistic solution, then throw
        if (player.slotChangePending()) return true;
        const Vec3d eye = player.eyePosition();
        const Vec3d aim{pearlTarget_.x + 0.5, pearlTarget_.y + 1.0, pearlTarget_.z + 0.5};
        const float yaw = rotation_utils::calcRotationFromVec3d(eye, aim, player.rotation()).yaw;
        pearlWanted_ = pearlAim(eye, aim, player.velocity(), yaw);
        look_.updateTarget(pearlWanted_, true, false, player.rotation());
        const Rotation rot = player.rotation();
        float dyaw = std::abs(rot.yaw - pearlWanted_.yaw);
        while (dyaw > 180.f) dyaw -= 360.f;
        if (ticks_ % 20 == 0)
            logger::debug("pearl aim: rot {:.2f},{:.2f} wanted {:.2f},{:.2f} dyaw {:.2f} dpitch {:.2f} held {}",
                          rot.yaw, rot.pitch, pearlWanted_.yaw, pearlWanted_.pitch, dyaw,
                          std::abs(rot.pitch - pearlWanted_.pitch), player.hotbar(player.selectedSlot()).name);
        if (dyaw < 1.0f && std::abs(rot.pitch - pearlWanted_.pitch) < 1.0f) {
            releaseControl();  // stand still so the throw is not skewed by movement
            pearlThrowPos_ = player.position();
            if (player.useHeldItem()) {
                pearlPhase_ = 2;
                pearlStartedTick_ = ticks_;
                logger::debug("pearl: thrown at {}, yaw {:.1f} pitch {:.1f}", pearlTarget_, pearlWanted_.yaw,
                              pearlWanted_.pitch);
            }
        }
        return true;
    }
    // phase 2: the teleport is a sudden position jump from the throw spot
    const Vec3d pos = player.position();
    const double jumped = (pos.x - pearlThrowPos_.x) * (pos.x - pearlThrowPos_.x) +
                          (pos.z - pearlThrowPos_.z) * (pos.z - pearlThrowPos_.z);
    if (jumped > 4.0) {
        const double dx = pos.x - (pearlTarget_.x + 0.5), dz = pos.z - (pearlTarget_.z + 0.5);
        const double err = std::sqrt(dx * dx + dz * dz);
        chat::info(std::format("Pearl landed {:.1} blocks from {} at {},{},{}", err, pearlTarget_,
                               static_cast<int>(std::floor(pos.x)), static_cast<int>(std::floor(pos.y)),
                               static_cast<int>(std::floor(pos.z))));
        finish();
        return false;
    }
    return true;
}

// ----------------------------------------------------------- riptideThrow

namespace {
// Riptide launch physics (player projectile motion): air gravity/drag, plus
// damped gravity/drag while the simulated player is at/below the surface.
constexpr double kRiptideSpeed = 2.4;

Rotation riptideAim(const Vec3d& eye, const Vec3d& aim, float yaw, double surfaceY) {
    const float directPitch = rotation_utils::calcRotationFromVec3d(eye, aim).pitch;
    float bestPitch = directPitch, bestScore = 1e18;
    for (float pitch = -85.f; pitch <= 85.f; pitch += 0.5f) {
        const Vec3d dir = rotation_utils::calcLookDirection(Rotation{yaw, pitch});
        Vec3d pos = eye;
        Vec3d vel{dir.x * kRiptideSpeed, dir.y * kRiptideSpeed, dir.z * kRiptideSpeed};
        double err = 1e12;
        for (int t = 0; t < 400; ++t) {
            const bool wet = pos.y <= surfaceY;
            vel.y -= wet ? 0.02 : 0.08;
            const double drag = wet ? 0.80 : 0.98;
            vel.x *= drag;
            vel.y *= drag;
            vel.z *= drag;
            pos.x += vel.x;
            pos.y += vel.y;
            pos.z += vel.z;
            if (t > 5 && pos.y <= aim.y && vel.y < 0.0) {
                const double dx = pos.x - aim.x, dz = pos.z - aim.z;
                err = dx * dx + dz * dz;
                break;
            }
            if (pos.y < aim.y - 20.0) break;
        }
        const double score = err + 0.001 * std::abs(pitch - directPitch);
        if (score < bestScore) {
            bestScore = score;
            bestPitch = pitch;
        }
    }
    return {yaw, bestPitch};
}

bool hasRiptide(const HotbarStack& s) {
    if (s.name != "minecraft:trident") return false;
    return std::ranges::any_of(s.enchantments, [](const auto& e) { return e.first == 30; });
}
}  // namespace

bool Bot::startRiptideThrow(const BlockPos& target, std::string& error) {
    if (riptideBusy_ || pearlBusy_) {
        error = "a throw is already in progress";
        return false;
    }
    if (!player_.valid()) {
        error = "no player in a world";
        return false;
    }
    // Enchantment storage varies (legacy ench tag vs 1.26 components, which
    // this reader cannot see), so any trident is accepted here; the game only
    // launches when Riptide is actually on it, and the throw aborts early
    // when no boost happens.
    bool found = false;
    for (int i = 0; i < 36 && !found; ++i) found = player_.hotbar(i).name == "minecraft:trident";
    if (!found) {
        error = "no trident in your inventory (it needs the Riptide enchantment)";
        return false;
    }
    if (!player_.isInWater()) {
        error = "riptide requires being in water";
        return false;
    }
    if (auto snapshot = platform::WorldTracker::get().snapshot()) {
        BlockStateInterface blocks(snapshot);
        const BlockProps atTarget = blocks.props(target.x, target.y, target.z);
        const BlockProps belowTarget = blocks.props(target.x, target.y - 1, target.z);
        if (atTarget.fluid == Fluid::Lava || belowTarget.fluid == Fluid::Lava || atTarget.type == BlockType::Fire) {
            error = "refusing to riptide onto lava or fire";
            return false;
        }
    }
    riptideTarget_ = target;
    riptideBusy_ = true;
    riptidePhase_ = 0;
    riptideStartedTick_ = ticks_;
    riptidePrevSlot_ = riptideSlot_ = -1;
    return true;
}

bool Bot::tickRiptideThrow() {
    if (!riptideBusy_) return false;
    auto& player = player_;
    const auto finish = [&] {
        player.holdUseItem(false);
        if (riptidePrevSlot_ >= 0 && riptideSlot_ >= 0 && player.valid() && player.selectedSlot() == riptideSlot_)
            player.selectSlot(riptidePrevSlot_);
        riptideBusy_ = false;
        riptidePhase_ = 0;
        riptideChargeTick_ = 0;
        riptidePrevSlot_ = riptideSlot_ = -1;
    };
    if (!player.valid()) {
        finish();
        return false;
    }
    if (ticks_ - riptideStartedTick_ > 300) {
        const Vec3d pos = player.position();
        const double dx = pos.x - riptideThrowPos_.x, dz = pos.z - riptideThrowPos_.z;
        chat::error(std::format("Riptide to {} timed out (moved {:.1} blocks)", riptideTarget_,
                                std::sqrt(dx * dx + dz * dz)));
        finish();
        return false;
    }
    if (riptidePhase_ == 0) {  // prepare: bring a trident into the hand (prefer a detected Riptide one)
        if (player.inventoryMovePending()) return true;
        const int selected = player.selectedSlot();
        const auto isTrident = [](const HotbarStack& s) { return s.name == "minecraft:trident"; };
        if (isTrident(player.hotbar(selected))) {
            riptidePrevSlot_ = selected;
            riptideSlot_ = selected;
            riptidePhase_ = 1;
            return true;
        }
        if (riptidePrevSlot_ < 0) riptidePrevSlot_ = selected;
        for (int pass = 0; pass < 2; ++pass)
            for (int i = 0; i < 9; ++i) {
                const HotbarStack s = player.hotbar(i);
                if (!isTrident(s) || (pass == 0 && !hasRiptide(s))) continue;
                riptideSlot_ = i;
                player.selectSlot(i);
                riptidePhase_ = 1;
                return true;
            }
        for (int i = 9; i < 36; ++i) {
            if (!isTrident(player.hotbar(i))) continue;
            riptideSlot_ = selected;
            if (!player.swapSlots(i, selected)) {
                chat::error("Riptide: could not bring the trident to the hand");
                finish();
                return false;
            }
            return true;
        }
        chat::error("Riptide: no riptide trident found");
        finish();
        return false;
    }
    if (riptidePhase_ == 1) {  // aiming
        if (!player.isInWater()) {
            chat::error("Riptide aborted: no longer in water");
            finish();
            return false;
        }
        if (player.slotChangePending()) return true;
        const Vec3d eye = player.eyePosition();
        const Vec3d aim{riptideTarget_.x + 0.5, riptideTarget_.y + 1.0, riptideTarget_.z + 0.5};
        const float yaw = rotation_utils::calcRotationFromVec3d(eye, aim, player.rotation()).yaw;
        const Rotation wanted = riptideAim(eye, aim, yaw, eye.y);
        look_.updateTarget(wanted, true, false, player.rotation());
        const Rotation rot = player.rotation();
        float dyaw = std::abs(rot.yaw - wanted.yaw);
        while (dyaw > 180.f) dyaw -= 360.f;
        if (dyaw < 1.0f && std::abs(rot.pitch - wanted.pitch) < 1.0f) {
            // Riptide charges like a bow: hold use for a few ticks, launches on release.
            if (riptideChargeTick_ == 0) {
                releaseControl();
                riptideThrowPos_ = player.position();
                riptideChargeTick_ = ticks_;
            }
            player.holdUseItem(true);
            if (ticks_ - riptideChargeTick_ >= 10) {
                player.holdUseItem(false);
                riptidePhase_ = 2;
                riptideStartedTick_ = ticks_;
                riptideChargeTick_ = 0;
                logger::debug("riptide: launched at {}, yaw {:.1f} pitch {:.1f}", riptideTarget_, wanted.yaw,
                              wanted.pitch);
            }
        }
        return true;
    }
    // phase 2: wait for the boost, then for the landing to settle
    if (ticks_ - riptideStartedTick_ > 20) {
        const Vec3d p = player.position();
        const double mx = p.x - riptideThrowPos_.x, mz = p.z - riptideThrowPos_.z;
        if (mx * mx + mz * mz < 1.0) {
            chat::error("Riptide produced no boost (trident without Riptide, or no longer in water)");
            finish();
            return false;
        }
    }
    const Vec3d vel = player.velocity();
    const double speed2 = vel.x * vel.x + vel.y * vel.y + vel.z * vel.z;
    const Vec3d pos = player.position();
    const double dx = pos.x - riptideThrowPos_.x, dz = pos.z - riptideThrowPos_.z;
    const double moved = std::sqrt(dx * dx + dz * dz);
    if (speed2 > 4.0) return true;  // still flying from the boost
    if (moved > 3.0 && (player.onGround() || speed2 < 0.09)) {
        const double tx = pos.x - (riptideTarget_.x + 0.5), tz = pos.z - (riptideTarget_.z + 0.5);
        chat::info(std::format("Riptide traveled {:.1} blocks, landed {:.1} blocks from {} at {},{},{}",
                               moved, std::sqrt(tx * tx + tz * tz), riptideTarget_,
                               static_cast<int>(std::floor(pos.x)), static_cast<int>(std::floor(pos.y)),
                               static_cast<int>(std::floor(pos.z))));
        finish();
        return false;
    }
    return true;
}

// ---------------------------------------------------------- autoWaterClutch

void Bot::resetClutch(bool restoreSlot) {
    if (clutchPhase_ == ClutchPhase::Idle) return;
    if (restoreSlot && clutchPrevSlot_ >= 0 && clutchBucketSlot_ >= 0 && player_.valid() &&
        player_.selectedSlot() == clutchBucketSlot_)
        player_.selectSlot(clutchPrevSlot_);
    if (clutchLookDown_) manualLook_.reset();
    clutchPhase_ = ClutchPhase::Idle;
    clutchPrevSlot_ = -1;
    clutchBucketSlot_ = -1;
    clutchLandTick_ = 0;
    clutchPeakY_ = 0;
    clutchLookDown_ = false;
}

double Bot::clutchFallDistance() const {
    if (clutchPhase_ == ClutchPhase::Idle) return 0;
    return std::max(0.0, clutchPeakY_ - player_.position().y);
}

void Bot::tickWaterClutch() {
    const auto& settings = Settings::get();
    auto& player = player_;
    if (!player.valid()) {
        resetClutch(false);
        return;
    }
    const bool botBusy = input_.controlling() ||
                         (baritone_ && baritone_->control().mostRecentInControl() != nullptr);
    if (!settings.autoWaterClutch || player.isCreative() || platform::WorldTracker::get().dimension() == 1 ||
        botBusy || eating_) {
        resetClutch(true);
        return;
    }
    const Vec3d pos = player.position();
    const Vec3d vel = player.velocity();
    const bool airborne = !player.onGround() && !player.isInWater() && !player.isGliding() && !player.isFlying();
    if (clutchPhase_ == ClutchPhase::Idle) {
        if (airborne && vel.y < -0.02) {
            if (clutchPeakY_ < pos.y) clutchPeakY_ = pos.y;
            clutchPeakY_ = std::max(clutchPeakY_, pos.y);
            // Hold the bucket from the first tick of the fall.
            if (clutchBucketSlot_ < 0) {
                const int slot = inventory().findSlot("minecraft:water_bucket");
                if (slot >= 0) {
                    clutchPrevSlot_ = player.selectedSlot();
                    clutchBucketSlot_ = slot;
                    if (slot != clutchPrevSlot_) player.selectSlot(slot);
                    clutchPhase_ = ClutchPhase::Falling;
                    logger::debug("water clutch: bucket held (fall {:.1})", clutchPeakY_ - pos.y);
                    return;
                }
            }
        } else if (player.onGround() || player.isInWater()) {
            clutchPeakY_ = pos.y;
        }
        return;
    }
    if (player.isGliding() || player.isFlying()) {
        resetClutch(true);
        return;
    }
    clutchPeakY_ = std::max(clutchPeakY_, pos.y);
    const double fall = clutchPeakY_ - pos.y;
    if (clutchPhase_ == ClutchPhase::Falling) {
        if (!airborne) {  // landed without needing the clutch
            resetClutch(true);
            return;
        }
        if (fall >= settings.waterClutchMinFall) {
            if (!clutchLookDown_) {
                lookAt(player.rotation().yaw, 90.f);
                clutchLookDown_ = true;
            }
            if (player.selectedSlot() == clutchBucketSlot_) {
                player.useHeldItemWhenTargeting();
                // Fallback to our own ray trace when the game's pick is not a
                // readable block (26.71 moved the hit result; the clutch must
                // not depend on it alone).
                if (player.hotbar(clutchBucketSlot_).name == "minecraft:water_bucket") {
                    bool gamePickBlock = false;
                    if (auto* level = player.level()) {
                        const sdk::HitResult* hit = level->hitResult();
                        gamePickBlock = mem::isReadable(hit, sizeof(sdk::HitResult)) && hit->type == 0;
                    }
                    if (!gamePickBlock) {
                        if (auto snapshot = platform::WorldTracker::get().snapshot()) {
                            BlockStateInterface blocks(snapshot);
                            const Rotation down{player.rotation().yaw, 90.f};
                            if (rayTrace(blocks, player.eyePosition(), down, player.blockReachDistance()))
                                player.useHeldItem();
                        }
                    }
                }
            }
            if (player.hotbar(clutchBucketSlot_).name == "minecraft:bucket") {
                clutchPhase_ = ClutchPhase::Placed;
                logger::debug("water clutch: water placed after falling {:.1} blocks", fall);
            }
        }
        return;
    }
    // Placed: keep looking down until we land in the water, then scoop it back.
    if (!settings.waterClutchPickup) {
        if (player.isInWater()) resetClutch(true);
        return;
    }
    if (player.isInWater()) {
        if (!clutchLandTick_) clutchLandTick_ = ticks_;
        const uint64_t delayTicks = static_cast<uint64_t>(std::max(0.0, settings.waterClutchPickupDelayTicks) * 20.0);
        const std::string& held = player.hotbar(clutchBucketSlot_).name;
        if (held == "minecraft:water_bucket" || ticks_ - clutchLandTick_ > 60) {
            resetClutch(true);
            return;
        }
        if (held == "minecraft:bucket" && player.selectedSlot() == clutchBucketSlot_ &&
            ticks_ - clutchLandTick_ >= delayTicks && ticks_ % 3 == 0)
            player.useHeldItem();
        return;
    }
    if (player.onGround()) resetClutch(true);  // missed the water
}

// -------------------------------------------------------------- reset/diag

void Bot::resetAutoFeatures() {
    if (eating_) {
        player_.holdUseItem(false);
        if (eatPrevSlot_ >= 0 && player_.valid() && player_.selectedSlot() == eatSlot_)
            player_.selectSlot(eatPrevSlot_);
        eating_ = false;
        eatForced_ = false;
        eatPrevSlot_ = eatSlot_ = -1;
    }
    for (auto& rule : rules_) rule.wasTriggered = false;
    totemCooldownUntil_ = 0;
    if (effectBusy_) {
        player_.holdUseItem(false);
        if (effectPrevSlot_ >= 0 && player_.valid() && player_.selectedSlot() == effectSlot_)
            player_.selectSlot(effectPrevSlot_);
        effectBusy_ = false;
        effectPrevSlot_ = effectSlot_ = -1;
    }
    effectCooldownUntil_ = 0;
    if (equipBusy_) {
        if (equipPrevSlot_ >= 0 && equipHandSlot_ >= 0 && player_.valid() &&
            player_.selectedSlot() == equipHandSlot_)
            player_.selectSlot(equipPrevSlot_);
        equipBusy_ = false;
        equipPhase_ = 0;
        equipArmorSlot_ = equipHandSlot_ = equipPrevSlot_ = -1;
    }
    equipCooldownUntil_ = 0;
    if (shieldBlocking_) {
        player_.holdUseItem(false);
        if (!shieldOffhand_ && shieldPrevSlot_ >= 0 && shieldSlot_ >= 0 && player_.valid() &&
            player_.selectedSlot() == shieldSlot_)
            player_.selectSlot(shieldPrevSlot_);
        shieldBlocking_ = false;
        shieldOffhand_ = false;
        shieldSlot_ = shieldPrevSlot_ = -1;
    }
    shieldOverride_ = false;
    shieldPrevPos_.clear();
    if (escapeKind_) {
        if (escapeKind_ == 3) player_.stopBreaking();
        releaseControl();
        if (escapePrevSlot_ >= 0 && escapeSlot_ >= 0 && player_.valid() && player_.selectedSlot() == escapeSlot_)
            player_.selectSlot(escapePrevSlot_);
        escapeKind_ = 0;
        escapePrevSlot_ = escapeSlot_ = -1;
    }
    submergedTicks_ = 0;
    escapeCooldownUntil_ = 0;
    if (pearlBusy_) {
        if (pearlPrevSlot_ >= 0 && pearlSlot_ >= 0 && player_.valid() && player_.selectedSlot() == pearlSlot_)
            player_.selectSlot(pearlPrevSlot_);
        pearlBusy_ = false;
        pearlPhase_ = 0;
        pearlPrevSlot_ = pearlSlot_ = -1;
    }
    if (riptideBusy_) {
        if (riptidePrevSlot_ >= 0 && riptideSlot_ >= 0 && player_.valid() && player_.selectedSlot() == riptideSlot_)
            player_.selectSlot(riptidePrevSlot_);
        riptideBusy_ = false;
        riptidePhase_ = 0;
        riptidePrevSlot_ = riptideSlot_ = -1;
    }
    resetClutch(true);
    lookingHud_.update(L"", {0, 0, 0, 0}, false, 0, 0, 1.0);
}

std::string Bot::autoDiagText() {
    const auto& settings = Settings::get();
    std::string out;
    const auto tool = gamehooks::manualToolInfo();
    out += std::format("Manual auto tool: {} (switch back {})\n", tool.enabled ? "on" : "off",
                       settings.manualAutoToolSwitchBack ? "on" : "off");
    if (tool.active)
        out += std::format("  holding slot {} (was {}), target {}{}\n", tool.toolSlot, tool.originalSlot,
                           tool.pos ? std::format("{}", *tool.pos) : std::string("-"),
                           tool.userOverride ? " (you changed slot; leaving it alone)" : "");
    else
        out += "  not switching right now\n";
    out += std::format("Auto effects: {} (fire resistance {}, water breathing {}, night vision {}, poison {})\n",
                       settings.autoEffects ? "on" : "off",
                       player_.valid() ? player_.effectAmplifier("fire_resistance") : -1,
                       player_.valid() ? player_.effectAmplifier("water_breathing") : -1,
                       player_.valid() ? player_.effectAmplifier("night_vision") : -1,
                       player_.valid() ? player_.effectAmplifier("poison") : -1);
    out += std::format("Auto equip: {} (worn: {}, {}, {}, {})\n", settings.autoEquip ? "on" : "off",
                       player_.valid() ? player_.armor(0).name : std::string("?"),
                       player_.valid() ? player_.armor(1).name : std::string("?"),
                       player_.valid() ? player_.armor(2).name : std::string("?"),
                       player_.valid() ? player_.armor(3).name : std::string("?"));
    out += std::format("Rules: {} ({} rule(s))\n", rulesEnabled_ ? "on" : "off", rules_.size());
    out += std::format("Emergency escape: {} (hazard {})\n", settings.emergencyEscape ? "on" : "off",
                       escapeKind_ ? escapeHazard_ : std::string{"none"});
    out += std::format("Shield assist: {} ({}, offhand {})\n", settings.shieldAssist ? "on" : "off",
                       shieldBlocking_ ? std::format("blocking against {}", shieldThreat_) : std::string{"lowered"},
                       player_.valid() ? player_.offhand().name : std::string("?"));
    out += std::format("Auto totem: {} (offhand {})\n", settings.autoTotem ? "on" : "off",
                       player_.valid() ? player_.offhand().name : std::string("?"));
    out += std::format("Auto eat: {} below {} (food {}{})\n", settings.autoEat ? "on" : "off", settings.autoEatBelow,
                       player_.valid() ? player_.foodLevel() : -1,
                       eating_ ? std::format(", eating from slot {}", eatSlot_) : "");
    const bool nether = player_.valid() && platform::WorldTracker::get().dimension() == 1;
    out += std::format("Water clutch: {} (min fall {}, pickup {}{})\n", settings.autoWaterClutch ? "on" : "off",
                       settings.waterClutchMinFall, settings.waterClutchPickup ? "on" : "off",
                       nether ? " -- inactive in the Nether" : "");
    if (clutchPhase_ != ClutchPhase::Idle)
        out += std::format("  fall so far {:.1} blocks, bucket slot {}, looking down {}\n", clutchFallDistance(),
                           clutchBucketSlot_, clutchLookDown_ ? "yes" : "no");
    else
        out += "  not falling right now\n";
    return out;
}

// ------------------------------------------------------------ lookingAtHud

void Bot::tickAfk() {
    if (!afkEnabled_ || !player_.valid()) return;
    if (input_.controlling() || (baritone_ && baritone_->control().mostRecentInControl())) return;
    if (ticks_ < nextAfkJumpTick_) return;
    nextAfkJumpTick_ = ticks_ + 200;  // a hop every ~10 s keeps the session alive
    input_.set(Key::Jump, true);
    input_.setControlling(true);
}

void Bot::tickLookingHud() {
    const auto& settings = Settings::get();
    // FPS counter (tickLookingHud runs every frame).
    static ULONGLONG fpsWindowStart = 0;
    static int fpsFrames = 0;
    const ULONGLONG now = GetTickCount64();
    if (!fpsWindowStart) fpsWindowStart = now;
    if (++fpsFrames >= 1 && now - fpsWindowStart >= 1000) {
        fpsValue_ = fpsFrames;
        fpsFrames = 0;
        fpsWindowStart = now;
    }
    auto* client = sdk::ClientInstance::get();
    auto* localPlayer = client ? client->localPlayer() : nullptr;
    std::vector<std::wstring> lines;
    std::optional<RECT> rect;
    bool show = false;
    const bool anyWidget = settings.lookingAtHud || settings.hudShowPosition || settings.hudShowFps ||
                           settings.hudShowDimension || settings.hudShowHealthFood;
    if (anyWidget && localPlayer && player_.valid() && client->cursorGrabbedFlag() && gameWindowForeground()) {
        const auto wideOf = [](const std::string& value) { return std::wstring(value.begin(), value.end()); };
        if (settings.lookingAtHud) {
            if (auto* level = player_.level()) {
                const sdk::HitResult* hit = level->hitResult();
                auto snapshot = platform::WorldTracker::get().snapshot();
                if (mem::isReadable(hit, sizeof(sdk::HitResult)) && hit->type == 0 && snapshot) {
                    BlockStateInterface blocks(snapshot);
                    const auto& props = blocks.props(hit->block.x, hit->block.y, hit->block.z);
                    if (props.type != BlockType::Air && !props.name.empty())
                        lines.push_back(L"Block: " + wideOf(prettyBlockName(props.name)));
                }
            }
        }
        if (settings.hudShowPosition) {
            const Vec3d pos = player_.position();
            lines.push_back(std::format(L"XYZ: {:.0f} / {:.0f} / {:.0f}",
                                         std::floor(pos.x), std::floor(pos.y), std::floor(pos.z)));
        }
        if (settings.hudShowDimension) {
            const int dimension = platform::WorldTracker::get().dimension();
            lines.push_back(L"Dimension: " +
                            wideOf(dimension == 1 ? "Nether" : dimension == 2 ? "The End" : "Overworld"));
        }
        if (settings.hudShowFps) lines.push_back(std::format(L"FPS: {}", fpsValue_));
        if (settings.hudShowHealthFood)
            lines.push_back(std::format(L"Health: {:.0f}  Food: {}", player_.health(), player_.foodLevel()));
        rect = gameClientRect();
        show = rect.has_value();
    }
    std::wstring text;
    for (const auto& line : lines) {
        if (!text.empty()) text += L'\n';
        text += line;
    }
    lookingHud_.update(text, rect.value_or(RECT{0, 0, 0, 0}), show && !lines.empty(),
                       settings.lookingAtHudX, settings.lookingAtHudY, settings.lookingAtHudScale);
}

// ------------------------------------------------------------- render scans

void Bot::refreshRenderScans() {
    if (ticks_ - lastScanTick_ < 10) return;
    lastScanTick_ = ticks_;
    const auto& settings = Settings::get();
    auto snapshot = platform::WorldTracker::get().snapshot();
    dangerousBoxes_.clear();
    highlightBoxes_.clear();
    targetedBoxes_.clear();
    entityBoxes_.clear();
    if (!snapshot || !player_.valid() || !baritone_) return;

    const Vec3d feet = player_.position();
    BlockStateInterface blocks(snapshot);

    // renderTargetedBlocks: what the active process is going for, closest first.
    if (settings.renderTargetedBlocks) {
        std::vector<BlockPos> all;
        const auto add = [&](const std::vector<BlockPos>& positions) {
            all.insert(all.end(), positions.begin(), positions.end());
        };
        if (baritone_->mine().isActive()) add(baritone_->mine().targets());
        if (baritone_->getToBlock().isActive()) add(baritone_->getToBlock().targets());
        if (baritone_->farm().isActive()) add(baritone_->farm().targets());
        if (baritone_->trees().isActive()) add(baritone_->trees().targets());
        std::ranges::sort(all, [](const BlockPos& a, const BlockPos& b) { return a < b; });
        all.erase(std::unique(all.begin(), all.end()), all.end());
        const auto distSq = [&](const BlockPos& p) {
            const double dx = p.x + 0.5 - feet.x, dy = p.y + 0.5 - feet.y, dz = p.z + 0.5 - feet.z;
            return dx * dx + dy * dy + dz * dz;
        };
        std::ranges::sort(all, [&](const BlockPos& a, const BlockPos& b) { return distSq(a) < distSq(b); });
        const int limit = std::max(0, settings.targetedBlocksRenderLimit);
        if (static_cast<int>(all.size()) > limit) all.resize(static_cast<std::size_t>(limit));
        targetedBoxes_ = std::move(all);
    }

    const int cx = static_cast<int>(std::floor(feet.x)), cy = static_cast<int>(std::floor(feet.y)),
              cz = static_cast<int>(std::floor(feet.z));

    // renderDangerousBlocks
    if (settings.renderDangerousBlocks) {
        const int radius = std::clamp(settings.dangerousBlocksRadius, 0, 64);
        const auto isWaterAt = [&](int x, int y, int z) { return blocks.props(x, y, z).fluid == Fluid::Water; };
        for (int x = cx - radius; x <= cx + radius; ++x)
            for (int y = cy - radius; y <= cy + radius; ++y)
                for (int z = cz - radius; z <= cz + radius; ++z) {
                    const auto& props = blocks.props(x, y, z);
                    const std::string& name = props.name;
                    std::optional<Color> tint;
                    if (props.fluid == Fluid::Lava) {
                        // Lava inside a lake: skip it so lakes show their surface and shores.
                        const bool lake = isWaterAt(x + 1, y, z) || isWaterAt(x - 1, y, z) || isWaterAt(x, y, z + 1) ||
                                          isWaterAt(x, y, z - 1) || isWaterAt(x, y + 1, z);
                        if (!lake) tint = Color{255, 40, 40};
                    } else if (props.type == BlockType::Fire || name.contains("campfire")) {
                        tint = Color{255, 128, 0};
                    } else if (props.type == BlockType::Magma || props.type == BlockType::PowderSnow ||
                               props.type == BlockType::Cactus || props.type == BlockType::SweetBerryBush ||
                               name == "minecraft:wither_rose" || name == "minecraft:pointed_dripstone") {
                        tint = Color{255, 220, 0};
                    }
                    if (tint) dangerousBoxes_.push_back({{x, y, z}, *tint});
                }
        if (dangerousBoxes_.size() > 512) dangerousBoxes_.resize(512);
    }

    // #highlight
    if (!settings.highlightBlocks.empty()) {
        std::unordered_set<std::string> wanted;
        for (const auto& name : settings.highlightBlocks) wanted.insert(BlockFilter::normalize(name));
        const int radius = std::clamp(settings.highlightBlocksRadius, 0, 128);
        const auto& registry = BlockRegistry::get();
        const int minChunkX = (cx - radius) >> 4, maxChunkX = (cx + radius) >> 4;
        const int minChunkZ = (cz - radius) >> 4, maxChunkZ = (cz + radius) >> 4;
        for (int chunkX = minChunkX; chunkX <= maxChunkX; ++chunkX)
            for (int chunkZ = minChunkZ; chunkZ <= maxChunkZ; ++chunkZ) {
                const auto chunk = snapshot->chunk(chunkX, chunkZ);
                if (!chunk) continue;
                for (int x = chunkX * 16; x < chunkX * 16 + 16; ++x) {
                    if (std::abs(x - cx) > radius) continue;
                    for (int z = chunkZ * 16; z < chunkZ * 16 + 16; ++z) {
                        if (std::abs(z - cz) > radius) continue;
                        for (int y = std::max(snapshot->minY(), cy - radius); y < std::min(snapshot->maxY(), cy + radius + 1);
                             ++y) {
                            const auto& props = registry.props(chunk->get(x & 15, y, z & 15));
                            if (props.type == BlockType::Air || !wanted.contains(props.name)) continue;
                            highlightBoxes_.push_back({{x, y, z}, oreDropColor(props.name)});
                        }
                    }
                }
            }
        const auto distSq = [&](const platform::PathRenderer::Frame::ColoredBox& box) {
            const double dx = box.pos.x + 0.5 - feet.x, dy = box.pos.y + 0.5 - feet.y, dz = box.pos.z + 0.5 - feet.z;
            return dx * dx + dy * dy + dz * dz;
        };
        std::ranges::sort(highlightBoxes_, [&](const auto& a, const auto& b) { return distSq(a) < distSq(b); });
        if (highlightBoxes_.size() > 384) highlightBoxes_.resize(384);
    }

    // Entity outlines. With renderEntities off (the default) only the entities
    // an active process is about are boxed: the animals of #animals, the
    // targets of #follow, and the fishing bobber while #fish runs. With
    // renderEntities on, every nearby entity is boxed (items tiny and yellow,
    // players cyan, hostiles red, everything else green).
    {
        const bool globalEntities = settings.renderEntities;
        const bool animalsActive = baritone_->animals().isActive();
        const bool followActive = baritone_->follow().isActive();
        const bool fishingActive = baritone_->fishing().isActive();
        if (globalEntities || animalsActive || followActive || fishingActive) {
            static constexpr const char* hostileParts[] = {
                "zombie", "skeleton", "spider", "creeper", "enderman", "blaze", "ghast", "witch", "piglin",
                "drowned", "husk", "stray", "phantom", "warden", "silverfish", "endmite", "guardian", "wither",
                "ravager", "pillager", "vindicator", "evoker", "vex", "bogged", "breeze", "hoglin", "zoglin"};
            const int radius = std::clamp(settings.entitiesRenderRadius, 0, 256);
            std::unordered_set<uint64_t> followingIds;
            if (followActive)
                for (const auto& followed : baritone_->follow().following()) followingIds.insert(followed.id);
            std::string speciesToken = baritone_->animals().species();
            if (speciesToken.starts_with("minecraft:")) speciesToken.erase(0, 10);
            const auto speciesTid = baritone_->animals().typeIdFor(baritone_->animals().species());
            struct Candidate {
                platform::PathRenderer::Frame::EntityBox box;
                double distance = 0;
            };
            std::vector<Candidate> candidates;
            for (const auto& entity : player_.entities()) {
                const double distance = (entity.position - feet).lengthSq();
                if (distance > static_cast<double>(radius) * radius) continue;
                double width = 0.8, height = 1.8;
                Color tint{80, 255, 120};
                if (entity.type.contains("enderman") || entity.type.contains("warden")) height = 2.9;
                else if (entity.type.contains("spider")) { width = 1.4; height = 0.9; }
                else if (entity.type.contains("ghast")) { width = height = 4.0; }
                else if (entity.type.contains("phantom")) { width = 2.0; height = 0.9; }
                else if (entity.type.contains("ravager")) { width = 1.8; height = 2.2; }
                else if (entity.type.contains("slime") || entity.type.contains("magma_cube")) { width = height = 0.8; }
                if (globalEntities) {
                    if (entity.isItem) {
                        width = height = 0.4;
                        tint = {255, 220, 0};
                    } else if (entity.isPlayer) {
                        tint = {0, 220, 255};
                    } else if (!entity.isItem && !entity.isPlayer) {
                        for (const char* part : hostileParts)
                            if (entity.type.find(part) != std::string::npos) { tint = {255, 60, 60}; break; }
                    }
                } else if (fishingActive && (entity.type == "minecraft:fishing_hook" ||
                                             (baritone_->fishing().bobberId() != 0 &&
                                              entity.id == baritone_->fishing().bobberId()))) {
                    width = height = 0.35;
                    tint = {255, 220, 0};
                } else if (followActive && followingIds.contains(entity.id)) {
                    tint = {0, 220, 255};
                } else if (animalsActive &&
                           (entity.type == baritone_->animals().species() ||
                            (speciesTid && entity.typeId == *speciesTid) ||
                            (!speciesToken.empty() && entity.type.find(speciesToken) != std::string::npos))) {
                    tint = {80, 255, 120};
                } else {
                    continue;
                }
                const Vec3d& pos = entity.position;
                candidates.push_back({{{pos.x - width / 2, pos.y, pos.z - width / 2},
                                       {pos.x + width / 2, pos.y + height, pos.z + width / 2}, tint},
                                      distance});
            }
            std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) { return a.distance < b.distance; });
            if (candidates.size() > 128) candidates.resize(128);
            for (auto& candidate : candidates) entityBoxes_.push_back(candidate.box);
        }
    }

    // renderSpawnableBlocks: underground cells a mob could spawn in (air over
    // solid, roofed from the sky). True light levels are not in the snapshot,
    // so this is the sky-exposure approximation, refreshed on its own cadence.
    if (!settings.renderSpawnableBlocks) {
        spawnableBoxes_.clear();
    } else if (ticks_ - lastSpawnScanTick_ >= 40) {
        lastSpawnScanTick_ = ticks_;
        spawnableBoxes_.clear();
        const int radius = std::clamp(settings.spawnableBlocksRadius, 0, 48);
        const int topY = std::min(snapshot->maxY() - 1, cy + 24);
        for (int x = cx - radius; x <= cx + radius && spawnableBoxes_.size() < 256; ++x)
            for (int z = cz - radius; z <= cz + radius && spawnableBoxes_.size() < 256; ++z) {
                if (!blocks.isLoadedLive(x, z)) continue;
                bool skyBlocked = false;
                for (int y = topY; y > snapshot->minY(); --y) {
                    const BlockProps& props = blocks.props(x, y, z);
                    if (!skyBlocked) {
                        if (props.collides) skyBlocked = true;
                        continue;
                    }
                    if (props.type == BlockType::Air && blocks.props(x, y - 1, z).collides) {
                        spawnableBoxes_.push_back({{x, y, z}, {190, 90, 255}});
                        break;
                    }
                }
            }
    }

    // structureFinder + #findbiome: count signature blocks per chunk column on
    // a slow cadence (the upward range is clamped per dimension to bound cost).
    if ((settings.structureFinder || !biomeSearch_.empty()) && ticks_ - lastStructureScanTick_ >= 60) {
        lastStructureScanTick_ = ticks_;
        static const std::unordered_set<std::string> wanted = [] {
            std::unordered_set<std::string> names;
            for (const auto& name : structureSignatureBlocks()) names.insert(name);
            for (const auto& name : biomeHeuristicBlocks()) names.insert(name);
            return names;
        }();
        const int dimension = snapshot->dimension();
        const int yMax = dimension == 2 ? std::min(snapshot->maxY(), 160) : dimension == 1 ? 96 : 64;
        const int yMin = snapshot->minY();
        const auto& registry = BlockRegistry::get();
        std::map<std::string, int> aggregate;
        const int centerChunkX = cx >> 4, centerChunkZ = cz >> 4;
        for (int chunkX = centerChunkX - 3; chunkX <= centerChunkX + 3; ++chunkX)
            for (int chunkZ = centerChunkZ - 3; chunkZ <= centerChunkZ + 3; ++chunkZ) {
                const auto chunk = snapshot->chunk(chunkX, chunkZ);
                if (!chunk) continue;
                std::map<std::string, int> counts;
                for (int x = chunkX * 16; x < chunkX * 16 + 16; ++x)
                    for (int z = chunkZ * 16; z < chunkZ * 16 + 16; ++z)
                        for (int y = yMin; y < yMax; ++y) {
                            const auto& props = registry.props(chunk->get(x & 15, y, z & 15));
                            if (wanted.contains(props.name)) counts[props.name]++;
                        }
                for (const auto& [name, count] : counts) aggregate[name] += count;
                if (settings.structureFinder) {
                    if (const auto type = classifyStructure(counts)) {
                        const int centerX = chunkX * 16 + 8, centerZ = chunkZ * 16 + 8;
                        const std::string key = std::format("{}|{}|{}|{}", *type, dimension, centerX >> 7, centerZ >> 7);
                        if (announcedStructures_.insert(key).second) {
                            std::string slug;
                            for (char ch : *type) {
                                if (ch == ' ' || ch == '(' || ch == ')') slug += '_';
                                else slug += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                            }
                            while (!slug.empty() && slug.back() == '_') slug.pop_back();
                            baritone::Waypoint waypoint;
                            waypoint.tag = "structure";
                            waypoint.name = std::format("{}_at_{}_{}_{}", slug, centerX, cy, centerZ);
                            waypoint.pos = {centerX, cy, centerZ};
                            waypoint.dimension = dimension;
                            waypoint.createdAt = std::chrono::duration_cast<std::chrono::seconds>(
                                                     std::chrono::system_clock::now().time_since_epoch())
                                                     .count();
                            waypoints_.add(waypoint);
                            chat::info(std::format("Structure detected: {} around {}, {}, {} (waypoint '{}' saved)",
                                                    *type, centerX, cy, centerZ, waypoint.name));
                        }
                    }
                }
            }
        if (!biomeSearch_.empty() && biomeHeuristicMatches(biomeSearch_, aggregate)) {
            chat::info(std::format("#findbiome: {}-like terrain detected around {}, {}, {}", biomeSearch_, cx, cy, cz));
            biomeSearch_.clear();
        }
    }
}

// ------------------------------------------------------------------- gather

void Bot::startGather(bool remaining, std::vector<std::string> chests) {
    if (schematicLoading()) throw std::invalid_argument("Wait for the schematic to finish loading");
    if (!player_.valid() || !schematics_.loaded()) throw std::invalid_argument("Enter a world and load a schematic first");
    if (!gather_)
        throw std::invalid_argument("Gather is unavailable (bot not started)");
    for (const auto& chest : chests)
        if (!baritone_->storage().locations().contains(chest))
            throw std::invalid_argument("Unknown registered chest: " + chest + " (register it with #storage add)");
    gatherPendingChests_ = chests;
    if (remaining) {
        gatherAfterSurvey_ = true;
        startSchematicSurvey(true);
        chat::info("#gather remaining: counting what the placement still misses; gathering starts when the count finishes");
        return;
    }
    std::map<std::string, int> materials;
    for (const auto& [item, count] : schematics_.materials().blocks)
        materials[item] = static_cast<int>(std::min<uint64_t>(count, 1000000));
    gather_->start(std::move(materials), std::move(chests), recipeBook_);
}

void Bot::tickGather() {
    if (gather_ && gather_->active()) gather_->tick();
}

std::string Bot::gatherListStatus() {
    if (gather_ && !gather_->materials().empty()) return gather_->statusMaterials();
    if (!schematics_.loaded()) return {};
    if (gatherListRevision_ != schematics_.revision()) {
        gatherListRevision_ = schematics_.revision();
        gatherListCache_.clear();
        for (const auto& [item, count] : schematics_.materials().blocks)
            gatherListCache_.push_back({item, static_cast<int>(std::min<uint64_t>(count, 1000000))});
    }
    const auto& excluded = Settings::get().gatherExclude;
    std::string out;
    for (const auto& [item, needed] : gatherListCache_) {
        if (!out.empty()) out += ';';
        const int have = player_.valid() ? std::min(needed, player_.countItem(item)) : 0;
        const char* state = !baritone::GatherProcess::mineBlocksFor(item).empty()
                                ? "GATHERING"
                                : baritone::GatherProcess::isCraftable(item, recipeBook_) ? "NEEDSCRAFT" : "CANTCRAFT";
        out += std::format("{}:{}/{}:{}:{}", item, have, needed, state,
                           std::ranges::find(excluded, BlockFilter::normalize(item)) != excluded.end() ? 1 : 0);
    }
    return out;
}

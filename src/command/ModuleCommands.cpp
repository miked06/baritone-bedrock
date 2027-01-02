#include "command/ModuleCommands.h"
#include <chrono>
#include <filesystem>
#include <format>
#include <cmath>
#include <fstream>
#include <sstream>
#include "baritone/schematic/PreviewExport.h"
#include "baritone/pathing/RailPath.h"
#include "baritone/task/WorkflowTemplates.h"
#include "baritone/task/DiagnosticBundle.h"
#include "baritone/schematic/RoadPlan.h"
#include "PreviewViewerAssets.h"
#include "baritone/schematic/Schematic.h"
#include "baritone/schematic/SchematicExport.h"
#include "core/Bot.h"
#include "sdk/Recipes.h"
#include "sdk/Containers.h"
#include "core/Chat.h"
#include "core/Paths.h"
#include "core/GameVersion.h"
#include "memory/Signatures.h"
#include "memory/Memory.h"
#include "platform/GhostTexturePack.h"
#include "platform/PathRenderer.h"

namespace command {
void registerModuleCommands(CommandManager& manager, Bot& bot) {
    manager.add({{"autodiag"}, "autodiag", "Show what the manual auto tool, auto eat and the water clutch currently see", [&bot](const Args& args) {
        if (!args.empty()) throw CommandError("Usage: #autodiag");
        const std::string text = bot.autoDiagText();
        std::size_t start = 0;
        while (start < text.size()) {
            const std::size_t end = text.find('\n', start);
            chat::info(text.substr(start, end == std::string::npos ? std::string::npos : end - start));
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }});
    manager.add({{"fish"}, "fish [deposit <chest>] [cook <furnace> [threshold]] [trashjunk]|stop|status", "Fish from nearby water: cast, reel in on a bite and repeat; with deposit/cook the session tracks catches, cooks raw fish at a registered furnace and deposits at a registered chest (trashjunk also deposits junk)", [&bot](const Args& args) {
        auto& session = bot.fishSessionProcess();
        auto& fishing = bot.baritone().fishing();
        if (args.size() == 1 && args[0] == "status") {
            if (session.active())
                chat::info(std::format("Fishing session running: {} fish, {} junk, {} treasure caught", session.fishCaught(), session.junkCaught(), session.treasureCaught()));
            else
                chat::info(fishing.isActive() ? fishing.displayName() : "Fishing idle");
            if (!session.failure().empty()) chat::error(session.failure());
            else if (!fishing.failure().empty()) chat::error(fishing.failure());
            return;
        }
        if (args.size() == 1 && args[0] == "stop") {
            session.stop();
            fishing.onLostControl();
            chat::info(std::format("Fishing stopped ({} fish, {} junk, {} treasure caught)", session.fishCaught(), session.junkCaught(), session.treasureCaught()));
            return;
        }
        std::string deposit, cook;
        int threshold = 16;
        bool trash = false;
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (args[i] == "deposit" && i + 1 < args.size())
                deposit = args[++i];
            else if (args[i] == "cook" && i + 1 < args.size()) {
                cook = args[++i];
                if (i + 1 < args.size()) {
                    const std::string& next = args[i + 1];
                    if (!next.empty() && std::all_of(next.begin(), next.end(), [](unsigned char c) { return std::isdigit(c); })) {
                        threshold = parseInt(next, "cook threshold");
                        ++i;
                    }
                }
            } else if (args[i] == "trashjunk")
                trash = true;
            else
                throw CommandError("Usage: #fish [deposit <chest>] [cook <furnace> [threshold]] [trashjunk]; stop; status");
        }
        if (threshold < 1 || threshold > 2304) throw CommandError("Cook threshold must be 1..2304");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        const auto& locations = bot.baritone().storage().locations();
        if (!deposit.empty() && !locations.contains(deposit)) throw CommandError("Register the deposit chest with #storage add first");
        if (!cook.empty() && !locations.contains(cook)) throw CommandError("Register the furnace with #storage add first (a furnace block works as a storage location)");
        bot.cancelAll();
        bot.prepareTasks();
        session.start(deposit, cook, threshold, trash);
        chat::info("Fishing started: stand near water with a rod in your hotbar");
    }});
    manager.add({{"pen"}, "pen <species> <depositLoc> [babies] [keep] [radius] [growSeconds]|stop|status", "Breeding-pen loop: breed the herd, wait for babies to grow, harvest adults down to the kept population, deposit products at a registered chest, repeat (species: cow, mooshroom, sheep, chicken, pig, rabbit)", [&bot](const Args& args) {
        auto& loop = bot.penLoopProcess();
        if (args.size() == 1 && args[0] == "stop") {
            loop.stop();
            chat::info(std::format("Pen loop stopped ({} cycle(s), {} babies bred, {} harvested)", loop.cycles(), loop.babiesBred(), loop.harvested()));
            return;
        }
        if (args.size() == 1 && args[0] == "status") {
            chat::info(loop.active() ? std::format("Pen loop running: {} cycle(s), {} babies bred, {} harvested", loop.cycles(), loop.babiesBred(), loop.harvested())
                                     : std::format("Pen loop idle ({} cycle(s) done)", loop.cycles()));
            if (!loop.failure().empty()) chat::error(loop.failure());
            return;
        }
        if (args.size() < 2 || args.size() > 6) throw CommandError("Usage: #pen <species> <depositLoc> [babies] [keep] [radius] [growSeconds]; stop; status");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        const auto& locations = bot.baritone().storage().locations();
        if (!locations.contains(args[1])) throw CommandError("Register the deposit chest with #storage add first");
        const int babies = args.size() >= 3 ? parseInt(args[2], "babies") : 4;
        const int keep = args.size() >= 4 ? parseInt(args[3], "keep") : 4;
        const int radius = args.size() >= 5 ? parseInt(args[4], "radius") : 16;
        const int growSeconds = args.size() >= 6 ? parseInt(args[5], "grow seconds") : 1500;
        if (babies < 1 || babies > 64 || keep < 2 || keep > 256 || radius < 1 || radius > 64 || growSeconds < 5 || growSeconds > 7200)
            throw CommandError("Babies 1..64, keep 2..256, radius 1..64, grow seconds 5..7200");
        bot.cancelAll();
        bot.prepareTasks();
        try {
            loop.start(args[0], args[1], babies, keep, radius, growSeconds);
        } catch (const std::exception& error) {
            throw CommandError(error.what());
        }
        chat::info(std::format("Pen loop started for {}: breed {} babies, keep {} adults, deposit at '{}'", args[0], babies, keep, args[1]));
    }});
    manager.add({{"useitem"}, "useitem", "Dev: right-click use the held item once (spawn eggs, bottles...)", [&bot](const Args& args) {
        if (!args.empty()) throw CommandError("Usage: #useitem");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        bot.runInTick([&bot] { bot.player().useHeldItem(); });
        chat::info("Used held item");
    }});
    manager.add({{"cure"}, "cure; status; stop", "Cure the nearest zombie villager: splash weakness, feed a golden apple and wait for the cure (items must be in the inventory)", [&bot](const Args& args) {
        auto& cure = bot.baritone().cure();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(cure.isActive() ? cure.displayName() : "Curing idle");
            if (!cure.failure().empty()) chat::error(cure.failure());
            return;
        }
        if (args.size() == 1 && args[0] == "stop") { cure.onLostControl(); chat::info("Curing stopped"); return; }
        if (!args.empty()) throw CommandError("Usage: #cure; status; stop");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        bot.cancelAll();
        try { cure.start(); } catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info("Curing started: stand near a zombie villager with a splash weakness potion and a golden apple");
    }});
    manager.add({{"autoeffects"}, "autoeffects on|off|status", "Manage effects: milk away negatives, drink fire resistance in the Nether, water breathing in water and night vision in darkness (setting autoEffects)", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #autoeffects on|off|status");
        auto& settings = baritone::Settings::get();
        if (args[0] == "status") {
            chat::info(std::format("Auto effects {} (fire resistance {}, water breathing {}, night vision {}, poison {})",
                                   settings.autoEffects ? "on" : "off",
                                   bot.player().valid() ? bot.player().effectAmplifier("fire_resistance") : -1,
                                   bot.player().valid() ? bot.player().effectAmplifier("water_breathing") : -1,
                                   bot.player().valid() ? bot.player().effectAmplifier("night_vision") : -1,
                                   bot.player().valid() ? bot.player().effectAmplifier("poison") : -1));
            return;
        }
        if (args[0] != "on" && args[0] != "off") throw CommandError("Usage: #autoeffects on|off|status");
        settings.autoEffects = args[0] == "on";
        bot.saveSettings();
        chat::info(std::format("Auto effects {}", settings.autoEffects ? "on" : "off"));
    }});
    manager.add({{"pearl"}, "pearl <x> <y> <z>|status", "Throw an ender pearl at a target block with a simulated ballistic aim (~ offsets allowed); refuses lava/fire landings", [&bot](const Args& args) {
        if (args.size() == 1 && args[0] == "status") {
            chat::info(std::format("Pearl throw {}", bot.pearlBusy() ? "in progress" : "idle"));
            return;
        }
        if (args.size() != 3) throw CommandError("Usage: #pearl <x> <y> <z> (use ~ for relative) or #pearl status");
        const auto pos = bot.player().position();
        const int cur[3] = {static_cast<int>(std::floor(pos.x)), static_cast<int>(std::floor(pos.y)),
                            static_cast<int>(std::floor(pos.z))};
        int coords[3];
        for (int i = 0; i < 3; ++i) {
            const std::string& token = args[i];
            coords[i] = !token.empty() && token[0] == '~'
                            ? cur[i] + (token.size() > 1 ? parseInt(token.substr(1), "coordinate") : 0)
                            : parseInt(token, "coordinate");
        }
        std::string error;
        if (!bot.startPearlThrow({coords[0], coords[1], coords[2]}, error)) throw CommandError(error);
        chat::info(std::format("Throwing a pearl at {},{},{}", coords[0], coords[1], coords[2]));
    }});
    manager.add({{"rule"}, "rule <add <trigger> <action...>|list|remove <index>|clear|on|off|status>", "Bind automations together (this session only): triggers health<N, hunger<N, invfull, hostile[:dist], item:<name>, noitem:<name>; actions eat, flee, stop, goto x y z, deposit <location> <item> <count>", [&bot](const Args& args) {
        auto usage = [] { throw CommandError("Usage: #rule add <trigger> <action...> | list | remove <index> | clear | on | off | status"); };
        if (args.empty() || args[0] == "status") {
            chat::info(std::format("Rules {} ({} rule(s))", bot.rulesEnabled() ? "on" : "off", bot.rules().size()));
            return;
        }
        if (args[0] == "on" || args[0] == "off") {
            if (args.size() != 1) usage();
            bot.setRulesEnabled(args[0] == "on");
            chat::info(std::format("Rules {}", bot.rulesEnabled() ? "on" : "off"));
            return;
        }
        if (args[0] == "clear") {
            if (args.size() != 1) usage();
            bot.clearRules();
            chat::info("Rules cleared");
            return;
        }
        if (args[0] == "list") {
            if (args.size() != 1) usage();
            if (bot.rules().empty()) chat::info("No rules");
            for (std::size_t i = 0; i < bot.rules().size(); ++i) {
                const auto& r = bot.rules()[i];
                std::string extra;
                if (r.action == "goto") extra = std::format(" {},{},{}", r.actionPos.x, r.actionPos.y, r.actionPos.z);
                if (r.action == "deposit") extra = std::format(" {} {} {}", r.actionLocation, r.actionItem, r.actionCount);
                chat::info(std::format("{}. {} -> {}{}", i, r.triggerText, r.action, extra));
            }
            return;
        }
        if (args[0] == "remove") {
            if (args.size() != 2) usage();
            if (!bot.removeRule(static_cast<std::size_t>(parseInt(args[1], "rule index"))))
                throw CommandError("No rule at that index (see #rule list)");
            chat::info("Rule removed");
            return;
        }
        if (args[0] != "add" || args.size() < 3) usage();
        Bot::Rule rule;
        rule.triggerText = args[1];
        const std::string& trig = args[1];
        const auto normalizeItem = [](std::string item) {
            if (item.find(':') == std::string::npos) item = "minecraft:" + item;
            return item;
        };
        if (trig.starts_with("health<")) {
            rule.triggerKind = 1;
            rule.triggerValue = parseInt(trig.substr(7), "health threshold");
            if (rule.triggerValue < 1 || rule.triggerValue > 20) throw CommandError("health threshold must be 1..20");
        } else if (trig.starts_with("hunger<")) {
            rule.triggerKind = 2;
            rule.triggerValue = parseInt(trig.substr(7), "hunger threshold");
            if (rule.triggerValue < 1 || rule.triggerValue > 20) throw CommandError("hunger threshold must be 1..20");
        } else if (trig == "invfull") {
            rule.triggerKind = 3;
        } else if (trig == "hostile") {
            rule.triggerKind = 4;
            rule.triggerValue = 8;
        } else if (trig.starts_with("hostile:")) {
            rule.triggerKind = 4;
            rule.triggerValue = parseInt(trig.substr(8), "hostile distance");
            if (rule.triggerValue < 1 || rule.triggerValue > 64) throw CommandError("hostile distance must be 1..64");
        } else if (trig.starts_with("noitem:")) {
            rule.triggerKind = 6;
            rule.triggerItem = normalizeItem(trig.substr(7));
        } else if (trig.starts_with("item:")) {
            rule.triggerKind = 5;
            rule.triggerItem = normalizeItem(trig.substr(5));
        } else {
            throw CommandError("Unknown trigger: use health<N, hunger<N, invfull, hostile[:dist], item:<name> or noitem:<name>");
        }
        rule.action = args[2];
        const Args rest(args.begin() + 3, args.end());
        if (rule.action == "eat" || rule.action == "flee" || rule.action == "stop") {
            if (!rest.empty()) throw CommandError(std::format("Action {} takes no arguments", rule.action));
        } else if (rule.action == "goto") {
            if (rest.size() != 3) throw CommandError("Usage: goto <x> <y> <z>");
            const auto p = bot.player().position();
            rule.actionPos = {parseCoord(rest[0], static_cast<int>(std::floor(p.x)), "x"),
                              parseCoord(rest[1], static_cast<int>(std::floor(p.y)), "y"),
                              parseCoord(rest[2], static_cast<int>(std::floor(p.z)), "z")};
        } else if (rule.action == "deposit") {
            if (rest.size() != 3) throw CommandError("Usage: deposit <location> <item> <count>");
            if (!bot.baritone().storage().locations().contains(rest[0]))
                throw CommandError(std::format("Unknown storage location: {}", rest[0]));
            rule.actionLocation = rest[0];
            rule.actionItem = normalizeItem(rest[1]);
            rule.actionCount = parseInt(rest[2], "deposit count");
            if (rule.actionCount < 1 || rule.actionCount > 2304) throw CommandError("deposit count must be 1..2304");
        } else {
            throw CommandError("Unknown action: use eat, flee, stop, goto <x> <y> <z> or deposit <location> <item> <count>");
        }
        bot.addRule(std::move(rule));
        chat::info(std::format("Rule added: {} -> {}", trig, args[2]));
    }});
    manager.add({{"smith"}, "smith <station> <inputSlot> <materialSlot> [templateSlot] [repeats]|status", "Upgrade or trim an item at a registered smithing table (slots 0-35; template optional; repeats 1-64)", [&bot](const Args& args) {
        auto& process = bot.baritone().smith();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(process.isActive() ? std::format("Smithing in progress: {}/{}", process.done(), process.done())
                                           : (process.succeeded() ? "Smithing complete" : "Smithing idle"));
            if (!process.failure().empty()) chat::error(process.failure());
            return;
        }
        if (args.size() < 3 || args.size() > 5) throw CommandError("Usage: #smith <station> <inputSlot> <materialSlot> [templateSlot] [repeats]; status");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        bot.prepareTasks();
        const auto& locations = bot.baritone().storage().locations();
        const auto found = locations.find(args[0]);
        if (found == locations.end()) throw CommandError("Register the smithing table with #storage add first");
        const int inputSlot = parseInt(args[1], "input slot"), materialSlot = parseInt(args[2], "material slot");
        int templateSlot = -1, repeats = 1;
        if (args.size() >= 4) templateSlot = parseInt(args[3], "template slot");
        if (args.size() == 5) repeats = parseInt(args[4], "repeats");
        if (inputSlot < 0 || inputSlot > 35 || materialSlot < 0 || materialSlot > 35 ||
            templateSlot < -1 || templateSlot > 35 || repeats < 1 || repeats > 64)
            throw CommandError("Slots must be 0..35 (template -1 or omitted) and repeats 1..64");
        bot.cancelAll();
        try { process.start(found->second, inputSlot, materialSlot, templateSlot, repeats); }
        catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info(std::format("Smithing {}x at {} (input slot {}, material slot {}{})", repeats, args[0], inputSlot, materialSlot,
                               templateSlot >= 0 ? std::format(", template slot {}", templateSlot) : std::string{}));
    }});
    manager.add({{"stonecut"}, "stonecut <station> <inputSlot> <outputItem> [repeats]|status", "Cut stone-family blocks at a registered stonecutter (input slot 0-35)", [&bot](const Args& args) {
        auto& process = bot.baritone().stonecut();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(process.isActive() ? std::format("Stonecutting in progress: {}/{}", process.done(), process.done())
                                           : (process.succeeded() ? "Stonecutting complete" : "Stonecutting idle"));
            if (!process.failure().empty()) chat::error(process.failure());
            return;
        }
        if (args.size() < 3 || args.size() > 4) throw CommandError("Usage: #stonecut <station> <inputSlot> <outputItem> [repeats]; status");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        bot.prepareTasks();
        const auto& locations = bot.baritone().storage().locations();
        const auto found = locations.find(args[0]);
        if (found == locations.end()) throw CommandError("Register the stonecutter with #storage add first");
        const int inputSlot = parseInt(args[1], "input slot");
        const int repeats = args.size() == 4 ? parseInt(args[3], "repeats") : 1;
        bot.cancelAll();
        try { process.start(found->second, inputSlot, args[2], repeats); }
        catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info(std::format("Stonecutting {}x {} at {} (input slot {})", repeats, args[2], args[0], inputSlot));
    }});
    manager.add({{"cartography"}, "cartography <station> <inputSlot> <additionalSlot> [repeats]|status", "Clone/zoom/lock a map at a registered cartography table (filled map + empty map/glass pane/compass; slots 0-35)", [&bot](const Args& args) {
        auto& process = bot.baritone().cartography();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(process.isActive() ? std::format("Cartography in progress: {}/{}", process.done(), process.done())
                                           : (process.succeeded() ? "Cartography complete" : "Cartography idle"));
            if (!process.failure().empty()) chat::error(process.failure());
            return;
        }
        if (args.size() < 3 || args.size() > 4) throw CommandError("Usage: #cartography <station> <inputSlot> <additionalSlot> [repeats]; status");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        bot.prepareTasks();
        const auto& locations = bot.baritone().storage().locations();
        const auto found = locations.find(args[0]);
        if (found == locations.end()) throw CommandError("Register the cartography table with #storage add first");
        const int inputSlot = parseInt(args[1], "input slot"), additionalSlot = parseInt(args[2], "additional slot");
        const int repeats = args.size() == 4 ? parseInt(args[3], "repeats") : 1;
        bot.cancelAll();
        try { process.start(found->second, inputSlot, additionalSlot, repeats); }
        catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info(std::format("Cartography {}x at {} (map slot {}, additional slot {})", repeats, args[0], inputSlot, additionalSlot));
    }});
    manager.add({{"brew"}, "brew <station> <fuelSlot> <ingredientSlot> <bottleSlot> [repeats]|status", "Brew potions at a registered brewing stand (blaze powder + ingredient + water bottles; slots 0-35)", [&bot](const Args& args) {
        auto& process = bot.baritone().brew();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(process.isActive() ? std::format("Brewing in progress: {}/{}", process.done(), process.done())
                                           : (process.succeeded() ? "Brewing complete" : "Brewing idle"));
            if (!process.failure().empty()) chat::error(process.failure());
            return;
        }
        if (args.size() < 4 || args.size() > 5) throw CommandError("Usage: #brew <station> <fuelSlot> <ingredientSlot> <bottleSlot> [repeats]; status");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        bot.prepareTasks();
        const auto& locations = bot.baritone().storage().locations();
        const auto found = locations.find(args[0]);
        if (found == locations.end()) throw CommandError("Register the brewing stand with #storage add first");
        const int fuelSlot = parseInt(args[1], "fuel slot"), ingredientSlot = parseInt(args[2], "ingredient slot"),
                  bottleSlot = parseInt(args[3], "bottle slot");
        const int repeats = args.size() == 5 ? parseInt(args[4], "repeats") : 1;
        bot.cancelAll();
        try { process.start(found->second, fuelSlot, ingredientSlot, bottleSlot, repeats); }
        catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info(std::format("Brewing {}x at {} (fuel slot {}, ingredient slot {}, bottles slot {})", repeats, args[0], fuelSlot, ingredientSlot, bottleSlot));
    }});
    manager.add({{"loom"}, "loom <station> <bannerSlot> <dyeSlot> [patternSlot] [patternId] [repeats]|status", "Apply a banner pattern at a registered loom (slots 0-35; pattern item and built-in pattern selection optional as mapped)", [&bot](const Args& args) {
        auto& process = bot.baritone().loom();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(process.isActive() ? std::format("Looming in progress: {}/{}", process.done(), process.done())
                                           : (process.succeeded() ? "Looming complete" : "Looming idle"));
            if (!process.failure().empty()) chat::error(process.failure());
            return;
        }
        if (args.size() < 3 || args.size() > 6) throw CommandError("Usage: #loom <station> <bannerSlot> <dyeSlot> [patternSlot|-1] [patternId|-1] [repeats]; status");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        bot.prepareTasks();
        const auto& locations = bot.baritone().storage().locations();
        const auto found = locations.find(args[0]);
        if (found == locations.end()) throw CommandError("Register the loom with #storage add first");
        const int bannerSlot = parseInt(args[1], "banner slot"), dyeSlot = parseInt(args[2], "dye slot");
        int patternSlot = -1, patternId = -1, repeats = 1;
        if (args.size() >= 4) patternSlot = parseInt(args[3], "pattern slot");
        if (args.size() >= 5) patternId = parseInt(args[4], "pattern id");
        if (args.size() == 6) repeats = parseInt(args[5], "repeats");
        bot.cancelAll();
        try { process.start(found->second, bannerSlot, dyeSlot, patternSlot, patternId, repeats); }
        catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info(std::format("Looming {}x at {} (banner slot {}, dye slot {}{})", repeats, args[0], bannerSlot, dyeSlot,
                               patternSlot >= 0 ? std::format(", pattern slot {}", patternSlot) : std::string{}));
    }});
    manager.add({{"riptide"}, "riptide <x> <y> <z>|status", "Launch yourself toward a target block with a riptide trident (must be in water holding a riptide trident; ~ offsets allowed); refuses lava/fire landings", [&bot](const Args& args) {
        if (args.size() == 1 && args[0] == "status") {
            chat::info(std::format("Riptide {}", bot.riptideBusy() ? "in progress" : "idle"));
            return;
        }
        if (args.size() != 3) throw CommandError("Usage: #riptide <x> <y> <z> (use ~ for relative) or #riptide status");
        const auto pos = bot.player().position();
        const int cur[3] = {static_cast<int>(std::floor(pos.x)), static_cast<int>(std::floor(pos.y)),
                            static_cast<int>(std::floor(pos.z))};
        int coords[3];
        for (int i = 0; i < 3; ++i) {
            const std::string& token = args[i];
            coords[i] = !token.empty() && token[0] == '~'
                            ? cur[i] + (token.size() > 1 ? parseInt(token.substr(1), "coordinate") : 0)
                            : parseInt(token, "coordinate");
        }
        std::string error;
        if (!bot.startRiptideThrow({coords[0], coords[1], coords[2]}, error)) throw CommandError(error);
        chat::info(std::format("Riptiding toward {},{},{}", coords[0], coords[1], coords[2]));
    }});
    manager.add({{"emergencyescape"}, "emergencyescape on|off|status", "Hazard reflexes: hop out of lava, swim up when drowning, break out of cobwebs/powder snow, place a block under a void fall; same as #set emergencyEscape", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #emergencyescape on|off|status");
        auto& settings = baritone::Settings::get();
        if (args[0] == "status") {
            chat::info(std::format("Emergency escape {}", settings.emergencyEscape ? "on" : "off"));
            return;
        }
        if (args[0] != "on" && args[0] != "off") throw CommandError("Usage: #emergencyescape on|off|status");
        settings.emergencyEscape = args[0] == "on";
        bot.saveSettings();
        chat::info(std::format("Emergency escape {}", settings.emergencyEscape ? "on" : "off"));
    }});
    manager.add({{"shieldassist"}, "shieldassist on|off|status", "Raise the offhand shield against nearby melee threats and incoming projectiles (the shield must be in the offhand; moving it back overrides until the threat clears); same as #set shieldAssist", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #shieldassist on|off|status");
        auto& settings = baritone::Settings::get();
        if (args[0] == "status") {
            int shieldSlot = -1;
            for (int i = 0; i < 36; ++i)
                if (bot.player().hotbar(i).name == "minecraft:shield") shieldSlot = i;
            const bool offhandShield = bot.player().offhand().name == "minecraft:shield";
            std::string where = "none found";
            if (offhandShield) where = "offhand";
            else if (shieldSlot >= 0) where = std::format("inventory slot {} (put it in the offhand with F to block)", shieldSlot);
            chat::info(std::format("Shield assist {} (shield: {})", settings.shieldAssist ? "on" : "off", where));
            return;
        }
        if (args[0] != "on" && args[0] != "off") throw CommandError("Usage: #shieldassist on|off|status");
        settings.shieldAssist = args[0] == "on";
        bot.saveSettings();
        chat::info(std::format("Shield assist {}", settings.shieldAssist ? "on" : "off"));
    }});
    manager.add({{"autoequip"}, "autoequip on|off|status", "Automatically wear the best available armor, replacing worn pieces (mending preferred); same as #set autoEquip", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #autoequip on|off|status");
        auto& settings = baritone::Settings::get();
        if (args[0] == "status") {
            std::string worn;
            static constexpr const char* names[] = {"helmet", "chestplate", "leggings", "boots"};
            for (int slot = 0; slot < 4; ++slot) {
                const auto piece = bot.player().armor(slot);
                worn += std::format(" {}: {}{}", names[slot], piece.empty() ? "-" : piece.name,
                                    piece.maxDamage > 0 ? std::format(" ({}/{}{})", piece.maxDamage - piece.damage, piece.maxDamage, piece.mending ? ", mending" : "") : "");
            }
            chat::info(std::format("Auto equip {} (worn:{})", settings.autoEquip ? "on" : "off", worn));
            return;
        }
        if (args[0] != "on" && args[0] != "off") throw CommandError("Usage: #autoequip on|off|status");
        settings.autoEquip = args[0] == "on";
        bot.saveSettings();
        chat::info(std::format("Auto equip {}", settings.autoEquip ? "on" : "off"));
    }});
    manager.add({{"autototem"}, "autototem on|off|status", "Keep a totem of undying in the offhand (refills it when missing or popped); same as #set autoTotem", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #autototem on|off|status");
        auto& settings = baritone::Settings::get();
        if (args[0] == "status") {
            chat::info(std::format("Auto totem {} (offhand: {})", settings.autoTotem ? "on" : "off",
                                   bot.player().valid() ? bot.player().offhand().name : std::string("?")));
            return;
        }
        if (args[0] != "on" && args[0] != "off") throw CommandError("Usage: #autototem on|off|status");
        settings.autoTotem = args[0] == "on";
        bot.saveSettings();
        chat::info(std::format("Auto totem {}", settings.autoTotem ? "on: totems are kept in the offhand" : "off"));
    }});
    manager.add({{"deathrecovery"}, "deathrecovery on|off|status", "After respawning, walk back to the death location, pick up drops and re-equip the active loadout (setting deathRecovery)", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #deathrecovery on|off|status");
        auto& settings = baritone::Settings::get();
        if (args[0] == "status") {
            chat::info(std::format("Death recovery {}", settings.deathRecovery ? "on" : "off"));
            return;
        }
        if (args[0] != "on" && args[0] != "off") throw CommandError("Usage: #deathrecovery on|off|status");
        settings.deathRecovery = args[0] == "on";
        bot.saveSettings();
        chat::info(std::format("Death recovery {}", settings.deathRecovery ? "on: items are recovered automatically after respawn" : "off"));
    }});
    manager.add({{"afk"}, "afk on|off|status", "Periodically hop so the session is not kicked for idling (pauses while the bot works)", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #afk on|off|status");
        if (args[0] == "on") { bot.setAfk(true); chat::info("AFK mode on: a small hop every ~10 seconds while nothing else runs"); }
        else if (args[0] == "off") { bot.setAfk(false); chat::info("AFK mode off"); }
        else if (args[0] == "status") chat::info(bot.afkEnabled() ? "AFK mode on" : "AFK mode off");
        else throw CommandError("Usage: #afk on|off|status");
    }});
    manager.add({{"profile"}, "profile <save|load> <name>; list", "Save or load named settings profiles (dataDir/profiles)", [&bot](const Args& args) {
        const auto profilesDir = paths::dataDir() / "profiles";
        const auto validName = [](const std::string& name) {
            return !name.empty() && name.size() <= 32 &&
                   std::ranges::all_of(name, [](unsigned char c) { return std::isalnum(c) || c == '_' || c == '-'; });
        };
        if (args.size() == 1 && args[0] == "list") {
            std::error_code ec;
            std::vector<std::string> names;
            if (std::filesystem::exists(profilesDir, ec))
                for (const auto& entry : std::filesystem::directory_iterator(profilesDir, ec))
                    if (entry.is_regular_file() && entry.path().extension() == ".txt") names.push_back(entry.path().stem().string());
            std::ranges::sort(names);
            chat::info(names.empty() ? "No saved profiles" : "Profiles: " + [&] { std::string out; for (const auto& n : names) { if (!out.empty()) out += ", "; out += n; } return out; }());
            return;
        }
        if (args.size() != 2 || (args[0] != "save" && args[0] != "load") || !validName(args[1]))
            throw CommandError("Usage: #profile save|load <name>; list");
        std::filesystem::create_directories(profilesDir);
        const auto file = profilesDir / (args[1] + ".txt");
        if (args[0] == "save") {
            if (!baritone::saveSettings(file.string())) throw CommandError("Could not write profile: " + file.string());
            chat::info("Profile saved: " + args[1]);
            return;
        }
        if (!std::filesystem::exists(file)) throw CommandError("Unknown profile: " + args[1]);
        const int loaded = baritone::loadSettings(file.string(), true);
        if (loaded < 0) throw CommandError("Could not read profile: " + file.string());
        chat::info(std::format("Profile loaded: {} ({} settings)", args[1], loaded));
    }});
    manager.add({{"enchant"}, "enchant <station> <itemSlot> <lapisSlot> <option 1-3>; status", "Enchant an item at a registered enchanting table (item and lapis slots are 0-35)", [&bot](const Args& args) {
        auto& process = bot.baritone().enchant();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(process.isActive() ? process.displayName() : process.succeeded() ? "Enchanting complete" : "Enchanting idle");
            if (!process.failure().empty()) chat::error(process.failure());
            return;
        }
        if (args.size() != 4) throw CommandError("Usage: #enchant <registeredTable> <itemSlot> <lapisSlot> <option 1-3>; status");
        bot.prepareTasks();
        const auto station = bot.baritone().storage().locations().find(args[0]);
        if (station == bot.baritone().storage().locations().end()) throw CommandError("Register the enchanting table with #storage add first");
        const int itemSlot = parseInt(args[1], "item slot"), lapisSlot = parseInt(args[2], "lapis slot"), option = parseInt(args[3], "option");
        bot.cancelAll();
        try { process.start(station->second, itemSlot, lapisSlot, option); } catch (const std::exception& error) { throw CommandError(error.what()); }
    }});
    manager.add({{"trade"}, "trade <giveSlot> <count> [maxTrades]; status", "Trade repeatedly with the nearest villager from an inventory slot", [&bot](const Args& args) {
        auto& process = bot.baritone().trade();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(process.isActive() ? process.displayName() : process.succeeded() ? std::format("Trading complete: {} trade(s)", process.trades()) : "Trading idle");
            if (!process.failure().empty()) chat::error(process.failure());
            return;
        }
        if (args.size() < 2 || args.size() > 3) throw CommandError("Usage: #trade <giveSlot> <count> [maxTrades]; status");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        const int giveSlot = parseInt(args[0], "give slot"), count = parseInt(args[1], "count");
        const int maxTrades = args.size() == 3 ? parseInt(args[2], "max trades") : 16;
        bot.cancelAll();
        try { process.start(giveSlot, count, maxTrades); } catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info("Trading started: walking to the nearest villager");
    }});
    manager.add({{"findbiome"}, "findbiome <snowy|desert|jungle|savanna|badlands|mushroom|deep_dark|taiga|mangrove|cherry|pale_garden|stop>", "Announce when terrain matching the biome heuristic is detected nearby (travel or #explore to search)", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #findbiome <biome|stop>");
        static const std::array<const char*, 11> biomes{"snowy", "desert", "jungle", "savanna", "badlands", "mushroom",
                                                        "deep_dark", "taiga", "mangrove", "cherry", "pale_garden"};
        if (args[0] == "stop") { bot.setBiomeSearch(""); chat::info("Biome search stopped"); return; }
        if (std::ranges::find(biomes, args[0]) == biomes.end())
            throw CommandError("Biome must be one of: snowy, desert, jungle, savanna, badlands, mushroom, deep_dark, taiga, mangrove, cherry, pale_garden");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        bot.setBiomeSearch(args[0]);
        chat::info(std::format("Searching for {}-like terrain (block heuristic). Travel or #explore; detection is announced in chat", args[0]));
    }});
    manager.add({{"hub"}, "hub <x1> <z1> <x2> <z2> [y]", "Preview a Nether hub tunnel between two overworld points (coords are scaled 1:8), then #schematic build it in the Nether", [&bot](const Args& args) {
        if (args.size() != 4 && args.size() != 5) throw CommandError("Usage: #hub <overworldX1> <overworldZ1> <overworldX2> <overworldZ2> [netherY]");
        const auto scale8 = [](long long value) { return static_cast<int>(value >= 0 ? value / 8 : -((-value + 7) / 8)); };
        const long long ox1 = parseInt(args[0], "x1"), oz1 = parseInt(args[1], "z1"), ox2 = parseInt(args[2], "x2"), oz2 = parseInt(args[3], "z2");
        const int y = args.size() == 5 ? parseInt(args[4], "y") : 32;
        const int x1 = scale8(ox1), z1 = scale8(oz1), x2 = scale8(ox2), z2 = scale8(oz2);
        const int minX = std::min(x1, x2), maxX = std::max(x1, x2), minZ = std::min(z1, z2), maxZ = std::max(z1, z2);
        if (maxX - minX > 2048 || maxZ - minZ > 2048) throw CommandError("Hub tunnel would be longer than 2048 Nether blocks per leg");
        if (y < -60 || y > 110) throw CommandError("Nether tunnel Y must be between -60 and 110");
        const int sizeX = (maxX - minX) + 5, sizeZ = (maxZ - minZ) + 5, sizeY = 5;
        const long long volume = 1LL * sizeX * sizeY * sizeZ;
        if (volume > 2000000) throw CommandError("Hub tunnel preview is too large");
        enum Palette { Any = -1, Air = 0, Netherrack = 1, PackedIce = 2, Glowstone = 3 };
        const std::vector<baritone::DesiredBlock> palette = {
            baritone::DesiredBlock::air(), baritone::DesiredBlock::block("minecraft:netherrack"),
            baritone::DesiredBlock::block("minecraft:packed_ice"), baritone::DesiredBlock::block("minecraft:glowstone")};
        std::vector<int> indices(static_cast<std::size_t>(volume), Any);
        const int originX = minX - 2, originZ = minZ - 2;
        const int firstLegLength = std::abs(x2 - x1);
        for (int lx = 0; lx < sizeX; ++lx)
            for (int lz = 0; lz < sizeZ; ++lz) {
                const int wx = originX + lx, wz = originZ + lz;
                const bool onFirst = std::abs(wz - z1) <= 2 && wx >= minX && wx <= maxX;
                const bool onSecond = std::abs(wx - x2) <= 2 && wz >= minZ && wz <= maxZ;
                if (!onFirst && !onSecond) continue;
                const int perp = onFirst && onSecond ? std::min(std::abs(wz - z1), std::abs(wx - x2))
                                                     : onFirst ? std::abs(wz - z1) : std::abs(wx - x2);
                const int progress = onFirst ? std::abs(wx - x1) : firstLegLength + std::abs(wz - z1);
                for (int ly = 0; ly < sizeY; ++ly) {
                    int cell = Any;
                    if (ly == 0) cell = perp == 0 ? PackedIce : Netherrack;
                    else if (ly <= 3) cell = Air;
                    else cell = (perp == 0 && progress % 8 == 0) ? Glowstone : Netherrack;
                    indices[(static_cast<std::size_t>(lx) * sizeY + ly) * sizeZ + lz] = cell;
                }
            }
        auto schematic = std::make_shared<baritone::StaticSchematic>(
            baritone::BlockPos{sizeX, sizeY, sizeZ}, palette, std::move(indices),
            std::vector<std::string>{"Nether hub tunnel preview; interior cells are air (the tunnel is carved while building)"});
        if (bot.schematicLoading()) throw CommandError("A schematic is still loading; wait for Loaded first");
        bot.cancelAll();
        bot.schematics().load("Nether hub tunnel", std::move(schematic), {originX, y, originZ});
        chat::info(std::format("Nether hub tunnel preview: {}x{} footprint at nether {}, {}, {} (floor Y). Go to the Nether there and run #schematic build; check #schematic requirements for materials", sizeX, sizeZ, originX, y, originZ));
    }});
    manager.add({{"highlight"}, "highlight <block...> | clear | list", "Outline the chosen block types through walls within highlightBlocksRadius, ores in their drop color", [&bot](const Args& args) {
        auto& settings = baritone::Settings::get();
        if (args.empty() || (args.size() == 1 && args[0] == "list")) {
            if (settings.highlightBlocks.empty()) chat::info("Highlight: nothing highlighted. Use #highlight <block...>");
            else chat::info("Highlighting: " + [&] { std::string out; for (const auto& n : settings.highlightBlocks) { if (!out.empty()) out += ", "; out += n; } return out; }());
            return;
        }
        if (args.size() == 1 && args[0] == "clear") {
            settings.highlightBlocks.clear();
            bot.saveSettings();
            chat::info("Highlight cleared");
            return;
        }
        int added = 0;
        for (const auto& raw : args) {
            const std::string name = baritone::BlockFilter::normalize(raw);
            if (std::ranges::find(settings.highlightBlocks, name) == settings.highlightBlocks.end()) {
                settings.highlightBlocks.push_back(name);
                ++added;
            }
        }
        bot.saveSettings();
        chat::info(std::format("Highlight: {} type(s) added, {} total", added, settings.highlightBlocks.size()));
    }});
    manager.add({{"gather"}, "gather [full|remaining] [chest...]; list; status; stop; exclude <item>; include <item>; craft <table> [furnace]", "Mine (and optionally craft) every material of the loaded schematic, depositing at registered chests", [&bot](const Args& args) {
        auto& gather = bot.gatherProcess();
        auto& settings = baritone::Settings::get();
        const auto printMaterials = [&] {
            const auto& materials = gather.materials();
            if (!materials.empty()) {
                std::size_t shown = 0;
                for (const auto& m : materials) {
                    if (++shown > 60) { chat::info("... (more materials; use #gather status in the panel for the full list)"); break; }
                    const int have = std::min(m.needed, m.deposited + m.carried);
                    chat::info(std::format("{}: collected {}/{} ({}{})", m.item, have, m.needed, m.state,
                                            m.mineable ? ", mine " + m.mineBlock : ""));
                }
                return;
            }
            if (!bot.schematics().loaded()) throw CommandError("No gather running and no schematic loaded. Use #schematic load <file> first");
            const auto counts = bot.schematics().materials();
            std::size_t shown = 0;
            for (const auto& [item, needed] : counts.blocks) {
                if (++shown > 60) { chat::info("... (more materials)"); break; }
                const auto blocks = baritone::GatherProcess::mineBlocksFor(item);
                const std::string state = !blocks.empty() ? "mine " + blocks.front()
                                          : baritone::GatherProcess::isCraftable(item, bot.recipeBook()) ? "Needs crafting" : "Can't craft";
                chat::info(std::format("{}: need {} ({} {})", item, needed, state,
                                        settings.gatherCraftTable.empty() ? "" : ""));
            }
        };
        if (!args.empty() && args[0] == "list" && args.size() == 1) { printMaterials(); return; }
        if (!args.empty() && args[0] == "status" && args.size() == 1) {
            chat::info(gather.active() ? gather.statusText() : gather.finished() ? "Gather finished" : "Gather idle");
            if (!gather.failure().empty()) chat::error(gather.failure());
            if (!gather.materials().empty()) printMaterials();
            return;
        }
        if (!args.empty() && args[0] == "stop" && args.size() == 1) {
            gather.stop();
            chat::info("Gather stopped");
            return;
        }
        if (!args.empty() && (args[0] == "exclude" || args[0] == "include") && args.size() == 2) {
            const std::string name = baritone::BlockFilter::normalize(args[1]);
            auto& excluded = settings.gatherExclude;
            const auto at = std::ranges::find(excluded, name);
            if (args[0] == "exclude") {
                if (at == excluded.end()) excluded.push_back(name);
                chat::info("Excluded from #gather: " + name);
            } else {
                if (at != excluded.end()) excluded.erase(at);
                chat::info("Included in #gather: " + name);
            }
            bot.saveSettings();
            return;
        }
        if (!args.empty() && args[0] == "craft") {
            if (args.size() < 2 || args.size() > 3) throw CommandError("Usage: #gather craft <table> [furnace]");
            for (std::size_t i = 1; i < args.size(); ++i)
                if (!bot.baritone().storage().locations().contains(args[i]))
                    throw CommandError("Unknown registered station: " + args[i] + " (register it with #storage add)");
            settings.gatherCraftTable = args[1];
            settings.gatherCraftFurnace = args.size() == 3 ? args[2] : "";
            bot.saveSettings();
            chat::info(std::format("Gather crafting: table {}, furnace {}", args[1],
                                    args.size() == 3 ? args[2] : std::string("(none)")));
            return;
        }
        bool remaining = false;
        bool hasMode = !args.empty() && (args[0] == "full" || args[0] == "remaining");
        if (hasMode) remaining = args[0] == "remaining";
        std::vector<std::string> chests(args.begin() + (hasMode ? 1 : 0), args.end());
        bot.cancelAll();
        try {
            bot.startGather(remaining, std::move(chests));
        } catch (const std::exception& error) {
            throw CommandError(error.what());
        }
    }});
    manager.add({{"harvest"}, "harvest sugar_cane|bamboo|cactus|pumpkin|melon additional [radius]", "Harvest one crop to an observed inventory target while preserving base stems", [&bot](const Args& args) {
        if(args.size()<2 || args.size()>3 || !bot.player().valid())throw CommandError("Usage: #harvest sugar_cane|bamboo|cactus|pumpkin|melon additional [radius 1..64]");
        (void)baritone::FarmProcess::cropDrop(args[0]);const int count=parseInt(args[1],"additional quantity"),radius=args.size()==3?parseInt(args[2],"radius"):16;
        if(count<1 || count>2304 || radius<1 || radius>64)throw CommandError("Additional quantity 1..2304 and radius 1..64 are required");
        bot.cancelAll();bot.baritone().farm().harvest(args[0],count,radius,bot.baritone().playerFeet());
    }});
    manager.add({{"workshop"}, "workshop start input output count fuel fuelCount station...; status", "Distribute a one-to-one smelting batch across empty registered furnaces and collect confirmed output", [&bot](const Args& args) {
        auto& job=bot.baritone().workshop();
        if(args.size()==1 && args[0]=="status"){chat::info(job.isActive()?job.displayName():job.succeeded()?"Furnace pool complete":"Furnace pool idle");if(!job.failure().empty())chat::error(job.failure());return;}
        if(args.size()<7 || args.size()>22 || args[0]!="start")throw CommandError("Usage: #workshop start input output count fuel fuelCount registeredStation... (1..16 stations)");
        bot.prepareTasks();std::vector<baritone::BlockPos> positions;
        for(std::size_t i=6;i<args.size();++i){const auto at=bot.baritone().storage().locations().find(args[i]);if(at==bot.baritone().storage().locations().end())throw CommandError("Unknown registered station: "+args[i]);positions.push_back(at->second);}
        const int count=parseInt(args[3],"input/output quantity"),fuel=parseInt(args[5],"total fuel budget");
        bot.cancelAll();job.start(std::move(positions),args[1],args[2],count,args[4],fuel);
        chat::info("Furnace pool started. Input and the explicit total fuel budget are split across stations; Minecraft decides recipe/fuel validity. Inspect workstations after cancellation or failure");
    }});
    manager.add({{"mapgoto"}, "mapgoto world_key dimension x z", "Navigate from a map selection after checking the world and dimension", [&bot](const Args& args) {
        if(args.size()!=4 || !(bot.identity()==baritone::WorldIdentity{args[0],parseInt(args[1],"dimension")}))throw CommandError("The map selection belongs to another world/dimension; refresh the map");
        const int x=parseInt(args[2],"x"),z=parseInt(args[3],"z");
        if(x<-30000000 || x>30000000 || z<-30000000 || z>30000000)throw CommandError("Map destination is outside supported world bounds");
        bot.cancelAll();bot.baritone().customGoal().setGoalAndPath(std::make_shared<baritone::GoalXZ>(x,z));
    }});
    manager.add({{"road"}, "road x1 y1 z1 x2 y2 z2 width stone|cobblestone|dirt [lightInterval]", "Preview a bounded road or bridge before foundation planning and construction", [&bot](const Args& args) {
        if(args.size()<8 || args.size()>9 || !bot.player().valid() || bot.schematicLoading())throw CommandError("Usage: #road x1 y1 z1 x2 y2 z2 oddWidth material [lightInterval 0|4..64]; coordinates describe paving blocks");
        const auto feet=bot.baritone().playerFeet();
        const baritone::BlockPos from{parseCoord(args[0],feet.x,"x1"),parseCoord(args[1],feet.y-1,"y1"),parseCoord(args[2],feet.z,"z1")};
        const baritone::BlockPos to{parseCoord(args[3],feet.x,"x2"),parseCoord(args[4],feet.y-1,"y2"),parseCoord(args[5],feet.z,"z2")};
        auto plan=baritone::planRoad(from,to,parseInt(args[6],"width"),args[7],args.size()==9?parseInt(args[8],"light interval"):0);
        const auto size=plan.schematic->size();const auto world=bot.baritone().world();
        if(!world || plan.origin.y<world->minY() || int64_t(plan.origin.y)+size.y>world->maxY())throw CommandError("Road preview extends outside this dimension's build height");
        bot.cancelAll();bot.schematics().load("Road preview",plan.schematic,plan.origin);
        chat::info(std::format("Road preview: {} paving blocks, {} lights, origin {}. Inspect #schematic requirements and #construction plan permanent cobblestone 16 before #construction start permanent cobblestone 16",plan.paving,plan.lights,plan.origin));
        chat::info("Route uses X then Z, with at most one block of height change per four horizontal blocks. Headroom is part of the preview; supports require loaded dry ground within the planning depth");
    }});
    manager.add({{"assist"}, "assist on|off|status", "Guide manual schematic placement and select matching hotbar materials", [&bot](const Args& args) {
        if(args.size()!=1)throw CommandError("Usage: #assist on|off|status after loading a schematic");
        if(args[0]=="off"){bot.setBuildAssistance(false);return;}
        if(args[0]=="on") {
            if(!bot.player().valid() || !bot.schematics().loaded() || bot.schematicLoading())throw CommandError("Enter a world and load a schematic first");
            bot.cancelAll();bot.setBuildAssistance(true);chat::info("Manual building assistance enabled: gold highlight, matching hotbar selection, no automatic movement or clicks. #assist status shows orientation hints");return;
        }
        if(args[0]=="status") {
            chat::info(bot.buildAssistanceEnabled()?"Manual building assistance enabled":"Manual building assistance disabled");
            if(const auto& hint=bot.buildHint())chat::info(std::format("{} at {}: {}",hint->item,hint->position,hint->guidance));
            else chat::info("No supported missing block nearby; keep materials in the hotbar, prepare supports or inspect #technical");return;
        }
        throw CommandError("Usage: #assist on|off|status");
    }});
    manager.add({{"technical"}, "technical", "Audit schematic components and states requiring manual construction checks", [&bot](const Args& args) {
        if(!args.empty() || !bot.schematics().loaded() || bot.schematicLoading())throw CommandError("Usage: #technical after loading a schematic");
        const auto source=bot.schematics().schematic();const auto origin=bot.schematics().origin();
        bot.runDiagnosticAsync([source,origin] {
            const auto result=baritone::auditTechnicalPlacement(*source,origin);
            chat::info(std::format("Technical audit: {} cells, {} components, {} state checks, {}{} manual-check entries",result.cells,result.technical,result.stateChecks,result.issues.size(),result.truncated?"+":""));
            for(std::size_t i=0;i<std::min<std::size_t>(32,result.issues.size());++i){const auto& issue=result.issues[i];chat::info(std::format("{} at {}: {}",issue.block,issue.position,issue.reason));}
            chat::info("This is a bounded static placement audit. It does not simulate circuits or certify redstone timing, connections, contents or arbitrary block states");
        });
    }});
    manager.add({{"report"}, "report new-output.zip", "Export a local diagnostic archive; inspect it before sharing", [&bot](const Args& args) {
        if(args.size()!=1)throw CommandError("Usage: #report new-output.zip");
        const auto file=std::filesystem::u8path(args[0]);
        if(file.extension()!=".zip" || std::filesystem::exists(file))throw CommandError("Choose a new .zip file; existing files are preserved");
        std::map<std::string,std::string> entries;
        entries["README.txt"]="Baritone Bedrock local diagnostic report. Nothing was uploaded.\nInspect before sharing: logs/settings may include coordinates, world names, commands and local file paths.\nNo world saves, credentials or chunk caches were collected. Log tail is bounded; ZIP entries use fixed timestamps.\n";
        std::ostringstream status;
        status<<"version="<<BARITONE_BEDROCK_VERSION<<"\nsupported_game="<<gameversion::profile().package<<"\ntick="<<bot.ticks()<<"\nworld="<<bot.worldName()<<"\n";
        if(bot.player().valid())status<<std::format("position={}\ndimension={}\n",bot.baritone().playerFeet(),bot.identity().dimension);
        for(const auto* signature:sigs::all())status<<"signature."<<signature->name<<"="<<(signature->address?"resolved":"missing")<<"\n";
        entries["status.txt"]=status.str();
        std::ostringstream events;
        for(const auto& event:bot.baritone().diagnostics().events())events<<event.sequence<<" "<<(event.error?"ERROR":"INFO")<<" "<<event.code<<": "<<event.message<<"\n";
        entries["events.txt"]=events.str();
        entries["tasks.txt"]=bot.tasks().encode();entries["workflow.txt"]=bot.workflow().encode();
        const auto data=paths::dataDir();
        bot.runDiagnosticAsync([file,data,entries=std::move(entries)]() mutable {
            for(const auto* name:{"settings.txt","loadouts.txt","recipes.txt"})entries[name]=baritone::diagnosticFileTail(data/name,512*1024);
            entries["log-tail.txt"]=baritone::diagnosticFileTail(data/"log.txt",2*1024*1024);
            baritone::writeDiagnosticBundle(file,entries);
            chat::info("Diagnostic archive exported locally. Inspect logs, coordinates and file paths before sharing; nothing was uploaded");
        });
        chat::info("Exporting diagnostic archive in the background");
    }});
    manager.add({{"produce"}, "produce table item additional [supply|-] [delivery|-] [furnace|-] [farmRadius]; status", "Gather, harvest, smelt or craft missing resources and optionally deliver the output", [&bot](const Args& args) {
        auto& job=bot.baritone().produce();
        if (args.size()==1 && args[0]=="status") { chat::info(job.isActive()?job.displayName():job.succeeded()?"Production objective complete":"Production objective idle"); if(!job.failure().empty())chat::error(job.failure()); return; }
        if(args.size()<3 || args.size()>7)throw CommandError("Usage: #produce registeredTable item additional [supply|-] [delivery|-] [furnace|-] [farmRadius 0..64]; status");
        bot.prepareTasks(); const auto at=bot.baritone().storage().locations().find(args[0]);
        if(at==bot.baritone().storage().locations().end())throw CommandError("Register the crafting table with #storage add first");
        const auto station=at->second; const int amount=parseInt(args[2],"additional output");
        if(amount<1 || amount>2304)throw CommandError("Additional output must be 1..2304");
        const std::string source=args.size()>3 && args[3]!="-"?args[3]:"", delivery=args.size()>4 && args[4]!="-"?args[4]:"";
        for(const auto& location:{source,delivery})if(!location.empty()&&!bot.baritone().storage().locations().contains(location))throw CommandError("Unknown registered container: "+location);
        std::optional<baritone::BlockPos> furnace;
        if (args.size() > 5 && args[5] != "-") {
            const auto found = bot.baritone().storage().locations().find(args[5]);
            if (found == bot.baritone().storage().locations().end()) throw CommandError("Register the empty furnace with #storage add first");
            if (found->second == station) throw CommandError("Crafting table and furnace must be distinct stations");
            furnace = found->second;
        }
        const int farmRadius = args.size() == 7 ? parseInt(args[6], "farm radius") : 0;
        if (farmRadius < 0 || farmRadius > 64) throw CommandError("Production farm radius must be 0..64");
        bot.cancelAll(); job.start(bot.recipeBook(),station,args[1],amount,source,delivery,furnace,farmRadius);
    }});
    manager.add({{"repair"}, "repair <preview|start> <anvil|grindstone> station toolSlot materialSlot materialCount maxLevels; mend xpSource toolSlot targetPercent timeoutSeconds; open station; close; status", "Repair through confirmed workstation actions or observed Mending progress at a real XP source", [&bot](const Args& args) {
        if (args.size()==5 && args[0]=="mend") {
            bot.prepareTasks();
            const auto sources=bot.waypoints().matching(args[1]);
            if(sources.size()!=1)throw CommandError("Use one uniquely named XP waypoint; stand at the source and run #wp save user xp_farm");
            if(sources.front().dimension!=bot.identity().dimension)throw CommandError("The XP waypoint is in another dimension");
            const auto position=sources.front().pos;
            const int slot=parseInt(args[2],"tool slot"), percent=parseInt(args[3],"durability target percent"), timeout=parseInt(args[4],"timeout seconds");
            if(slot<0 || slot>=36)throw CommandError("Inventory slot must be 0..35");
            baritone::validateMendingItem(bot.player().hotbar(slot),percent,timeout);
            bot.cancelAll(); bot.baritone().mending().start(position,slot,percent,timeout); return;
        }
        if (args.size()==7 && (args[0]=="preview" || args[0]=="start")) {
            bot.prepareTasks(); const auto found=bot.baritone().storage().locations().find(args[2]);
            if (found==bot.baritone().storage().locations().end()) throw CommandError("Register the repair station with #storage add first");
            const auto position=found->second;
            const int tool=parseInt(args[3],"tool slot"), material=parseInt(args[4],"material slot"), count=parseInt(args[5],"material count"), levels=parseInt(args[6],"maximum XP-level cost");
            if (tool<0 || tool>=36 || material<0 || material>=36 || tool==material) throw CommandError("Choose two distinct inventory slots 0..35");
            baritone::validateRepairInputs(args[1],bot.player().hotbar(tool),bot.player().hotbar(material),count,levels);
            bot.cancelAll(); bot.baritone().repair().start(args[1],position,tool,material,count,levels,args[0]=="start"); return;
        }
        if (args.size()==2 && args[0]=="open") {
            bot.prepareTasks();
            const auto found=bot.baritone().storage().locations().find(args[1]);
            if (found==bot.baritone().storage().locations().end()) throw CommandError("Register the repair station with #storage add first");
            const auto position=found->second;
            bot.cancelAll(); bot.runInTick([&bot,position] {
                if (!bot.player().openContainerAt(position)) chat::error("Repair station could not be opened; move within reach and close other interfaces");
                else chat::info("Repair station interaction submitted; #repair status inspects the open models");
            }); return;
        }
        if (args.size()==1 && args[0]=="close") { bot.baritone().repair().onLostControl(); bot.baritone().mending().onLostControl(); bot.runInTick([&bot] { bot.player().closeOwnedContainer(); }); return; }
        if (args.size()==1 && args[0]=="status") {
            auto& process=bot.baritone().repair();
            chat::info(process.isActive()?process.displayName():process.succeeded()?"Repair completed":"Repair idle");
            if (!process.failure().empty()) chat::error(process.failure());
            auto& mending=bot.baritone().mending();
            chat::info(mending.isActive()?mending.displayName():mending.succeeded()?"Mending completed":"Mending idle");
            if(!mending.failure().empty())chat::error(mending.failure());
            if (!bot.player().containerOpen()) return;
            auto preview=bot.player().repairPreview();
            if (preview.supported) chat::info(std::format("{} preview: {} damage {}/{}, cost {} levels, {} material item(s)",preview.method,preview.output.name,preview.output.damage,preview.output.maxDamage,preview.levels,preview.materialCost));
            for (const auto& view:sdk::openContainerViews(*sdk::ClientInstance::get()->localPlayer()))
                chat::info(std::format("{}: network {}, {} slots",view.name,view.networkName,view.size));
            return;
        }
        throw CommandError("Usage: #repair preview|start anvil|grindstone registeredStation toolSlot materialSlot materialCount maxLevels; mend xpSource toolSlot targetPercent timeoutSeconds; open station; close; status");
    }});
    manager.add({{"merge"}, "merge sourceSlot destinationSlot count", "Move a quantity between compatible inventory piles through a normal server request", [&bot](const Args& args) {
        if (args.size()!=3) throw CommandError("Usage: #merge sourceSlot destinationSlot count (slots 0..35)");
        const int from=parseInt(args[0],"source slot"),to=parseInt(args[1],"destination slot"),count=parseInt(args[2],"quantity");
        if (from<0 || from>=36 || to<0 || to>=36 || from==to || count<1 || count>64) throw CommandError("Use two distinct slots 0..35 and count 1..64");
        if ((bot.baritone().workshop().isActive() || bot.baritone().produce().isActive() || bot.baritone().production().executing()) || bot.baritone().logistics().isActive() || bot.baritone().loadout().isActive() || bot.baritone().storage().isActive() || bot.baritone().repair().isActive() || bot.baritone().mending().isActive()) throw CommandError("Finish current production/logistics/inventory/repair jobs first");
        bot.runInTick([&bot,from,to,count] {
            if (!bot.player().valid() || !bot.player().mergeInventorySlots(from,to,count)) chat::error("Inventory transfer unavailable: check matching plain items, capacity, quantity and pending actions");
            else chat::info("Inventory quantity transfer submitted; verify #inv all after the server response");
        });
    }});
    manager.add({{"ghostpack"}, "ghostpack <load folder|status|off>", "Apply local resource pack PNG textures to the nearby schematic preview", [&bot](const Args& args) {
        auto& renderer = platform::PathRenderer::get();
        if (args.empty() || (args.size() == 1 && args[0] == "status")) {
            const auto pack = renderer.ghostTextures();
            chat::info(pack ? std::format("Textured preview: {} block types, {} PNG textures", pack->blocks.size(), pack->imageCount)
                            : "Textured preview is off; schematic difference outlines are available");
            return;
        }
        if (args.size() == 1 && args[0] == "off") {
            renderer.clearGhostTextures();
            chat::info("Textured preview disabled");
            return;
        }
        if (args.size() != 2 || args[0] != "load")
            throw CommandError("Usage: #ghostpack load \"resource pack folder\"; status; off");
        if (!bot.schematics().loaded() || bot.schematicLoading()) throw CommandError("Load a schematic first");
        const auto& input = args[1];
        const std::filesystem::path folder(std::u8string(input.begin(), input.end()));
        const auto generation = renderer.ghostPackGeneration();
        auto workspace = bot.schematics();
        bot.runDiagnosticAsync([folder, generation, workspace = std::move(workspace)] {
            auto pack = std::make_shared<const platform::GhostTexturePack>(
                platform::loadGhostTexturePack(folder, workspace.materials()));
            if (pack->blocks.empty()) throw std::runtime_error("No compatible PNG textures found for the selected schematic");
            if (platform::PathRenderer::get().finishGhostPackLoad(generation, pack))
                chat::info(std::format("Textured preview enabled: {} block types, {} PNG textures", pack->blocks.size(), pack->imageCount));
        });
        chat::info("Reading local resource pack textures in the background");
    }});
    manager.add({{"preview3d"}, "preview3d output.html", "Export the transformed placement to a local interactive textured viewer", [&bot](const Args& args) {
        if (args.size() != 1 || !bot.schematics().loaded() || bot.schematicLoading()) throw CommandError("Usage: #preview3d output.html after loading a schematic");
        auto file = std::filesystem::u8path(args[0]);
        if (file.extension() != ".html" || std::filesystem::exists(file)) throw CommandError("Choose a new .html output file; existing files are preserved");
        auto source = bot.schematics().schematic(); const auto origin = bot.schematics().origin(); const auto name = bot.schematics().name();
        bot.runDiagnosticAsync([source,origin,name,file] {
            std::ostringstream json; baritone::writePreviewJson(json,*source,origin,name);
            std::string html(previewViewerHtml); const auto marker = html.find("/*BARITONE_SCHEMATIC*/null");
            if (marker == html.npos) throw std::runtime_error("Missing preview viewer data marker");
            html.replace(marker,std::string_view("/*BARITONE_SCHEMATIC*/null").size(),json.str());
            auto temporary = file; temporary += ".baritone-preview.tmp";
            if (std::filesystem::exists(temporary)) throw std::runtime_error("A preview temporary file already exists; choose another output name");
            if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path());
            std::ofstream output(temporary,std::ios::binary); output << html; output.close();
            if (!output) { std::filesystem::remove(temporary); throw std::runtime_error("Could not write the preview file"); }
            try { std::filesystem::rename(temporary,file); } catch (...) { std::filesystem::remove(temporary); throw; }
            chat::info("Textured viewer exported. Open the HTML file and select an unpacked Bedrock resource pack; no files are uploaded");
        });
        chat::info("Exporting the transformed preview in the background");
    }});
    manager.add({{"history"}, "history <list|undo [count]|clear>", "Inspect persistent per-world bot block history and conditionally restore supported placements/removals", [&bot](const Args& args) {
        auto& history = bot.baritone().history();
        if (args.empty() || (args.size() == 1 && args[0] == "list")) {
            const auto& entries = history.entries(); const auto first = entries.size() > 16 ? entries.size() - 16 : 0;
            for (std::size_t i = first; i < entries.size(); ++i) { const auto& e = entries[i]; chat::info(std::format("{} at {}: {} -> {}{}", e.id,e.position,baritone::BlockRegistry::get().props(e.before).name,baritone::BlockRegistry::get().props(e.after).name,e.undone ? " (restored)" : "")); }
            if (!history.pending().empty()) chat::info("Recent actions are still being checked against the world");
            chat::info("Persistent per-world history: observations following bot actions; unrelated changes can coincide. Undo supports plain block placements/removals and skips changed, unloaded or protected cells"); return;
        }
        if (args.size() == 1 && args[0] == "clear") { bot.cancelAll(); history.clear(); bot.saveHistory(); return; }
        if ((args.size() == 1 || args.size() == 2) && args[0] == "undo") {
            if (!bot.player().valid()) throw CommandError("Enter a world first");
            const int count = args.size() == 2 ? parseInt(args[1], "recent change count") : 1;
            if (count < 1 || count > 64) throw CommandError("Undo count must be 1..64");
            auto entries = history.recent(unsigned(count)); bot.cancelAll(); bot.baritone().undo().start(std::move(entries)); return;
        }
        throw CommandError("Usage: #history list; undo [count 1..64]; clear");
    }});
    manager.add({{"mining"}, "mining <plan|start> <vein|tunnel|branch> [objectiveBlock]", "Survey and excavate a bounded selected mining layout", [&bot](const Args& args) {
        if (args.size() < 2 || args.size() > 3 || (args[0] != "plan" && args[0] != "start")) throw CommandError("Usage: #mining plan|start vein|tunnel|branch [objectiveBlock]; select an area with #sel first");
        if (!bot.player().valid() || bot.baritone().selections().all().empty()) throw CommandError("Enter a world and select the mining volume first");
        bot.startMiningPlan(bot.baritone().selections().all().back(), args[1], args.size() == 3 ? args[2] : "diamond_ore", args[0] == "start");
    }});
    manager.add({{"maintenance"}, "maintenance <on [remainingPercent]|off|check>", "Replace worn tools through confirmed swaps; pause if a suitable spare is unavailable", [&bot](const Args& args) {
        auto& maintenance = bot.baritone().maintenance();
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        if (args.size() >= 1 && args.size() <= 2 && args[0] == "on") { maintenance.enable(args.size() == 2 ? parseInt(args[1], "remaining durability percent") : 10); chat::info("Automatic tool protection enabled; it preserves worn tools and requires a suitable spare. Stop/world changes disable it"); return; }
        if (args.size() == 1 && args[0] == "off") { maintenance.onLostControl(); return; }
        if (args.size() == 1 && args[0] == "check") {
            for (int slot = 0; slot < 36; ++slot) { const auto s = bot.player().hotbar(slot); if (s.maxDamage > 0) chat::info(std::format("Slot {}: {} {}/{} durability, {}", slot, s.name, s.maxDamage - s.damage, s.maxDamage, maintenance.permits(s) ? "usable" : "replacement needed")); }
            chat::info("Maintenance replaces tools. #repair previews or runs explicit anvil/unenchanted-grindstone jobs; Mending requires an XP source"); return;
        }
        throw CommandError("Usage: #maintenance on [remainingPercent 1..90]; off; check");
    }});
    manager.add({{"construction"}, "construction <plan|start> [temporary|permanent] [supportBlock] [depth] | checkpoint | recover", "Plan foundations, inspect or recover a checkpointed build", [&bot](const Args& args) {
        if (args.size() == 1 && (args[0] == "checkpoint" || args[0] == "recover")) {
            if (!bot.player().valid() || bot.worldName().empty()) throw CommandError("Enter the construction world first");
            const auto file = bot.worldDataPath("construction");
            if (!std::filesystem::exists(file)) throw CommandError("This world and dimension have no construction checkpoint");
            if(std::filesystem::file_size(file)>8*1024*1024)throw CommandError("Construction checkpoint exceeds eight MiB");
            std::ifstream input(file,std::ios::binary);if(!input)throw CommandError("Could not read the construction checkpoint");
            auto recovery=baritone::ConstructionPlan::recover(std::string(std::istreambuf_iterator<char>(input),{}));
            if(!(recovery.identity==bot.identity()))throw CommandError("Construction checkpoint belongs to another world/dimension");
            if (args[0] == "checkpoint") {
                const char* phases[]{"place supports", "build targets", "remove temporary supports", "complete"};
                chat::info(std::format("Construction checkpoint: {}, {} target cells, {} planned support blocks near {}",
                                       phases[recovery.phase], recovery.plan.targets().size(), recovery.plan.supports().size(), recovery.plan.phaseOrigin()));
                return;
            }
            if(recovery.phase>=3)throw CommandError("The saved construction phases are already complete");
            bot.cancelAll();bot.baritone().construction().resume(std::move(recovery));chat::info("Construction recovery requested. Loaded chunks, protection and obstacles are checked before rebuilding the saved phase; cleanup only removes matching support blocks");return;
        }
        if (args.empty() || args.size() > 4 || (args[0] != "plan" && args[0] != "start")) throw CommandError("Usage: #construction plan|start [temporary|permanent] [cobblestone|stone|dirt] [depth 1..16] | checkpoint | recover");
        if (!bot.player().valid() || !bot.schematics().loaded() || bot.schematicLoading()) throw CommandError("Enter a world and load a schematic first");
        if (args.size() > 1 && args[1] != "temporary" && args[1] != "permanent") throw CommandError("Foundation policy must be temporary or permanent");
        const auto source = bot.schematics().schematic(); const auto origin = bot.schematics().origin();
        const auto material = baritone::BlockFilter::normalize(args.size() > 2 ? args[2] : "cobblestone");
        const int depth = args.size() > 3 ? parseInt(args[3], "support depth") : 16;
        if (args[0] == "start") bot.cancelAll();
        bot.baritone().construction().start(source, origin, material, depth, args.size() > 1 && args[1] == "permanent", args[0] == "start");
    }});
    manager.add({{"workflow"}, "workflow <node|list|run|pause|restart|clear>", "Edit a bounded graph with inventory branches, loops and failure paths", [&bot](const Args& args) {
        bot.prepareTasks(); auto& flow = bot.workflow();
        if(args.size()==1 && args[0]=="templates") {
            for(const auto& entry:baritone::workflowTemplates())chat::info(entry.name+" "+entry.arguments+": "+entry.description);
            chat::info("#workflow template name arguments... loads a paused graph; inspect it before #workflow run"); return;
        }
        if(args.size()>=2 && args[0]=="template") {
            std::map<std::string,int> stock; for(int slot=0;slot<36;++slot){const auto s=bot.player().hotbar(slot);if(!s.empty())stock[s.name]+=s.count;}
            auto parsed=baritone::instantiateWorkflow(args[1],Args(args.begin()+2,args.end()),bot.identity(),stock);
            bot.cancelAll(); bot.replaceWorkflow(std::move(parsed)); chat::info("Workflow template loaded and paused; inspect #workflow list before running"); return;
        }
        if (args.empty() || (args.size() == 1 && args[0] == "list")) {
            chat::info(std::format("Workflow: {} nodes, current {}, {}. {}", flow.nodes().size(), flow.current(), flow.running() ? "running" : "paused", flow.reason()));
            for (std::size_t i = 0; i < flow.nodes().size(); ++i) { const auto& n = flow.nodes()[i]; chat::info(std::format("{}: {} -> success {}, failure {}, visits {}/{}", i, n.task.kind, n.success, n.failure, n.visits, n.visitLimit)); } return;
        }
        if (args.size() == 1 && args[0] == "run") { bot.resumeWorkflow(); return; }
        if (args.size() == 1 && args[0] == "pause") { bot.cancelAll(); return; }
        if (args.size() == 1 && args[0] == "restart") { bot.cancelAll(); flow.restart(); bot.saveWorkflow(); return; }
        if (args.size() == 1 && args[0] == "clear") { bot.cancelAll(); baritone::Workflow fresh; fresh.bind(bot.identity()); bot.replaceWorkflow(std::move(fresh)); return; }
        if (args.size() == 2 && args[0] == "load") {
            const auto file = std::filesystem::u8path(args[1]);
            if (std::filesystem::file_size(file) > 2 * 1024 * 1024) throw CommandError("Workflow file exceeds two MiB");
            std::ifstream input(file); if (!input) throw CommandError("Cannot read workflow file");
            auto parsed = baritone::Workflow::decode(std::string(std::istreambuf_iterator<char>(input), {})); parsed.bind(bot.identity()); parsed.restart();
            bot.cancelAll(); bot.replaceWorkflow(std::move(parsed)); chat::info("Workflow graph loaded and paused; #workflow run starts it"); return;
        }
        if (args.size() >= 7 && args[0] == "node") {
            if (!bot.workflowHealthy()) throw CommandError("Repair the workflow checkpoint or explicitly clear/load it before editing");
            const int index = parseInt(args[1], "node index"), limit = parseInt(args[4], "visit limit"), seconds = parseInt(args[5], "timeout seconds");
            if (index < 0 || limit < 1 || seconds < 1 || seconds > 86400) throw CommandError("Invalid workflow index, visits or timeout (1..86400 seconds)");
            baritone::Workflow::Node node; node.success = parseInt(args[2], "success branch"); node.failure = parseInt(args[3], "failure branch"); node.visitLimit = unsigned(limit); node.task.timeoutTicks = uint64_t(seconds) * 20;
            node.task.kind = args[6]; node.task.arguments.assign(args.begin() + 7, args.end());
            flow.bind(bot.identity()); flow.set(std::size_t(index), std::move(node)); bot.saveWorkflow(); chat::info("Workflow node saved; edits reset graph progress"); return;
        }
        throw CommandError("Usage: #workflow node index success failure visits timeoutSeconds kind arguments...; -1 finishes, -2 stops. list|run|pause|restart|clear");
    }});
    manager.add({{"doctor"}, "doctor", "Read compatibility and module prerequisites without changing game state", [&bot](const Args& args) {
        if (!args.empty()) throw CommandError("Usage: #doctor");
        const bool compatible = gameversion::validateNativeProfile();
        chat::info(std::format("Game package {}: native profile {}", gameversion::profile().package, compatible ? "matched" : "mismatched"));
        chat::info("Available x64 packages: " + gameversion::supportedPackages());
        std::size_t resolved = 0;
        for (const auto* signature : sigs::all()) {
            if (signature->address && mem::isReadable(reinterpret_cast<const void*>(signature->address), 1)) ++resolved;
            else chat::error("Missing native prerequisite: " + std::string(signature->name));
        }
        chat::info(std::format("Resolved native signatures: {}/{}", resolved, sigs::all().size()));
        auto group = [](const char* name, std::initializer_list<const sigs::Signature*> required) {
            const bool ready = std::ranges::all_of(required, [](const auto* sig) { return sig->address && mem::isReadable(reinterpret_cast<const void*>(sig->address), 1); });
            chat::info(std::string(name) + ": " + (ready ? "native entry points resolved" : "native entry points unavailable"));
        };
        group("Movement", {&sigs::Level_subTick, &sigs::ClientInput_tick, &sigs::LocalPlayer_applyTurnDelta});
        group("Inventory requests", {&sigs::ItemStackNet_beginRequest, &sigs::ItemStackNet_addRequestAction, &sigs::ItemStackNet_endRequest, &sigs::ItemStackNet_handleResponse, &sigs::ItemStackBase_copy});
        group("Overlay rendering", {&sigs::LevelRenderer_renderLevel, &sigs::Tessellator_begin, &sigs::Tessellator_vertex, &sigs::MeshHelpers_renderImmediately});
        chat::info(bot.player().valid() ? "World/player adapter: available" : "World/player adapter: enter an existing world");
        chat::info(std::format("Recipe descriptions: {} outputs; loadout reserve policy {}", bot.recipeBook().recipes().size(), bot.baritone().loadouts().healthy() ? "ready" : "blocked by an unreadable file"));
        chat::info("Resolved addresses establish prerequisites, not complete gameplay validation. See the module validation roadmap");
    }});
    manager.add({{"loadout"}, "loadout <capture|set|list|check|equip|use|off|remove|load|reset>", "Save inventory quantities, equip hotbar roles and preserve minimum item reserves", [&bot](const Args& args) {
        if (args.empty()) throw CommandError("Usage: #loadout capture name; set name item minimum target [hotbarSlot] [durabilityPercent]; list; check|equip|use|remove name; off; load; reset");
        auto& store = bot.baritone().loadouts(); const auto file = paths::dataDir() / "loadouts.txt";
        if (args[0] == "fill" && (args.size() == 2 || args.size() == 3)) {
            bot.prepareTasks(); std::map<std::string, int> targets;
            for (const auto& [item, rule] : store.profile(args[1])) if (rule.target > 0) targets[item] = rule.target;
            bot.baritone().logistics().start(std::move(targets), args.size() == 3 ? args[2] : "", args[1]); return;
        }
        if (args[0] == "list" && args.size() == 1) {
            for (const auto& [name, rules] : store.profiles()) chat::info(std::format("{}: {} item rules{}", name, rules.size(), store.active() == name ? " (active reserves)" : ""));
            chat::info(store.healthy() ? "Loadout policy ready" : "Loadout policy blocked; reload, repair or explicitly reset it"); return;
        }
        if (args[0] == "check" && args.size() == 2) {
            if (!bot.player().valid()) throw CommandError("Enter a world first");
            for (const auto& need : store.check(args[1], bot.player()))
                chat::info(std::format("{}: have {}, minimum {}, target {}, missing {}, hotbar {}", need.rule.item, need.have, need.rule.minimum, need.rule.target, need.missing, need.hotbarReady ? "ready" : "needs equipping"));
            return;
        }
        auto updated = store;
        if (args[0] == "capture" && args.size() == 2) {
            if (!bot.player().valid()) throw CommandError("Enter a world first");
            updated.capture(args[1], bot.player());
        } else if (args[0] == "set" && args.size() >= 5 && args.size() <= 7) {
            updated.set(args[1], {args[2], parseInt(args[3], "minimum quantity"), parseInt(args[4], "target quantity"),
                args.size() > 5 ? parseInt(args[5], "hotbar slot") : -1, args.size() > 6 ? parseInt(args[6], "minimum remaining durability percent") : 0});
        } else if ((args[0] == "use" || args[0] == "equip") && args.size() == 2) {
            updated.activate(args[1]);
            if (args[0] == "equip" && (!bot.player().valid() || bot.player().containerOpen() || bot.player().inventoryMovePending()))
                throw CommandError("Close containers and wait for inventory actions before equipping");
        } else if (args[0] == "off" && args.size() == 1) updated.activate("");
        else if (args[0] == "remove" && args.size() == 2) updated.remove(args[1]);
        else if (args[0] == "load" && args.size() == 1) {
            // A failed reload must leave reserves blocked until explicitly resolved.
            store.load(file); chat::info("Loadout profiles loaded"); return;
        } else if (args[0] == "reset" && args.size() == 1) updated = {};
        else throw CommandError("Usage: #loadout capture|set|list|check|equip|use|off|remove|load|reset");
        updated.save(file); store = std::move(updated);
        if (args[0] == "equip") {
            const auto rules = store.profile(args[1]); bot.cancelAll();
            bot.baritone().loadout().start(args[1], rules);
        }
        chat::info("Loadout profiles saved; active minimum quantities are protected from storage deposits");
    }});
    manager.add({{"recipe"}, "recipe <list|set|remove|load|save|reset>", "Describe ingredient dependencies; native recipes and server output remain authoritative", [&bot](const Args& args) {
        if (args.empty()) throw CommandError("Usage: #recipe list; set output count quantity*item|alternative ...; remove output; load; save; reset");
        const auto file = paths::dataDir() / "recipes.txt";
        if (args[0] == "list" && (args.size() == 1 || args.size() == 2)) {
            std::size_t shown = 0;
            for (const auto& [id, definition] : bot.recipeBook().recipes()) {
                if (args.size() == 2 && id.find(args[1]) == std::string::npos) continue;
                if (++shown <= 32) chat::info(std::format("{} x{}: {} ingredient groups", id, definition.count, definition.ingredients.size()));
            }
            chat::info(std::format("{} matching recipe descriptions; use #craft plan item count for dependencies", shown)); return;
        }
        auto updated = bot.recipeBook();
        if (args[0] == "set" && args.size() >= 4 && args.size() <= 12) {
            baritone::ProductionRecipe definition{args[1], parseInt(args[2], "recipe output count"), {}};
            for (std::size_t i = 3; i < args.size(); ++i) {
                const auto separator = args[i].find('*');
                if (separator == std::string::npos) throw CommandError("Ingredients use quantity*item|alternative, for example 2*oak_planks|spruce_planks");
                baritone::RecipeIngredient ingredient;
                ingredient.count = parseInt(args[i].substr(0, separator), "ingredient count");
                std::string alternatives = args[i].substr(separator + 1);
                for (std::size_t from = 0;;) {
                    const auto end = alternatives.find('|', from);
                    ingredient.alternatives.push_back(alternatives.substr(from, end == std::string::npos ? end : end - from));
                    if (end == std::string::npos) break;
                    from = end + 1;
                }
                definition.ingredients.push_back(std::move(ingredient));
            }
            updated.set(std::move(definition));
        } else if (args[0] == "remove" && args.size() == 2) updated.remove(args[1]);
        else if (args[0] == "reset" && args.size() == 1) updated = baritone::RecipeBook::vanillaBasics();
        else if (args[0] == "load" && args.size() == 1) updated.load(file);
        else if (args[0] == "import" && args.size() == 2) updated.load(std::filesystem::u8path(args[1]));
        else if (!(args[0] == "save" && args.size() == 1)) throw CommandError("Usage: #recipe list [item]; set output count quantity*item|alternative ...; remove output; load; save; reset");
        updated.save(file); bot.recipeBook() = std::move(updated);
        chat::info("Recipe descriptions saved; they do not override Minecraft's actual crafting recipes");
    }});
    manager.add({{"testdiscard"}, "testdiscard slot expectedItem expectedCount", "Dev: discard an exact Creative test stack through the normal inventory action", [&bot](const Args& args) {
        if (args.size()!=3) throw CommandError("Usage: #testdiscard slot expectedItem expectedCount");
        const int slot=parseInt(args[0],"slot"),count=parseInt(args[2],"count");
        const auto item=baritone::BlockFilter::normalize(args[1]);
        if (slot<0 || slot>=36 || count<1 || count>64) throw CommandError("Slot 0..35; expected count 1..64");
        bot.runInTick([&bot,slot,count,item] {
            auto& player=bot.player();
            if (!player.valid() || !player.isCreative() || !player.containerOpen() || player.inventoryMovePending()) {
                chat::error("Discard refused: open Creative inventory and wait for pending actions"); return;
            }
            const auto stack=player.hotbar(slot);
            if (stack.name!=item || stack.count!=count) {
                chat::error("Discard refused: open Creative inventory and match the exact current item/count"); return;
            }
            if (!sdk::discardInventoryStack(*sdk::ClientInstance::get()->localPlayer(),slot,count)) chat::error("The normal Creative discard action was unavailable");
            else chat::info("Creative discard submitted; verify the normal server response and #inv before continuing");
        });
    }});
    manager.add({{"craft"}, "craft <plan item count | auto station item count [supply location] | status | list [item] | once item | state | station item count>", "Use live recipe entries and normal server-confirmed crafting actions; auto with supply fetches missing ingredients from a registered storage location first", [&bot](const Args& args) {
        if (args.size() == 1 && args[0] == "status") {
            auto& production = bot.baritone().production();
            chat::info((production.isActive() ? production.displayName() : "Recursive production idle") +
                (production.failure().empty() ? "" : ": " + production.failure())); return;
        }
        if (args.size() == 3 && args[0] == "plan") {
            bot.baritone().production().start(bot.recipeBook(), {}, args[1], parseInt(args[2], "additional output"), false); return;
        }
        if ((args.size() == 4 || args.size() == 6) && args[0] == "auto") {
            bot.prepareTasks(); const auto& locations = bot.baritone().storage().locations();
            const auto found = locations.find(args[1]);
            if (found == locations.end()) throw CommandError("Register the crafting table with #storage add first");
            const auto position = found->second;
            const int count = parseInt(args[3], "additional output");
            if (count < 1 || count > 2304) throw CommandError("Additional output must be 1..2304");
            bot.cancelAll();
            if (args.size() == 6) {
                // Supply-aware crafting: withdraw missing ingredients from the
                // named registered storage location first (the #produce path).
                if (args[4] != "supply") throw CommandError("Usage: #craft auto <station> <item> <count> [supply <location>]");
                if (!locations.contains(args[5])) throw CommandError("Unknown registered storage location: " + args[5]);
                bot.baritone().produce().start(bot.recipeBook(), position, args[2], count, args[5]);
                chat::info(std::format("Crafting {} with supply from {}; progress with #produce status", args[2], args[5]));
                return;
            }
            bot.baritone().production().start(bot.recipeBook(), position, args[2], count, true); return;
        }
        if (args.size()==1 && args[0]=="state") {
            chat::info(std::format("Craft state {}: {}",int(bot.player().craftState()),bot.player().craftError())); return;
        }
        if (args.size()==2 && args[0]=="once") {
            if ((bot.baritone().workshop().isActive() || bot.baritone().produce().isActive() || bot.baritone().production().executing())) throw CommandError("Stop recursive production before manually crafting");
            if (!bot.player().containerOpen()) throw CommandError("Open a crafting interface first");
            const auto item=baritone::BlockFilter::normalize(args[1]);
            bot.runInTick([&bot,item] {
                const auto choices=bot.player().recipes(item);
                if (choices.empty() || !bot.player().craftRecipe(choices.front())) chat::error(bot.player().craftError().empty() ? "No available recipe or inventory action is pending" : bot.player().craftError());
                else chat::info("Crafting started; #craft state and #inv show its result");
            }); return;
        }
        if ((args.size()==1 || args.size()==2) && args[0]=="list") {
            if (!bot.player().containerOpen()) throw CommandError("Open a crafting interface in Minecraft first");
            auto choices=bot.player().recipes(args.size()==2 ? baritone::BlockFilter::normalize(args[1]) : "");
            for (std::size_t i=0;i<std::min<std::size_t>(choices.size(),32);++i) chat::info(std::format("{} x{}: {} slot {}",choices[i].item,choices[i].count,choices[i].collection,choices[i].slot));
            chat::info(std::format("{} visible recipes; ingredients and unlocks are checked by Minecraft when crafting",choices.size())); return;
        }
        if (args.size()!=3) throw CommandError("Usage: #craft list [item]; #craft station item count");
        if ((bot.baritone().workshop().isActive() || bot.baritone().produce().isActive() || bot.baritone().production().executing())) throw CommandError("Stop recursive production before starting another crafting job");
        bot.prepareTasks(); const auto& locations=bot.baritone().storage().locations(); auto found=locations.find(args[0]);
        if (found==locations.end()) throw CommandError("Register the crafting table with #storage add first");
        bot.baritone().craft().start(found->second,args[1],parseInt(args[2],"additional output target"));
    }});
    manager.add({{"smelt"}, "smelt station input output count fuel fuelCount", "Load an empty registered furnace, wait for a one-to-one recipe and collect the output", [&bot](const Args& args) {
        if ((bot.baritone().workshop().isActive() || bot.baritone().produce().isActive() || bot.baritone().production().executing())) throw CommandError("Stop recursive production before starting a smelting job");
        if (args.size()!=6) throw CommandError("Usage: #smelt station input output count fuel fuelCount. Example: #smelt furnace raw_iron iron_ingot 8 coal 1");
        bot.prepareTasks(); const auto& locations=bot.baritone().storage().locations();
        auto location=locations.find(args[0]); if (location==locations.end()) throw CommandError("Register the furnace position with #storage add first");
        bot.baritone().smelt().start(location->second,args[1],args[2],parseInt(args[3],"input/output count"),args[4],parseInt(args[5],"fuel count"));
    }});
    manager.add({{"vehicle"}, "vehicle <board boat|horse | goto boat|horse x y z | dismount>", "Navigate wide water/ground corridors using a boat or saddled adult mount", [&bot](const Args& args) {
        if (args.size()==1 && args[0]=="dismount") { bot.cancelAll(); bot.baritone().vehicle().dismount(); return; }
        if ((args.size()==2 && args[0]=="board") || (args.size()==5 && args[0]=="goto")) {
            if (args[1]!="boat" && args[1]!="horse") throw CommandError("Vehicle kind must be boat or horse");
            auto kind=args[1]=="boat" ? baritone::VehicleKind::Boat : baritone::VehicleKind::Horse;
            const auto here=bot.baritone().playerFeet(); bot.cancelAll();
            if (args[0]=="board") bot.baritone().vehicle().board(kind);
            else bot.baritone().vehicle().navigate(kind,{parseCoord(args[2],here.x,"x"),parseCoord(args[3],here.y,"y"),parseCoord(args[4],here.z,"z")});
            return;
        }
        throw CommandError("Usage: #vehicle board boat|horse; #vehicle goto boat|horse x y z; #vehicle dismount");
    }});
    manager.add({{"rail"}, "rail <add name [x y z]|remove name|list|inspect name|inspect x y z|route from to|go from to|status>", "Register rail stations, inspect stopping platforms and ride a passenger minecart", [&bot](const Args& args) {
        auto& trip = bot.baritone().rail();
        if (args == Args{"status"}) { chat::info(trip.displayName()); return; }
        const auto world = bot.baritone().world();
        if (!world || !bot.player().valid() || bot.waypoints().path().empty()) throw CommandError("Enter a world first");
        const auto stations = bot.waypoints().list("rail");
        auto named = [&](const std::string& name) {
            return std::ranges::find_if(stations, [&](const auto& wp) { return wp.dimension == world->dimension() && wp.name == name; });
        };
        if (args == Args{"list"}) {
            std::size_t count = 0;
            for (const auto& station : stations) {
                if (station.dimension != world->dimension()) continue;
                chat::info(std::format("{} at {}", station.name, station.pos));
                if (++count == 32) { chat::info("Showing up to 32 stations in this dimension"); break; }
            }
            if (!count) chat::info("No registered rail stations in this dimension");
            return;
        }
        if ((args.size() == 2 || args.size() == 4) && args[0] == "inspect") {
            baritone::BlockPos position;
            if (args.size() == 2) {
                const auto station = named(args[1]);
                if (station == stations.end()) throw CommandError("Unknown station in this dimension");
                position = station->pos;
            } else {
                const auto here = bot.baritone().playerFeet();
                position = {parseCoord(args[1], here.x, "x"), parseCoord(args[2], here.y, "y"), parseCoord(args[3], here.z, "z")};
            }
            const auto issue = baritone::railStoppingIssue(*world, position);
            chat::info(std::format("Rail at {}: {}", position, issue.empty() ? "Stopping platform ready" : issue));
            return;
        }
        if ((args.size() == 2 || args.size() == 5) && args[0] == "add") {
            const auto& name = args[1];
            if (name.empty() || name.size() > 40 || name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != name.npos)
                throw CommandError("Use 1..40 letters, digits, underscores or hyphens for a station name");
            if (named(name) != stations.end()) throw CommandError("A station already uses that name in this dimension");
            const auto here = bot.baritone().playerFeet();
            std::optional<baritone::BlockPos> pos = baritone::railBelow(*world, bot.player().position());
            if (args.size() == 5) pos = baritone::BlockPos{parseCoord(args[2], here.x, "x"), parseCoord(args[3], here.y, "y"), parseCoord(args[4], here.z, "z")};
            if (!pos || !baritone::railUsable(*world, *pos)) throw CommandError("Use the coordinates of a loaded, unobstructed rail block");
            const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            bot.waypoints().add({"rail", name, *pos, world->dimension(), now});
            chat::info(std::format("Rail station {} at {} registered", name, *pos));
            return;
        }
        if (args.size() == 2 && args[0] == "remove") {
            const auto station = named(args[1]);
            if (station == stations.end()) throw CommandError("Unknown station in this dimension");
            bot.waypoints().removeExact(*station);
            chat::info("Rail station removed");
            return;
        }
        if (args.size() == 3 && (args[0] == "route" || args[0] == "go")) {
            const auto from = named(args[1]), to = named(args[2]);
            if (from == stations.end() || to == stations.end()) throw CommandError("Register both stations in this dimension first");
            if (args[0] == "go") {
                bot.cancelAll();
                trip.start(from->pos, to->pos);
                chat::info(std::format("Rail trip from {} to {} started", from->name, to->name));
            } else {
                const auto route = baritone::findRailPath(*world, from->pos, to->pos);
                if (!route.error.empty()) throw CommandError(route.error);
                const auto issue = baritone::railStoppingIssue(*world, to->pos);
                chat::info(std::format("{} to {}: {} connected rails. {}", from->name, to->name, route.points.size(),
                    issue.empty() ? "Stopping platform ready" : issue));
            }
            return;
        }
        throw CommandError("Usage: #rail add name [x y z] | remove name | list | inspect name | inspect x y z | route from to | go from to | status");
    }});
    manager.add({{"trees"}, "trees [count]", "Harvest complete trees in the selection and replant matching saplings", [&bot](const Args& args) {
        if (args.size()>1) throw CommandError("Usage: #trees [count]");
        const auto& sels=bot.baritone().selections().all(); if (sels.empty()) throw CommandError("Select the complete trees and canopy with #sel first");
        const auto selection=sels.back(); const int count=args.empty() ? 1 : parseInt(args[0],"tree count");
        bot.cancelAll(); bot.baritone().trees().start(selection,count);
    }});
    manager.add({{"quarry"}, "quarry <plan|start [lights]|status|unload location|unload off>", "Excavate selected terrain top-down while preserving an access ramp", [&bot](const Args& args) {
        if (args.size()==1 && args[0]=="status") {
            chat::info(bot.quarry().failure().empty() ? bot.quarry().ready() ? "Quarry preflight passed" : "Quarry preflight not complete" : bot.quarry().failure()); return;
        }
        if (args.size()==2 && args[0]=="unload") {
            bot.prepareTasks();
            if (args[1]!="off" && !bot.baritone().storage().locations().contains(args[1])) throw CommandError("Register the storage location first");
            bot.setQuarryStorage(args[1]=="off" ? "" : args[1]); return;
        }
        if ((args.size()==1 || (args.size()==2 && args[1]=="lights")) && (args[0]=="plan" || args[0]=="start")) {
            const auto& sels=bot.baritone().selections().all(); if (sels.empty()) throw CommandError("Select the quarry volume with #sel first");
            bot.startQuarry(sels.back(),args.size()==2,args[0]=="start"); return;
        }
        throw CommandError("Usage: #quarry plan|start [lights]; status; unload location|off");
    }});
    manager.add({{"portal"}, "portal <add|remove|link|unlink|list|route|go|scale>", "Plan routes through registered dimension links and walk to the next portal", [&bot](const Args& args) {
        bot.prepareTasks(); auto& graph = bot.portals();
        if (args.empty()) throw CommandError("Usage: #portal add name [dimension x y z]; link from to [oneway]; route destination; go destination; scale dimension");
        const auto here = bot.baritone().playerFeet();
        if (args[0] == "list" && args.size() == 1) {
            for (const auto& [name,node] : graph.nodes()) chat::info(std::format("{}: dimension {}, {}",name,node.dimension,node.position));
            for (const auto& [a,b] : graph.links()) chat::info(a + " -> " + b);
            return;
        }
        if (args[0] == "scale" && args.size() == 2) {
            chat::info(std::format("Equivalent position: {}. Actual portal connections must be registered explicitly", baritone::PortalGraph::equivalent(here,bot.identity().dimension,parseInt(args[1],"dimension")))); return;
        }
        if ((args[0] == "route" || args[0] == "go") && args.size() == 2) {
            const auto route = graph.route(bot.identity().dimension,here,args[1]);
            chat::info(std::format("Estimated route cost {:.0f} (terrain and portal loading time vary)",route.cost));
            for (const auto& stop : route.stops) { const auto& node = graph.nodes().at(stop); chat::info(std::format("{}: dimension {}, {}",stop,node.dimension,node.position)); }
            if (args[0] == "go") {
                bot.startPortalJourney(args[1]);
            }
            return;
        }
        if (args[0] == "add" && (args.size() == 2 || args.size() == 6)) {
            graph.add(args[1],args.size()==2 ? bot.identity().dimension : parseInt(args[2],"dimension"),args.size()==2 ? here : baritone::BlockPos{parseInt(args[3],"x"),parseInt(args[4],"y"),parseInt(args[5],"z")});
        } else if (args[0] == "remove" && args.size() == 2) graph.remove(args[1]);
        else if (args[0] == "link" && (args.size() == 3 || (args.size()==4 && args[3]=="oneway"))) graph.link(args[1],args[2],args.size()==3);
        else if (args[0] == "unlink" && args.size() == 3) graph.unlink(args[1],args[2]);
        else throw CommandError("Usage: #portal add name [dimension x y z]; remove name; link from to [oneway]; unlink from to; list; route|go destination; scale dimension");
        graph.save(bot.worldDataPath("portals", false)); chat::info("Portal graph saved for this world");
    }});
    manager.add({{"restock"}, "restock <item item target [source] | auto on [source] | auto off | status>", "Refill absolute inventory targets and resume a builder after a confirmed supply trip", [&bot](const Args& args) {
        bot.prepareTasks(); auto& b = bot.baritone();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(std::string("Automatic builder restocking: ") + (b.autoRestockEnabled() ? "enabled" : "disabled"));
            chat::info(b.logistics().isActive() ? b.logistics().displayName() : "Logistics idle: " + b.logistics().failure()); return;
        }
        if (args.size() >= 2 && args.size() <= 3 && args[0] == "auto" && (args[1] == "on" || (args[1] == "off" && args.size() == 2))) {
            b.autoRestock(args[1] == "on", args.size() == 3 ? args[2] : "");
            chat::info(args[1] == "on" ? "Builder restocking enabled; stop/world changes disable it" : "Automatic builder restocking disabled"); return;
        }
        if ((args.size() == 3 || args.size() == 4) && args[0] == "item") {
            b.logistics().start({{args[1], parseInt(args[2], "absolute inventory target")}}, args.size() == 4 ? args[3] : ""); return;
        }
        throw CommandError("Usage: #restock item item target [source]; auto on [source]; auto off; status");
    }});
    manager.add({{"shulker"}, "shulker <inspect slot|withdraw slot item count x y z|status>", "Inspect or withdraw supplies from a portable shulker box in the hotbar", [&bot](const Args& args) {
        if (args == Args{"status"}) { chat::info(bot.baritone().shulker().displayName()); return; }
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        const bool inspect = args.size() == 2 && args[0] == "inspect";
        if (!inspect && !(args.size() == 7 && args[0] == "withdraw"))
            throw CommandError("Usage: #shulker inspect slot | withdraw slot item count x y z | status");
        const int slot = parseInt(args[1], "hotbar slot");
        if (slot < 1 || slot > (inspect ? 36 : 9))
            throw CommandError(inspect ? "Use inventory slot 1..36" : "Use hotbar slot 1..9");
        if (inspect) {
            auto box = bot.player().portableShulker(slot - 1);
            if (!box) throw CommandError("No supported shulker in this slot, or its contents could not be read");
            std::map<std::string, int> items;
            for (const auto& [index, stack] : box->items) items[stack.name] += stack.count;
            chat::info(std::format("Slot {}: {}, {} occupied slots", slot, box->block, box->items.size()));
            for (const auto& [name, count] : items) chat::info(std::format("{} x{}", name, count));
            return;
        }
        const auto here = bot.baritone().playerFeet();
        const int count = parseInt(args[3], "quantity");
        const baritone::BlockPos position{parseCoord(args[4], here.x, "x"), parseCoord(args[5], here.y, "y"), parseCoord(args[6], here.z, "z")};
        bot.cancelAll();
        bot.baritone().shulker().start(slot - 1, args[2], count, position);
        chat::info(std::format("Preparing a portable withdrawal at {}", position));
    }});
    manager.add({{"storage"}, "storage <add|remove|list|open|inspect|scan|find|sort [categories...]|categories|withdraw|deposit>", "Register containers, transfer supplies and return to the interrupted task", [&bot](const Args& args) {
        bot.prepareTasks(); auto& storage = bot.baritone().storage();
        if (args.size() == 2 && args[0] == "find") {
            const auto item = baritone::BlockFilter::normalize(args[1]); std::size_t found = 0;
            for (const auto& [name, seen] : storage.observations()) {
                const auto count = seen.items.find(item);
                if (count != seen.items.end()) { ++found; chat::info(std::format("{}: {} x{} (last observed at Unix time {}; inspect again if changed)", name, item, count->second, seen.observedAt)); }
            }
            chat::info(std::format("{} last-seen matches; #storage scan all refreshes registered containers", found)); return;
        }
        if (args.size() == 2 && args[0] == "scan") { bot.baritone().logistics().survey(args[1] == "all" ? "" : args[1]); return; }
        if (args.size() >= 2 && args[0] == "sort") {
            if (bot.baritone().logistics().isActive() || (bot.baritone().workshop().isActive() || bot.baritone().produce().isActive() || bot.baritone().production().executing())) throw CommandError("Finish current production/logistics first");
            std::vector<std::string> categories;
            for (std::size_t i = 2; i < args.size(); ++i) {
                const auto& known = baritone::StorageProcess::knownCategories();
                if (std::ranges::find(known, args[i]) == known.end()) throw CommandError("Unknown sort category: " + args[i]);
                categories.push_back(args[i]);
            }
            storage.sort(args[1], true, categories); return;
        }
        if (args.size() == 1 && args[0] == "categories") {
            std::string list;
            for (const auto& category : baritone::StorageProcess::knownCategories()) list += (list.empty() ? "" : ", ") + category;
            chat::info("Sort categories (in order): " + list);
            return;
        }
        if (args.size()==2 && args[0]=="open") {
            if ((bot.baritone().workshop().isActive() || bot.baritone().produce().isActive() || bot.baritone().production().executing()) || bot.baritone().logistics().isActive()) throw CommandError("Stop production/logistics before opening another container");
            auto found=storage.locations().find(args[1]); if (found==storage.locations().end()) throw CommandError("Unknown storage location");
            const auto position=found->second;
            bot.runInTick([&bot,position] { if (!bot.player().openContainerAt(position)) chat::error("Could not open the registered container; check reach, line of sight and current screen"); });
            return;
        }
        if (args.size() == 1 && args[0] == "list") {
            for (const auto& [name, pos] : storage.locations()) chat::info(std::format("{}: {}", name, pos)); return;
        }
        if (args.size() == 1 && args[0] == "inspect") {
            if (!bot.player().containerOpen()) throw CommandError("Open a container in Minecraft first");
            for (const auto& slot : bot.player().containerSlots()) if (!slot.playerInventory && !slot.stack.empty())
                chat::info(std::format("{} slot {}: {} x{}", slot.collection, slot.slot, slot.stack.name, slot.stack.count));
            return;
        }
        if (args.size() == 5 && args[0] == "add") {
            auto p = bot.player().position();
            storage.addLocation(args[1], {parseCoord(args[2], int(std::floor(p.x)), "x"), parseCoord(args[3], int(std::floor(p.y)), "y"), parseCoord(args[4], int(std::floor(p.z)), "z")});
            storage.save(bot.worldDataPath("storage")); chat::info("Storage location saved"); return;
        }
        if (args.size() == 2 && args[0] == "remove") { storage.removeLocation(args[1]); storage.save(bot.worldDataPath("storage")); return; }
        if ((args.size() == 3 || args.size() == 4) && (args[0] == "withdraw" || args[0] == "deposit")) {
            if ((bot.baritone().workshop().isActive() || bot.baritone().produce().isActive() || bot.baritone().production().executing()) || bot.baritone().logistics().isActive()) throw CommandError("Stop production/logistics before starting a manual storage job");
            const auto item = baritone::BlockFilter::normalize(args[2]);
            int count = args.size() == 4 ? parseInt(args[3], "count") : args[0] == "withdraw" ? 64 : bot.player().countItem(item);
            storage.start(args[1], item, count, args[0] == "withdraw"); return;
        }
        throw CommandError("Usage: #storage add name x y z; remove name; list; inspect; withdraw|deposit name item [count]");
    }});
    manager.add({{"animals"}, "animals <list|breed species count [radius] [name:<text>]|harvest species count keep [radius] [name:<text>]>", "Breed confirmed adults or harvest while preserving a minimum adult population; name: restricts targets to that custom name", [&bot](const Args& args) {
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        if (args.size() == 1 && args[0] == "list") {
            for (const auto& entity : bot.player().entities()) if (!entity.isItem && !entity.isPlayer) {
                const std::string named = entity.customName.empty() ? std::string{} : std::format(", name \"{}\"", entity.customName);
                chat::info(std::format("{} id {}{}: age {}, breeding {}, position {:.1f} {:.1f} {:.1f}", entity.type, entity.id, named,
                    !entity.baby ? "unknown" : *entity.baby ? "baby" : "adult", !entity.inLove ? "unknown" : *entity.inLove ? "in love" : "not in love", entity.position.x, entity.position.y, entity.position.z));
            }
            return;
        }
        if (args.size() >= 3 && (args[0] == "breed" || args[0] == "harvest")) {
            bool harvest = args[0] == "harvest";
            // optional trailing filters: name:<text> (custom name), adult (no-op here)
            std::string nameFilter;
            Args clean{args[0], args[1], args[2]};
            for (std::size_t i = 3; i < args.size(); ++i) {
                if (args[i].starts_with("name:") && args[i].size() > 5) nameFilter = args[i].substr(5);
                else if (args[i] == "adult") { /* adults are already the only targets */ }
                else if (args[i] == "baby") throw CommandError("baby targeting is not available for #animals (try #follow entity <type> baby)");
                else clean.push_back(args[i]);
            }
            if ((!harvest && clean.size() != 3 && clean.size() != 4) || (harvest && clean.size() != 4 && clean.size() != 5)) throw CommandError("Usage: #animals breed species count [radius] [name:<text>]; #animals harvest species count keep [radius] [name:<text>]");
            int radius = clean.size() == (harvest ? 5 : 4) ? parseInt(clean.back(), "radius") : 16;
            bot.cancelAll();
            bot.baritone().animals().start(clean[1], harvest, parseInt(clean[2], "count"), harvest ? parseInt(clean[3], "minimum kept adults") : 2, radius, nameFilter);
            return;
        }
        throw CommandError("Usage: #animals list|breed|harvest");
    }});
    manager.add({{"breed"}, "breed <species> <babies> [radius] [name:<text>]", "Repeatedly breed a species (cow, mooshroom, sheep, chicken, pig, rabbit) until that many babies are born; needs the animals' feed in the inventory; name: restricts to animals with that custom name", [&bot](const Args& args) {
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        if (args.size() < 2) throw CommandError("Usage: #breed <cow|mooshroom|sheep|chicken|pig|rabbit> <babies 1..64> [radius 1..64] [name:<text>]");
        const int babies = parseInt(args[1], "baby count");
        int radius = 16;
        bool radiusSet = false;
        std::string nameFilter;
        for (std::size_t i = 2; i < args.size(); ++i) {
            if (args[i].starts_with("name:") && args[i].size() > 5) nameFilter = args[i].substr(5);
            else if (args[i] == "adult") { /* adults are the only breeders */ }
            else if (args[i] == "baby") throw CommandError("#breed targets adults (babies are the goal, not the breeders)");
            else if (!radiusSet) { radius = parseInt(args[i], "radius"); radiusSet = true; }
            else throw CommandError("Usage: #breed <species> <babies> [radius] [name:<text>]");
        }
        bot.cancelAll();
        try { bot.baritone().animals().startBreeding(args[0], babies, radius, nameFilter); } catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info(std::format("Breeding {} until {} baby(ies) are born{}", args[0], babies,
                               nameFilter.empty() ? std::string{} : std::format(" (named \"{}\")", nameFilter)));
    }});
    manager.add({{"shear"}, "shear [count] [radius] [name:<text>]|status", "Shear sheep with held shears (count sheep to shear, default 1)", [&bot](const Args& args) {
        auto& animals = bot.baritone().animals();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(animals.isActive() ? animals.displayName() : "Shearing idle");
            return;
        }
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        int count = 1, radius = 16;
        bool countSet = false, radiusSet = false;
        std::string nameFilter;
        const auto numeric = [](const std::string& s) {
            return !s.empty() && std::ranges::all_of(s, [](unsigned char c) { return std::isdigit(c); });
        };
        for (const auto& arg : args) {
            if (arg.starts_with("name:") && arg.size() > 5) nameFilter = arg.substr(5);
            else if (numeric(arg) && !countSet) { count = parseInt(arg, "count"); countSet = true; }
            else if (numeric(arg) && !radiusSet) { radius = parseInt(arg, "radius"); radiusSet = true; }
            else throw CommandError("Usage: #shear [count] [radius] [name:<text>]; status");
        }
        bot.cancelAll();
        try { animals.startShearing("sheep", count, radius, nameFilter); } catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info(std::format("Shearing {} sheep{}", count, nameFilter.empty() ? std::string{} : std::format(" (named \"{}\")", nameFilter)));
    }});
    manager.add({{"milk"}, "milk [species] [count] [radius] [name:<text>]|status", "Milk cows/mooshrooms with a held bucket (count animals to milk, default 1)", [&bot](const Args& args) {
        auto& animals = bot.baritone().animals();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(animals.isActive() ? animals.displayName() : "Milking idle");
            return;
        }
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        std::string species = "cow";
        int count = 1, radius = 16;
        bool countSet = false, radiusSet = false, speciesSet = false;
        std::string nameFilter;
        const auto numeric = [](const std::string& s) {
            return !s.empty() && std::ranges::all_of(s, [](unsigned char c) { return std::isdigit(c); });
        };
        for (const auto& arg : args) {
            if (arg.starts_with("name:") && arg.size() > 5) nameFilter = arg.substr(5);
            else if (!speciesSet && (arg == "cow" || arg == "mooshroom")) { species = arg; speciesSet = true; }
            else if (numeric(arg) && !countSet) { count = parseInt(arg, "count"); countSet = true; }
            else if (numeric(arg) && !radiusSet) { radius = parseInt(arg, "radius"); radiusSet = true; }
            else throw CommandError("Usage: #milk [cow|mooshroom] [count] [radius] [name:<text>]; status");
        }
        bot.cancelAll();
        try { animals.startMilking(species, count, radius, nameFilter); } catch (const std::exception& error) { throw CommandError(error.what()); }
        chat::info(std::format("Milking {} {}s{}", count, species, nameFilter.empty() ? std::string{} : std::format(" (named \"{}\")", nameFilter)));
    }});
    manager.add({{"worldprofile"}, "worldprofile <on|off|status>", "Per-world settings profile: when on, this world's settings file overrides the global settings.txt on entry and receives later saves", [&bot](const Args& args) {
        if (args.size() == 1 && args[0] == "status") {
            chat::info(bot.worldProfileActive() ? std::format("Per-world profile active: {}", bot.worldProfilePath()) : "Per-world profile off (global settings.txt in use)");
            return;
        }
        if (args.size() == 1 && args[0] == "on") {
            if (!bot.player().valid()) throw CommandError("Enter a world first");
            if (!bot.enableWorldProfile()) throw CommandError("Could not write the per-world settings file");
            chat::info(std::format("Per-world profile enabled: {}", bot.worldProfilePath()));
            return;
        }
        if (args.size() == 1 && args[0] == "off") {
            bot.disableWorldProfile();
            chat::info("Per-world profile off; global settings reloaded");
            return;
        }
        throw CommandError("Usage: #worldprofile on|off|status");
    }});
    manager.add({{"composter"}, "composter <location>|stop|status", "Turn inventory crops/seeds into bone meal at a registered composter (fill, harvest, top up, repeat until no compostables remain)", [&bot](const Args& args) {
        auto& process = bot.baritone().composter();
        if (args.size() == 1 && args[0] == "status") {
            chat::info(process.isActive() ? std::format("Composting at the registered composter: {} bone meal made", process.produced()) : "Composting idle");
            if (!process.failure().empty()) chat::error(process.failure());
            return;
        }
        if (args.size() == 1 && args[0] == "stop") {
            process.onLostControl();
            chat::info(std::format("Composting stopped ({} bone meal made)", process.produced()));
            return;
        }
        if (args.size() != 1) throw CommandError("Usage: #composter <location>; stop; status");
        if (!bot.player().valid()) throw CommandError("Enter a world first");
        const auto& locations = bot.baritone().storage().locations();
        const auto found = locations.find(args[0]);
        if (found == locations.end()) throw CommandError("Register the composter with #storage add first");
        bot.cancelAll();
        bot.prepareTasks();
        process.start(found->second);
        chat::info(std::format("Composting started at '{}' ({} {}): bring seeds/crops (hotbar, or enable allowInventory)", args[0], found->second.x, found->second.z));
    }});
    manager.add({{"survival"}, "survival <on|off|home x y z|threshold food health>", "Eat safe food, retreat from nearby hostiles and return home for supplies", [&bot](const Args& args) {
        auto& assistant = bot.baritone().survival();
        if (args.empty()) {
            if (!bot.player().valid()) throw CommandError("Enter a world first");
            chat::info(std::format("Survival assistant {}. Mode: {}, health {:.0f}, food {}. Eating below {}, retreating at health {:.0f}",
                assistant.enabled() ? "enabled" : "disabled", bot.player().isCreative() ? "Creative (assistant inactive)" : "Survival/Adventure",
                bot.player().health(), bot.player().foodLevel(), assistant.eatBelow, assistant.retreatBelow)); return;
        }
        if (args.size() == 1 && (args[0] == "on" || args[0] == "off")) {
            assistant.setEnabled(args[0] == "on"); chat::info(args[0] == "on" ? "Survival assistant enabled; #stop disables it" : "Survival assistant disabled"); return;
        }
        if (args.size() == 4 && args[0] == "home") {
            const auto p = bot.player().position();
            assistant.setHome({parseCoord(args[1], int(std::floor(p.x)), "x"), parseCoord(args[2], int(std::floor(p.y)), "y"), parseCoord(args[3], int(std::floor(p.z)), "z")});
            chat::info("Survival home set in this dimension"); return;
        }
        if (args.size() == 3 && args[0] == "threshold") {
            int food = parseInt(args[1], "food"), health = parseInt(args[2], "health");
            if (food < 1 || food > 20 || health < 1 || health > 16) throw CommandError("Food must be 1..20; health must be 1..16");
            assistant.eatBelow = food; assistant.retreatBelow = static_cast<float>(health); return;
        }
        throw CommandError("Usage: #survival on|off; #survival home x y z; #survival threshold food health");
    }});
    manager.add({{"task", "queue"}, "task <add|list|resume|pause|retry|clear|configure|remove index>", "Persistent world-specific task workflows with conditions and recovery", [&bot](const Args& args) {
        bot.prepareTasks();
        auto& queue = bot.tasks();
        if (args.empty() || (args.size() == 1 && (args[0] == "list" || args[0] == "status"))) {
            chat::info(std::format("Task workflow: {}, current index {}, {} entries", queue.running() ? "running" : "paused", queue.currentIndex(), queue.tasks().size()));
            for (std::size_t i = 0; i < queue.tasks().size(); ++i) {
                const auto& task = queue.tasks()[i];
                chat::info(std::format("{}: {} [{}], attempt {}, {} ticks. {}", i, task.kind, baritone::taskStatusName(task.status), task.attempts, task.elapsedTicks, task.reason));
            }
            return;
        }
        if (args.size() == 2 && args[0] == "remove") {
            const int index = parseInt(args[1], "index");
            if (index < 0) throw CommandError("Task index must be non-negative");
            queue.removeAt(static_cast<std::size_t>(index)); bot.saveTasks();
            chat::info(std::format("Task {} removed; {} entries remain", index, queue.tasks().size())); return;
        }
        if (args.size() == 1 && args[0] == "resume") { bot.resumeTasks(); chat::info("Task workflow resumed"); return; }
        if (args.size() == 1 && args[0] == "pause") { bot.cancelAll(); chat::info("Task workflow paused and checkpointed"); return; }
        if (args.size() == 1 && args[0] == "clear") { bot.cancelAll(); queue.clear(); bot.saveTasks(); chat::info("Task workflow cleared"); return; }
        if (args.size() == 1 && args[0] == "retry") { queue.retryCurrent(); bot.resumeTasks(); chat::info("Retrying task against the current world"); return; }
        if (args.size() == 4 && args[0] == "configure") {
            int index = parseInt(args[1], "index"), seconds = parseInt(args[2], "timeout seconds"), retries = parseInt(args[3], "retries");
            if (index < 0 || seconds < 1 || retries < 0) throw CommandError("Index/retries must be non-negative and timeout positive");
            queue.configure(static_cast<std::size_t>(index), uint64_t(seconds) * 20, static_cast<unsigned>(retries)); bot.saveTasks(); return;
        }
        if (args.size() >= 2 && args[0] == "add") {
            baritone::Task task; task.kind = args[1]; task.arguments.assign(args.begin() + 2, args.end());
            const auto feet = bot.player().position();
            const baritone::BlockPos base{static_cast<int>(std::floor(feet.x)), static_cast<int>(std::floor(feet.y + .1251)), static_cast<int>(std::floor(feet.z))};
            auto coordinates = [&](std::size_t first) {
                task.arguments[first] = std::to_string(parseCoord(task.arguments[first], base.x, "x"));
                task.arguments[first + 1] = std::to_string(parseCoord(task.arguments[first + 1], base.y, "y"));
                task.arguments[first + 2] = std::to_string(parseCoord(task.arguments[first + 2], base.z, "z"));
            };
            if (task.kind == "goto" && task.arguments.size() == 3) coordinates(0);
            else if (task.kind == "build" && (task.arguments.size() == 1 || task.arguments.size() == 4)) {
                if (task.arguments.size() == 1) {
                    task.arguments.push_back(std::to_string(base.x)); task.arguments.push_back(std::to_string(base.y)); task.arguments.push_back(std::to_string(base.z));
                } else coordinates(1);
            } else if (task.kind == "wait" && task.arguments.size() == 1) {
                int seconds = parseInt(task.arguments[0], "seconds");
                if (seconds < 1 || seconds > 30 * 24 * 60 * 60) throw CommandError("Wait must be 1..2592000 seconds");
                auto ticks = uint64_t(seconds) * 20; task.arguments[0] = std::to_string(ticks); task.timeoutTicks = std::min<uint64_t>(ticks + 1200,uint64_t(30)*24*60*60*20);
            } else if (task.kind == "mine" && task.arguments.size() >= 2 && parseInt(task.arguments[0], "quantity") > 0) {}
            else if (task.kind == "inventory" && task.arguments.size() == 2 && parseInt(task.arguments[1], "quantity") > 0) {}
            else if ((task.kind == "withdraw" || task.kind == "deposit") && task.arguments.size() == 3 && parseInt(task.arguments[2], "quantity") > 0) {
                int have = bot.player().countItem(baritone::BlockFilter::normalize(task.arguments[1]));
                int quantity = parseInt(task.arguments[2], "quantity");
                int64_t target = int64_t(have) + (task.kind == "withdraw" ? quantity : -quantity);
                if (target < 0 || target > 2304) throw CommandError("The requested storage quantity exceeds current inventory or capacity");
                task.arguments.push_back(std::to_string(target));
            }
            else if (task.kind == "verify" && task.arguments.empty()) {}
            else if (task.kind == "produce" && (task.arguments.size() == 3 || task.arguments.size() == 4) && parseInt(task.arguments[2], "output target") > 0) {}
            else if (task.kind == "harvest" && task.arguments.size() == 3) {
                try { (void)baritone::FarmProcess::cropDrop(task.arguments[0]); } catch (const std::exception& error) { throw CommandError(error.what()); }
                if (parseInt(task.arguments[1], "target") < 1 || parseInt(task.arguments[2], "radius") < 1) throw CommandError("Harvest target/radius must be positive");
            }
            else if (task.kind == "gather" && task.arguments.size() == 3) {
                const baritone::BlockFilter filter({task.arguments[0]});
                if (!filter.dropNames().contains(baritone::BlockFilter::normalize(task.arguments[1])) || parseInt(task.arguments[2], "target") < 1)
                    throw CommandError("Gather block must drop the target item");
            }
            else if (task.kind == "smelt" && task.arguments.size() == 4 && parseInt(task.arguments[3], "output target") > 0) {}
            else if (task.kind == "fish" && task.arguments.size() == 3 && parseInt(task.arguments[0], "catch target") > 0) {
                const auto& locations = bot.baritone().storage().locations();
                if ((task.arguments[1] != "-" && !locations.contains(task.arguments[1])) ||
                    (task.arguments[2] != "-" && !locations.contains(task.arguments[2])))
                    throw CommandError("Fish deposit/cook locations must be registered (or -)");
            }
            else if (task.kind == "farm" && task.arguments.size() == 1 && parseInt(task.arguments[0], "radius") >= 0 && parseInt(task.arguments[0], "radius") <= 256) {}
            else if (task.kind == "collect" && task.arguments.size() >= 2 && parseInt(task.arguments[0], "radius") >= 0 && parseInt(task.arguments[0], "radius") <= 256 && parseInt(task.arguments[1], "picked target") > 0) {}
            else throw CommandError("Tasks: goto x y z; build file [x y z]; mine quantity block...; wait seconds; inventory item quantity; verify; produce station item target [supply]; harvest crop target radius; gather block item target; smelt station input output target; fish target deposit|- cook|-; farm radius; collect radius target [items...]");
            queue.bind(bot.identity()); queue.add(std::move(task)); bot.saveTasks();
            chat::info("Task added and checkpointed; #task resume starts the workflow"); return;
        }
        throw CommandError("Usage: #task add|list|resume|pause|retry|clear|configure|remove");
    }});
    manager.add({{"why"}, "why", "Show recent task status and concrete failure reasons", [&bot](const Args& args) {
        if (!args.empty()) throw CommandError("Usage: #why");
        const auto& events = bot.baritone().diagnostics().events();
        if (events.empty()) { chat::info("No task diagnostics recorded in this session"); return; }
        auto begin = events.size() > 8 ? events.size() - 8 : 0;
        for (std::size_t i = begin; i < events.size(); ++i) chat::info("[" + events[i].code + "] " + events[i].message);
    }});
    manager.add({{"protect"}, "protect <add name entry|modify|both | remove name | list>", "Persist protected zones from the newest selection", [&bot](const Args& args) {
        auto world = bot.baritone().world();
        if (!world || !bot.player().valid()) throw CommandError("Enter a world first");
        auto current = world->protection();
        auto next = std::make_shared<baritone::ProtectionPolicy>(current ? *current : baritone::ProtectionPolicy{});
        if (args.size() == 1 && args[0] == "list") {
            chat::info(std::format("{} protected zones in this world/dimension", next->zones().size()));
            for (const auto& zone : next->zones()) chat::info(std::format("{}: {} to {}, mode {}", zone.name, zone.bounds.min(), zone.bounds.max(), int(zone.mode)));
            return;
        }
        if (args.size() == 3 && args[0] == "add") {
            const auto& selections = bot.baritone().selections().all();
            if (selections.empty()) throw CommandError("Make a selection with #sel first");
            const auto mode = args[2] == "entry" ? baritone::ProtectionPolicy::NoEntry : args[2] == "modify" ? baritone::ProtectionPolicy::NoModify : args[2] == "both" ? baritone::ProtectionPolicy::Both : baritone::ProtectionPolicy::Mode(0);
            next->add({args[1], selections.back(), mode});
        } else if (args.size() == 2 && args[0] == "remove") {
            if (!next->remove(args[1])) throw CommandError("Protected zone not found");
        } else throw CommandError("Usage: #protect add <name> <entry|modify|both>, #protect remove <name>, #protect list");
        bot.applyProtection(std::move(next));
        chat::info("Protected zones saved. Bot activity stopped so the next task uses the new policy");
    }});
    manager.add({{"export"}, "export <name.mcstructure>", "Export the newest selection's loaded blocks and supported states", [&bot](const Args& args) {
        if (args.size() != 1) throw CommandError("Usage: #export <name.mcstructure>");
        const auto& selections = bot.baritone().selections().all();
        if (selections.empty()) throw CommandError("Make a selection with #sel first");
        const auto name = std::filesystem::path(args[0]);
        if (name != name.filename() || name.extension() != ".mcstructure") throw CommandError("Choose a filename ending in .mcstructure without directories");
        const auto world = bot.baritone().world();
        if (!world || !bot.player().valid()) throw CommandError("Enter a world first");
        const auto selection = selections.back();
        auto path = paths::dataDir() / "schematics" / name;
        std::filesystem::create_directories(path.parent_path());
        bot.runDiagnosticAsync([world, selection, path] {
            baritone::exportMcStructure(*world, selection, path);
            chat::info("Exported " + path.filename().string() + ". Block entities, entities and secondary fluid layers are not included");
        });
    }});
}
}

#include "core/Bot.h"
#include "baritone/utils/DebugLog.h"

#include <Windows.h>

#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>

#include "baritone/Settings.h"
#include "baritone/utils/RayTrace.h"
#include "baritone/world/BlockStateInterface.h"
#include "command/Commands.h"
#include "core/Chat.h"
#include "core/Notify.h"
#include "core/DevPipe.h"
#include "core/Log.h"
#include "core/Perf.h"
#include "core/Paths.h"
#include "core/Watchdog.h"
#include "hooks/GameHooks.h"
#include "platform/PathRenderer.h"
#include "platform/WorldTracker.h"
#include "sdk/Game.h"


using BInput = baritone::Input;

Bot& Bot::get() {
    static Bot instance;
    return instance;
}

bool Bot::start() {
    baritone_ = std::make_unique<baritone::Baritone>(player_, [](const std::string& msg, bool error) {
        if (error) chat::error(msg);
        else chat::info(msg);
    });
    gather_ = std::make_unique<baritone::GatherProcess>(*baritone_);
    farmLoop_ = std::make_unique<baritone::FarmLoopProcess>(*baritone_);
    fishSession_ = std::make_unique<baritone::FishSessionProcess>(*baritone_);
    penLoop_ = std::make_unique<baritone::PenLoopProcess>(*baritone_);
    baritone::Baritone::setNotifier([](const std::string& msg, bool error) { notify::show("Baritone", msg, error); });
    baritone::debugSink() = [](const std::string& line) { logger::debug("{}", line); };
    player_.setToolPolicy([this](const baritone::HotbarStack& stack) { return !baritone_ || baritone_->maintenance().permits(stack); });
    player_.setActionObserver([this](baritone::BlockPos pos) { recordIntent(pos); });
    int loaded = baritone::loadSettings((paths::dataDir() / "settings.txt").string());
    if (loaded > 0) logger::info("{} settings loaded from settings.txt", loaded);
    const auto recipeFile = paths::dataDir() / "recipes.txt";
    if (std::filesystem::exists(recipeFile)) {
        try { recipeBook_.load(recipeFile); }
        catch (const std::exception& error) { chat::error(std::string("Recipe descriptions were not loaded: ") + error.what()); }
    }
    const auto loadoutFile = paths::dataDir() / "loadouts.txt";
    if (std::filesystem::exists(loadoutFile)) {
        try { baritone_->loadouts().load(loadoutFile); }
        catch (const std::exception& error) { chat::error(std::string("Inventory reserve policy blocked: ") + error.what()); }
    }
    command::registerAll(commands_, *this);
    if (!gamehooks::install()) return false;
    devpipe::start();
    watchdog::start();
    chat::info("Loaded. Type #help for a list of commands.");
    return true;
}

void Bot::stop() {
    gamehooks::uninstallGameModeHooks();
    logger::info("unload stage: game mode vtable hooks restored");
    lookingHud_.shutdown();
    if (gather_) gather_->stop();
    if (farmLoop_) farmLoop_->stop();
    if (fishSession_) fishSession_->stop();
    if (penLoop_) penLoop_->stop();
    {
        std::lock_guard lock(diagnosticMutex_);
        diagnosticsStopped_ = true;
        if (diagnosticJob_.valid()) diagnosticJob_.wait();
    }
    watchdog::stop();
    devpipe::stop();
    logger::info("unload stage: pipe and watchdog stopped");
    notify::shutdown();
    cancelAll();
    logger::info("unload stage: tasks cancelled");
    if(constructionJournal_.valid()) {
        try{constructionJournal_.get();}catch(const std::exception& error){logger::error("Construction checkpoint failed during shutdown: {}",error.what());}
    }
    taskWriter_.wait();
    schematicLoad_.wait();
    updateFocusOverride(false);
    logger::info("unload stage: journals written");
    platform::PathRenderer::get().shutdown();
    if (baritone_) baritone_->shutdown();
    logger::info("unload stage: baritone shut down");
}

int Bot::loadSettings() {
    return baritone::loadSettings((paths::dataDir() / "settings.txt").string());
}

void Bot::saveSettings() {
    if (settingsPerWorld_ && !settingsWorldFile_.empty())
        baritone::saveSettings(settingsWorldFile_.string());
    else
        baritone::saveSettings((paths::dataDir() / "settings.txt").string());
}

bool Bot::enableWorldProfile() {
    prepareTasks();
    const auto file = worldDataPath("settings");
    if (!baritone::saveSettings(file.string())) return false;
    settingsWorldFile_ = file;
    settingsPerWorld_ = true;
    return true;
}

void Bot::disableWorldProfile() {
    std::error_code ec;
    if (!settingsWorldFile_.empty()) std::filesystem::remove(settingsWorldFile_, ec);
    settingsPerWorld_ = false;
    settingsWorldFile_.clear();
    baritone::loadSettings((paths::dataDir() / "settings.txt").string(), true);
}

void Bot::cancelAll() {
    if (!towerExtraThrowaway_.empty()) {
        if (!towerThrowawayBackup_.empty())
            baritone::Settings::get().acceptableThrowawayItems = towerThrowawayBackup_;
        towerThrowawayBackup_.clear();
        towerExtraThrowaway_.clear();
    }
    clearPathPreview();
    setBuildAssistance(false);
    portalJourney_.cancel();
    miningActive_ = miningStarted_ = miningChecking_ = false;
    if (!dispatchingTask_) { tasks_.pause(); saveTasks(); workflow_.pause(); saveWorkflow(); }
    if (!dispatchingTask_ && baritone_) baritone_->survival().setEnabled(false);
    survey_.clear(); surveyReport_ = false;
    quarryActive_ = false;
    quarryChecking_ = false; quarryVerification_.clear();
    quarryUnloading_ = false;
    cancelSchematicLoad();
    stopClickSelection();
    player_.cancelDisconnectRequest();
    walkTicks_ = 0;
    jumpTicks_ = 0;
    testAction_.reset();
    manualLook_.reset();
    if (gather_) gather_->stop();
    if (farmLoop_) farmLoop_->stop();
    if (fishSession_) fishSession_->stop();
    if (penLoop_) penLoop_->stop();
    afkEnabled_ = false;
    biomeSearch_.clear();
    resetAutoFeatures();
    if (baritone_) baritone_->cancelEverything();
    releaseControl();
}

void Bot::releaseControl() {
    look_.clear();
    breakHoldGap_ = 0;
    breakPos_.reset();
    gamehooks::holdBreak(0);
    input_.clear();
    input_.setControlling(false);
    if (player_.valid()) player_.stopBreaking();
    controlling_ = false;
}

namespace {

bool gameWindowInForeground() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

}  // namespace

void Bot::updateFocusOverride(bool botControlling) {
    auto* client = sdk::ClientInstance::get();
    if (!client || !client->minecraftGame()) return;
    bool& grabbed = client->cursorGrabbedFlag();
    bool force = botControlling && baritone::Settings::get().allowUnfocusedMovement && !gameWindowInForeground();
    if (force) {
        if (!savedCursorGrabbed_) savedCursorGrabbed_ = grabbed;
        grabbed = true;
    } else if (savedCursorGrabbed_) {
        // back to the real state; if the window is in front again the game manages it
        if (!gameWindowInForeground()) grabbed = *savedCursorGrabbed_;
        savedCursorGrabbed_.reset();
    }
}

void Bot::startClickSelection() {
    cancelAll();
    clickSelection_.start();
    clickSelectionStartedAt_ = GetTickCount64();
    gamehooks::requestClick(0);
    gamehooks::autoUseWhileTargeting(0);
    chat::info("Click mode: aim with the crosshair. Left click: go there; right click: go above; hold left and aim elsewhere: select a box. Escape cancels.");
}

void Bot::stopClickSelection() {
    clickSelection_.cancel();
    clickCaptureStarted_ = false;
    clickTarget_.reset();
    gamehooks::captureSelectionClicks(false);
}

void Bot::updateClickSelection() {
    if (!clickSelection_.active()) return;
    auto* client = sdk::ClientInstance::get();
    auto world = platform::WorldTracker::get().snapshot();
    if (!client || !player_.valid() || !world ||
        (gameWindowInForeground() && (GetAsyncKeyState(VK_ESCAPE) & 0x8000))) {
        stopClickSelection();
        chat::info("Click mode cancelled");
        return;
    }
    // Wait until the command's chat screen closes. Do not consume clicks on
    // chat, menus or other apps; once active, opening a menu cancels the mode.
    const bool ready = client->cursorGrabbedFlag() && gameWindowInForeground();
    if (!clickCaptureStarted_) {
        if (!ready) {
            if (GetTickCount64() - clickSelectionStartedAt_ > 30000) {
                stopClickSelection();
                chat::info("Click mode cancelled");
            }
            return;
        }
        gamehooks::captureSelectionClicks(true);
        clickCaptureStarted_ = true;
    } else if (!ready) {
        stopClickSelection();
        chat::info("Click mode cancelled");
        return;
    }
    baritone::BlockStateInterface bsi(world);
    auto hit = baritone::rayTrace(bsi, player_.eyePosition(), player_.rotation(), 512);
    clickTarget_ = hit ? std::make_optional(hit->pos) : std::nullopt;
    while (auto event = gamehooks::pollSelectionClick()) {
        auto result = clickSelection_.event(event->button, event->pressed, clickTarget_);
        if (!result) continue;
        stopClickSelection();
        if (result->kind == baritone::ClickSelection::Result::Box) {
            baritone_->selections().clear();
            selectionPos1_.reset();
            baritone_->selections().add({result->first, result->second});
            chat::info(std::format("Selection made: {} to {}. Use #help sel for building commands.", result->first, result->second));
        } else if (result->kind == baritone::ClickSelection::Result::Goal) {
            auto goal = std::make_shared<baritone::GoalBlock>(result->first);
            baritone_->customGoal().setGoalAndPath(goal);
            chat::info("Goal: " + goal->toString());
        } else {
            chat::info("No block selected");
        }
        break;
    }
}

void Bot::walkFor(int ticks, bool sprint, bool sneak, int strafe) {
    walkTicks_ = ticks;
    walkStrafe_ = strafe;
    walkSprint_ = sprint;
    walkSneak_ = sneak;
}

void Bot::loadSchematicAsync(std::string file, baritone::BlockPos origin, bool preview) {
    if (schematicLoad_.running()) throw std::invalid_argument("A schematic is still loading; wait for it to finish or use #stop to discard it");
    if (!player_.valid()) throw std::invalid_argument("Enter a world first");
    cancelAll();
    loadingSchematicName_ = std::filesystem::path(file).filename().string();
    loadingSchematicFile_ = file;
    loadingPlacement_.reset();
    loadingSchematicOrigin_ = origin;
    loadingSchematicPreview_ = preview;
    loadingSchematicGeneration_ = worldGeneration_;
    lastLoadFailure_.clear();
    schematicLoad_.start(std::move(file));
    chat::info("Loading " + loadingSchematicName_ + " in the background. Wait for Loaded before editing or building; #stop discards the result");
}

void Bot::selectPlacement(const std::string& key) {
    prepareTasks();
    if (schematicLoading()) throw std::invalid_argument("Wait for the schematic load to finish");
    auto preset = placements_.entry(key).preset;
    cancelAll();
    if (placements_.select(key, schematics_)) return;
    loadSchematicAsync(preset.file, preset.origin, true);
    loadingPlacement_ = std::move(preset);
}

void Bot::runDiagnosticAsync(std::function<void()> task) {
    std::lock_guard lock(diagnosticMutex_);
    if (diagnosticsStopped_) throw std::invalid_argument("The bot is unloading");
    if (diagnosticJob_.valid() && diagnosticJob_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        throw std::invalid_argument("A diagnostic calculation is already running; wait for its result");
    diagnosticJob_ = std::async(std::launch::async, [task = std::move(task)] {
        try { task(); }
        catch (const std::exception& error) { chat::error(std::string("Diagnostic calculation failed: ") + error.what()); }
    });
}

void Bot::startSchematicSurvey(bool materials, bool full) {
    if (schematicLoading()) throw std::invalid_argument("Wait for the schematic to finish loading");
    if (!player_.valid() || !schematics_.loaded()) throw std::invalid_argument("Enter a world and load a schematic first");
    survey_.start(schematics_.schematic(), schematics_.origin(), schematics_.revision(), full);
    surveyMaterials_ = materials; surveyReport_ = true;
    chat::info(full ? "Counting the whole placement (built or not, loaded or not) in the background across ticks"
                    : "Comparing the placement with loaded blocks in the background across ticks");
}

std::filesystem::path Bot::worldDataPath(const std::string& category, bool perDimension) const {
    if (worldKey_.empty() || !player_.valid()) throw std::invalid_argument("Enter a world first");
    const auto dimension = platform::WorldTracker::get().dimension();
    return paths::dataDir() / category / (perDimension ? std::format("{}_dim{}.txt", worldKey_, dimension) : worldKey_ + ".txt");
}
void Bot::applyProtection(std::shared_ptr<const baritone::ProtectionPolicy> policy) {
    auto world = platform::WorldTracker::get().snapshot();
    if (!world || !player_.valid()) throw std::invalid_argument("Enter a world first");
    policy->save(worldDataPath("protection"));
    cancelAll();
    world->setProtection(std::move(policy));
}

void Bot::pollSchematicLoad() {
    auto result = schematicLoad_.poll();
    if (!result) return;
    if (perf::enabled()) perf::record(perf::Metric::BackgroundLoad, result->milliseconds);
    if (result->cancelled || loadingSchematicGeneration_ != worldGeneration_ || !player_.valid()) return;
    if (!result->error.empty()) {
        lastLoadFailure_ = result->error;
        chat::error(std::format("Could not read {}: {}", loadingSchematicName_, result->error));
        return;
    }
    const auto size = result->schematic->size();
    const auto warnings = result->schematic->warnings();
    try {
        if (loadingSchematicPreview_) {
            baritone::SchematicWorkspace next;
            next.load(loadingSchematicName_, std::move(result->schematic), loadingSchematicOrigin_, loadingSchematicFile_);
            if (loadingPlacement_) loadingPlacement_->apply(next);
            schematics_ = std::move(next);
        }
        else
            baritone_->builder().build(loadingSchematicName_, std::move(result->schematic), loadingSchematicOrigin_, true);
    } catch (const std::exception& error) {
        lastLoadFailure_ = error.what();
        chat::error(std::format("Could not place {}: {}", loadingSchematicName_, error.what()));
        return;
    }
    chat::info(std::format("Loaded {} ({}x{}x{}), origin {}", loadingSchematicName_, size.x, size.y, size.z, loadingSchematicOrigin_));
    for (const auto& warning : warnings) chat::error("Schematic note: " + warning);
    if (loadingSchematicPreview_) {
        chat::info("Preview: cyan = missing, red = wrong block, orange = remove, gray = unloaded. Matching blocks are hidden");
        chat::info("Preview shows up to 512 differences within 16 blocks; the blue outline covers the full placement");
        chat::info("Use #schematic move/rotate/mirror/layer, #schematic materials, then #schematic build");
    }
}

void Bot::bindWorldPlayer(sdk::LocalPlayer* player) {
    if (player == lastPlayer_) return;
    ++worldGeneration_;
    if (player) logger::info("Entered a world (LocalPlayer {})", static_cast<void*>(player));
    else logger::info("Left the world");
    devpipe::setStatus(player ? "connection=Loading world\n" : "connection=Connected; enter a world\n");
    devpipe::setMap({});
    lastPlayer_ = player;
    player_.bind(nullptr, nullptr);  // The old LocalPlayer is gone.
    player_.setLevel(nullptr);
    level_ = nullptr;
    worldName_.clear();
    worldKey_.clear();
    protectionKey_.clear();
    tickTasks_.clear();
    waypoints_.open({});
    selectionPos1_.reset();
    baritone_->selections().clear();
    quarryStorage_.clear();
    baritone_->survival().resetWorld();
    saveHistory();
    baritone_->history().clear();
    historyFile_.clear(); historySavedCount_ = 0;
    schematics_.clear();
    placements_.clear();
    placementsFile_.clear();
    schematicPreview_.reset();
    schematicDimension_.reset();
    platform::PathRenderer::get().clear();
    cancelAll();
    tasks_ = {};
    taskCheckpoint_.clear();
    workflow_ = {};
    workflowFile_.clear();
    portals_ = {};
    portalsFile_.clear();
    baritone_->storage().load({});
    platform::WorldTracker::get().reset();
}

void Bot::onFrame() {
    perf::Scope timing(perf::Metric::BotFrame);
    watchdog::heartbeat();
    auto* client = sdk::ClientInstance::get();
    auto* player = client ? client->localPlayer() : nullptr;
    bindWorldPlayer(player);
    while (auto line = devpipe::poll()) commands_.execute(*line);
    if (auto error = taskWriter_.poll()) chat::error("Task checkpoint error: " + *error);
    pollSchematicLoad();
    pollPathPreview();
    if (player) {
        player_.pumpInventoryUi();
        tickLookingHud();
        updateClickSelection();
        chat::flush();
        updateFocusOverride(input_.controlling());
        if (player_.takeDisconnectRequest()) {
            // Never tear down a world from inside its level tick. This native
            // asynchronous entry point schedules the normal save/leave flow.
            cancelAll();
            logger::info("Disconnecting after arrival");
            client->requestLeaveGameAsync();
        }
    }
}

void Bot::onTick(void* level) {
    perf::Scope timing(perf::Metric::BotTick);
    ++ticks_;
    auto* client = sdk::ClientInstance::get();
    auto* player = client ? client->localPlayer() : nullptr;
    auto* region = client ? client->region() : nullptr;
    bindWorldPlayer(player);
    level_ = level;
    if (!player || !region) {
        player_.bind(nullptr, nullptr);
        return;
    }
    player_.bind(player, region);
    if (player_.inventoryScreenPending()) {
        // Pause movement/clicks while our temporary inventory screen is active.
        releaseControl();
        return;
    }
    look_.tick();  // new random look offsets (Java LookBehavior.onTick IN)
    player_.setLevel(static_cast<sdk::Level*>(level));
    if (worldKey_.empty() && level) {
        auto* nativeLevel = static_cast<sdk::Level*>(level);
        worldName_ = nativeLevel->name();
        if (worldName_.empty()) worldName_ = "world";
        worldKey_ = paths::worldKey(nativeLevel->id());
        if (worldKey_.starts_with("session-"))
            chat::info("This world has no verified local save ID. Its Baritone data is isolated for this visit.");
        auto dir = paths::dataDir() / "waypoints";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        waypoints_.open((dir / (worldKey_ + ".txt")).string());
        logger::info("World '{}': waypoints in {}", worldName_, waypoints_.path());
        platform::WorldTracker::get().setWorld(worldKey_);
    }

    if (!tickTasks_.empty()) {
        auto tasks = std::move(tickTasks_);
        tickTasks_.clear();
        for (auto& task : tasks) task();
    }

    bool dead = player->isDead();
    if (dead && !wasDead_) onDeath(*player);
    if (!dead && wasDead_) onRespawn();
    wasDead_ = dead;
    if (dead) return;  // death screen: nothing to drive
    bool sleeping = player->isSleeping();
    if (sleeping && !wasSleeping_) onSleep(*player);
    wasSleeping_ = sleeping;

    auto& tracker = platform::WorldTracker::get();
    { perf::Scope scanTiming(perf::Metric::WorldScan); tracker.tick(*region, *player); }
    sdk::BlockPos feet = sdk::BlockPos::floor(player->feet());
    { perf::Scope refreshTiming(perf::Metric::LocalRefresh); tracker.refreshAround({feet.x, feet.y, feet.z}, 4); }

    if (schematicDimension_ && *schematicDimension_ != tracker.dimension()) {
        auto continued = portalJourney_;
        const bool expected = continued.active() && continued.transition({worldKey_, tracker.dimension()}, {feet.x, feet.y, feet.z});
        baritone_->survival().resetWorld();
        ++worldGeneration_;
        cancelAll();
        if (expected) { portalJourney_ = std::move(continued); chat::info("Registered portal transition confirmed; continuing the route"); }
        schematics_.clear();
        placements_.clear();
        schematicPreview_.reset();
    }
    schematicDimension_ = tracker.dimension();
    tickHistory();
    const auto protectionFile = worldDataPath("protection");
    if (protectionKey_ != protectionFile.string()) {
        protectionKey_ = protectionFile.string();
        uint64_t legacyHash = 14695981039346656037ull;
        for (unsigned char c : worldName_) { legacyHash ^= c; legacyHash *= 1099511628211ull; }
        const auto legacyProtection = protectionFile.parent_path() / std::format("{:016x}_dim{}.txt", legacyHash, tracker.dimension());
        std::error_code ec;
        if (!std::filesystem::exists(protectionFile, ec) && std::filesystem::exists(legacyProtection, ec)) {
            try {
                if (!baritone::ProtectionPolicy::load(legacyProtection).zones().empty())
                    chat::error("Legacy protections could belong to another save and were left in their original file. Recreate the relevant zones before running automation.");
            } catch (const std::exception&) {
                chat::error("Legacy protections could not be read. Review the original file before running automation.");
            }
        }
        try { tracker.snapshot()->setProtection(std::make_shared<baritone::ProtectionPolicy>(baritone::ProtectionPolicy::load(protectionFile))); }
        catch (const std::exception& error) {
            cancelAll();
            // Fail closed: unreadable configured protections must never silently vanish.
            auto policy = std::make_shared<baritone::ProtectionPolicy>();
            policy->add({"invalid-protection-file", {{INT32_MIN, INT32_MIN, INT32_MIN}, {INT32_MAX, INT32_MAX, INT32_MAX}}, baritone::ProtectionPolicy::Both});
            tracker.snapshot()->setProtection(policy);
            chat::error(std::string("Protected zones could not be loaded; bot actions blocked: ") + error.what());
        }
    }

    if (surveyReport_) {
        if (!schematics_.loaded() || survey_.revision() != schematics_.revision()) {
            survey_.clear(); surveyReport_ = false; gatherAfterSurvey_ = false;
            chat::info("Schematic comparison cancelled because the placement changed");
        } else if (survey_.step(*tracker.snapshot())) {
            surveyReport_ = false;
            const auto& result = survey_.result();
            chat::info(std::format("Verification: {} matching, {} missing, {} wrong, {} extra, {} unknown, {} ignored",
                result.matching, result.missing, result.wrong, result.extra, result.unknown, result.ignored));
            if (surveyMaterials_) {
                auto plan = baritone::planMaterials(result.items, player_, baritone::Settings::get().buildSubstitutes);
                for (const auto& row : plan)
                    chat::info(std::format("{}: need {}, inventory allocated {}, missing {}", row.item, row.required, row.available, row.missing));
                for (const auto& warning : result.warnings) chat::error("Material note: " + warning);
                if (result.unknown && !survey_.full())
                    chat::error("Unloaded positions are excluded from material requirements; load those chunks and verify again (or use #schematic survey full)");
            }
            if (gatherAfterSurvey_) {
                gatherAfterSurvey_ = false;
                std::map<std::string, int> materials;
                for (const auto& [item, count] : result.items)
                    materials[item] = static_cast<int>(std::min<uint64_t>(count, 1000000));
                try {
                    gather_->start(std::move(materials), std::move(gatherPendingChests_), recipeBook_);
                } catch (const std::exception& error) {
                    chat::error(std::string("Gather could not start: ") + error.what());
                }
                gatherPendingChests_.clear();
            }
        }
    }

    if (tickAutoEat()) return;  // eating interrupts other processes for this tick
    tickAutoTotem();
    if (tickAutoEffects()) return;  // drinking interrupts other processes for this tick
    if (tickAutoEquip()) return;    // equipping interrupts other processes for this tick
    if (tickShieldAssist()) return;  // shield raised: other processes wait
    if (tickEmergencyEscape()) return;  // hazard reflex: other processes wait
    tickRules();                        // #rule actions (eat/flee/goto/deposit/stop) fire on edges
    if (tickPearlThrow()) return;       // #pearl sequence: other processes wait
    if (tickRiptideThrow()) return;     // #riptide sequence: other processes wait
    tickWaterClutch();

    if (jumpTicks_ > 0) {
        --jumpTicks_;
        input_.set(Key::Jump, jumpTicks_ > 0);
        input_.setControlling(jumpTicks_ > 0);
        return;
    }

    if (walkTicks_ > 0) {
        --walkTicks_;
        input_.set(Key::MoveForward, walkTicks_ > 0);
        input_.set(Key::Sprint, walkSprint_ && walkTicks_ > 0);
        input_.set(Key::Sneak, walkSneak_ && walkTicks_ > 0);
        input_.set(Key::MoveLeft, walkStrafe_ > 0 && walkTicks_ > 0);
        input_.set(Key::MoveRight, walkStrafe_ < 0 && walkTicks_ > 0);
        input_.setControlling(walkTicks_ > 0);
        if (walkTicks_ == 0) {
            const auto p = player->position();
            chat::info(std::format("Finished walking, position {:.3f} {:.3f} {:.3f}", p.x, p.y, p.z));
        }
        return;
    }

    if (testAction_) {
        runTestAction();
        return;
    }

    if (!clickSelection_.active()) {
        tickPortalJourney();
        tickTasks();
        tickQuarry();
        tickMiningPlan();
        perf::Scope coreTiming(perf::Metric::CoreTick);
        baritone_->tick(tracker.snapshot());
        tickGather();
        if (farmLoop_ && farmLoop_->active()) farmLoop_->tick();
        if (fishSession_ && fishSession_->active()) fishSession_->tick();
        if (penLoop_ && penLoop_->active()) penLoop_->tick();
        tickConstructionJournal();
    }
    if(assistEnabled_ && ticks_%10==0) {
        if(schematicLoading() || !schematics_.loaded() || player_.containerOpen() || player_.inventoryMovePending() || baritone_->control().mostRecentInControl())assistHint_.reset();
        else {
            auto next=baritone::nextBuildHint(schematics_,*tracker.snapshot(),baritone_->playerFeet());
            const bool changed=next && (!assistHint_ || next->position!=assistHint_->position || next->item!=assistHint_->item);
            assistHint_=std::move(next);
            if(changed)for(int slot=0;slot<9;++slot)if(player_.hotbar(slot).name==assistHint_->item && !player_.hotbar(slot).empty()){player_.selectSlot(slot);break;}
        }
    }
    if (ticks_ % 20 == 0) {
        auto* process = baritone_->control().mostRecentInControl();
        std::string status = std::format("connection=Connected\nversion={}\nworld={}\ndimension={}\nposition={}\nactivity={}\nqueue={}\nqueue_progress={}/{}\nallowBreak={}\nallowPlace={}\n",
            BARITONE_BEDROCK_VERSION, worldName_, tracker.dimension(), baritone_->playerFeet(),
            process ? process->displayName() : "Idle", tasks_.running() ? "Running" : "Paused", tasks_.currentIndex(), tasks_.tasks().size(),
            baritone::Settings::get().allowBreak ? "true" : "false", baritone::Settings::get().allowPlace ? "true" : "false");
        status += "world_key=" + worldKey_ + "\n";
        if (tasks_.currentIndex() < tasks_.tasks().size()) {
            const auto& current = tasks_.tasks().at(tasks_.currentIndex());
            std::string text = current.kind;
            for (const auto& argument : current.arguments) text += " " + argument;
            status += "task_text=" + text + "\n";
        }
        // Full queue snapshot for the panel editor: one pipe-safe line per
        // task ("index|status|kind|args...|attempts|reason"), fields escaped
        // so quoted paths survive the status framing.
        if (!tasks_.tasks().empty()) {
            auto escape = [](const std::string& value) {
                std::string out;
                for (char c : value) {
                    if (c == '\\' || c == '|' || c == ';') out.push_back('\\');
                    if (c != '\n' && c != '\r') out.push_back(c);
                }
                return out;
            };
            status += "task_queue=";
            for (std::size_t i = 0; i < tasks_.tasks().size(); ++i) {
                const auto& task = tasks_.tasks()[i];
                if (i) status += ';';
                status += std::to_string(i) + "|" + baritone::taskStatusName(task.status) + "|" + escape(task.kind);
                for (const auto& argument : task.arguments) status += "|" + escape(argument);
                status += "|attempts=" + std::to_string(task.attempts) + "|retries=" + std::to_string(task.retryLimit) +
                          "|timeout=" + std::to_string(task.timeoutTicks / 20) + "|reason=" + escape(task.reason);
            }
            status += "\n";
        }
        if (schematics_.loaded()) status += std::format("schematic={}\norigin={}\n", schematics_.name(), schematics_.origin());
        if(assistEnabled_)status+="build_assistance="+(assistHint_?std::format("{} at {}: {}",assistHint_->item,assistHint_->position,assistHint_->guidance):std::string("No supported missing block nearby"))+"\n";
        if (!workflowFile_.empty()) { auto path = workflowFile_.u8string(); status += "workflow_file=" + std::string(path.begin(), path.end()) + "\n"; }
        status += std::format("status_tick={}\nproduction={}\nloadout={}\nloadout_policy={}\n", ticks_,
            baritone_->production().executing() ? "Running" : "Idle", baritone_->loadouts().active(), baritone_->loadouts().healthy() ? "Ready" : "Blocked");
        if (!baritone_->diagnostics().events().empty()) status += "latest=" + baritone_->diagnostics().events().back().message + "\n";
        {
            const auto& liveSettings = baritone::Settings::get();
            status += std::format(
                "manual_auto_tool={}\nmanual_auto_tool_switch_back={}\nauto_eat={}\nauto_eat_below={}\nfood_level={}\n"
                "auto_water_clutch={}\nwater_clutch_min_fall={}\nwater_clutch_pickup={}\nwater_clutch_pickup_delay={}\n"
                "gather_active={}\n",
                liveSettings.manualAutoTool ? "true" : "false", liveSettings.manualAutoToolSwitchBack ? "true" : "false",
                liveSettings.autoEat ? "true" : "false", liveSettings.autoEatBelow, player_.foodLevel(),
                liveSettings.autoWaterClutch ? "true" : "false", liveSettings.waterClutchMinFall,
                liveSettings.waterClutchPickup ? "true" : "false", liveSettings.waterClutchPickupDelayTicks,
                gatherActive() ? "true" : "false");
            status += std::format("render_entities={}\nstructure_finder={}\nafk={}\n",
                                  liveSettings.renderEntities ? "true" : "false",
                                  liveSettings.structureFinder ? "true" : "false", afkEnabled_ ? "true" : "false");
            if (gather_) status += "gather_status=" + gather_->statusText() + "\n";
            const std::string gatherMaterials = gatherListStatus();
            if (!gatherMaterials.empty()) status += "gather_materials=" + gatherMaterials + "\n";
        }
        devpipe::setStatus(std::move(status));
        if(ticks_%40==0)updateMap();
    }
    const baritone::MovementState& out = baritone_->controls();
    applyOutput(out, !clickSelection_.active() && (out.inputs.any() || out.target.rotation.has_value()));
    tickAfk();

    auto& pathing = baritone_->pathing();
    refreshRenderScans();
    platform::PathRenderer::Frame frame;
    frame.targeted = targetedBoxes_;
    frame.targetedIgnoreDepth = baritone::Settings::get().renderTargetedBlocksIgnoreDepth;
    frame.dangerous = dangerousBoxes_;
    frame.highlighted = highlightBoxes_;
    frame.entities = entityBoxes_;
    frame.spawnable = spawnableBoxes_;
    frame.chunkBorders = baritone::Settings::get().renderChunkBorders;
    if (auto snap = tracker.snapshot()) {
        frame.minY = snap->minY();
        frame.maxY = snap->maxY();
    }
    if(assistHint_)frame.assistedBlock=assistHint_->position;
    frame.path = pathing.currentPathPositions();
    frame.pathPreview = pathPreview_;
    frame.pathPosition = pathing.currentPathPosition();
    frame.next = pathing.nextPathPositions();
    frame.calculating = pathing.calculationInProgress();
    frame.mostRecent = pathing.mostRecentConsidered();
    auto sets = pathing.currentBlockSets();
    frame.toBreak = std::move(sets.toBreak);
    frame.toPlace = std::move(sets.toPlace);
    frame.toWalkInto = std::move(sets.toWalkInto);
    frame.player = player_.position();
    frame.goal = pathing.goal();
    frame.breaking = player_.breakingPos();
    frame.selPos1 = selectionPos1_;
    frame.clickTarget = clickTarget_;
    frame.clickStart = clickSelection_.dragStart();
    frame.selections = selectionBoxes();
    frame.build = baritone_->builder().bounds();
    if (schematics_.loaded() || !placements_.entries().empty()) {
        const bool textured = static_cast<bool>(platform::PathRenderer::get().ghostTextures());
        if (!schematicPreview_ || ticks_ % 10 == 0 || schematicPreviewRevision_ != schematics_.revision() ||
            texturedSchematicPreview_ != textured) {
            perf::Scope previewTiming(perf::Metric::Preview);
            auto cells = placements_.preview(*tracker.snapshot(), {feet.x, feet.y, feet.z}, schematics_, 512, textured);
            if (schematicPreviewRevision_ != schematics_.revision())
                logger::debug("Schematic preview: {} difference boxes, origin {}", cells.size(), schematics_.origin());
            schematicPreview_ = std::make_shared<const decltype(cells)>(std::move(cells));
            schematicPreviewRevision_ = schematics_.revision();
            texturedSchematicPreview_ = textured;
        }
        if (schematics_.loaded() && schematics_.previewEnabled()) frame.schematicBounds = schematics_.bounds();
        frame.schematicPreview = schematicPreview_;
    } else {
        schematicPreview_.reset();
    }
    frame.elytraPath = baritone_->elytra().path();
    frame.elytraAim = baritone_->elytra().aim();
    frame.elytraLanding = baritone_->elytra().landing();
    frame.elytraSimulation = baritone_->elytra().simulation();
    frame.elytraRaytraces = baritone_->elytra().raytraces();
    frame.elytraHitboxSamples = baritone_->elytra().hitboxSamples();
    platform::PathRenderer::get().update(std::move(frame));
}

// Baritone's MemoryBehavior.onPlayerDeath: a "death" waypoint where the player died.
void Bot::onDeath(sdk::LocalPlayer& player) {
    cancelAll();
    sdk::Vec3 f = player.feet();
    baritone::BlockPos pos{static_cast<int>(std::floor(f.x)), static_cast<int>(std::floor(f.y + 0.1251)),
                           static_cast<int>(std::floor(f.z))};
    logger::info("Player died at {}", pos);
    if (!baritone::Settings::get().doDeathWaypoints) return;
    baritone::Waypoint wp;
    wp.tag = "death";
    wp.name = "death";
    wp.pos = pos;
    wp.dimension = platform::WorldTracker::get().dimension();
    wp.createdAt = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    waypoints_.add(wp);
    chat::info(std::format("Died at {} {} {}: 'death' waypoint saved (#wp goto death)", pos.x, pos.y, pos.z));
}

std::vector<std::pair<baritone::BlockPos, baritone::BlockPos>> Bot::selectionBoxes() const {
    std::vector<std::pair<baritone::BlockPos, baritone::BlockPos>> out;
    for (const auto& sel : baritone_->selections().all()) out.emplace_back(sel.pos1, sel.pos2);
    return out;
}

// After a respawn: optionally walk back to the death spot, pick up the
// drops and re-equip the active loadout (see DeathRecoveryProcess).
void Bot::onRespawn() {
    if (!baritone::Settings::get().deathRecovery || !baritone_) return;
    auto wp = waypoints_.find("death");
    if (!wp) return;
    if (wp->dimension != platform::WorldTracker::get().dimension()) return;
    cancelAll();
    chat::info(std::format("Respawned; recovering items at death location ({})", wp->pos));
    baritone_->deathRecovery().start(wp->pos);
}

// Baritone's MemoryBehavior: a "bed" waypoint on the bed the player uses.
void Bot::onSleep(sdk::LocalPlayer& player) {
    if (!baritone::Settings::get().doBedWaypoints) return;
    sdk::Vec3 f = player.feet();
    baritone::BlockPos feet{static_cast<int>(std::floor(f.x)), static_cast<int>(std::floor(f.y)), static_cast<int>(std::floor(f.z))};
    baritone::BlockPos bed = feet;
    if (auto snap = platform::WorldTracker::get().snapshot()) {
        baritone::BlockStateInterface bsi(snap);
        int best = INT32_MAX;
        for (int dx = -2; dx <= 2; ++dx)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dz = -2; dz <= 2; ++dz) {
                    baritone::BlockPos p = feet.offset(dx, dy, dz);
                    if (bsi.props(p.x, p.y, p.z).name != "minecraft:bed") continue;
                    int d = dx * dx + dy * dy + dz * dz;
                    if (d < best) {
                        best = d;
                        bed = p;
                    }
                }
    }
    baritone::Waypoint wp;
    wp.tag = "bed";
    wp.name = "bed";
    wp.pos = bed;
    wp.dimension = platform::WorldTracker::get().dimension();
    wp.createdAt = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    waypoints_.add(wp);
    chat::info(std::format("Bed at {} {} {}: 'bed' waypoint saved", bed.x, bed.y, bed.z));
}

void Bot::startTestAction(TestAction::Kind kind, const baritone::BlockPos& pos) {
    baritone_->cancelEverything();
    testAction_ = TestAction{kind, pos, 0};
}

// #break / #place: one block action through the same helpers the movements use.
void Bot::runTestAction() {
    using namespace baritone;
    TestAction& t = *testAction_;
    auto snapshot = platform::WorldTracker::get().snapshot();
    platform::WorldTracker::get().refreshAround(t.pos, 1);
    CalculationContext calc(snapshot, baritone_->inventory().abilities(), false);
    ExecContext ctx{player_, calc, baritone_->inventory(), {}};
    MovementState state;
    bool done = false;
    if (t.kind == TestAction::Break) {
        if (ctx.canWalkThrough(t.pos)) {
            done = true;
            chat::info(std::format("Block {} broken in {} ticks", t.pos, t.ticks));
        } else {
            movement_helper::switchToBestToolFor(ctx, ctx.props(t.pos));
            if (auto reach = movement_helper::reachable(ctx, t.pos)) {
                state.setTarget({*reach, true});
                if (ctx.isLookingAt(t.pos) || ctx.playerRotations().isReallyCloseTo(*reach)) {
                    state.setInput(Input::ClickLeft, true);
                }
            } else if (t.ticks == 0) {
                chat::error("Block out of reach");
                done = true;
            }
        }
    } else {
        if (!ctx.props(t.pos).replaceable && ctx.props(t.pos).type != BlockType::Air) {
            done = true;
            chat::info(std::format("Block placed at {}: {} ({} ticks)", t.pos, ctx.props(t.pos).name, t.ticks));
        } else {
            auto r = movement_helper::attemptToPlaceABlock(ctx, state, t.pos, false, false);
            if (r == movement_helper::PlaceResult::ReadyToPlace) state.setInput(Input::ClickRight, true);
            if (r == movement_helper::PlaceResult::NoOption && t.ticks == 0) {
                chat::error("Cannot place here (no block available or no visible face)");
                done = true;
            }
        }
    }
    if (++t.ticks > 400 && !done) {
        chat::error("Test abandoned after 400 ticks");
        done = true;
    }
    if (done) {
        testAction_.reset();
        releaseControl();
        return;
    }
    applyOutput(state, true);
}

void Bot::applyOutput(const baritone::MovementState& out, bool active) {
    // A process may request an inventory move during this very tick.
    if (!active || player_.inventoryScreenPending()) {
        if (controlling_) releaseControl();
        return;
    }
    if (player_.containerOpen()) {
        // A screen left open by the player (inventory, chest, crafting, ...)
        // must not stall a movement process forever: Baritone closes it
        // itself, then resumes once the game has popped the scene. Bot-owned
        // transfers/crafts are left alone (inventoryMovePending) — their
        // processes return no movement input while they run.
        if (!player_.inventoryMovePending()) player_.closeOpenContainer();
        if (controlling_) releaseControl();
        return;
    }
    controlling_ = true;
    input_.setControlling(true);
    input_.set(Key::MoveForward, out.input(BInput::MoveForward));
    input_.set(Key::MoveBack, out.input(BInput::MoveBack));
    input_.set(Key::MoveLeft, out.input(BInput::MoveLeft));
    input_.set(Key::MoveRight, out.input(BInput::MoveRight));
    input_.set(Key::Jump, out.input(BInput::Jump));
    input_.set(Key::Sneak, out.input(BInput::Sneak));
    input_.set(Key::Sprint, out.input(BInput::Sprint));
    // Creative flight (a double jump while pillaring or parkouring) breaks the movements:
    // like Baritone, stop flying while the bot walks; here with a double tap on jump.
    // Never during an elytra flight: the double tap would close the elytra.
    if (player_.isFlying() && !player_.isGliding() && !baritone_->elytra().isActive()) {
        int phase = flightStopTicks_++ % 8;
        for (Key k : {Key::MoveForward, Key::MoveBack, Key::MoveLeft, Key::MoveRight, Key::Sprint}) input_.set(k, false);
        input_.set(Key::Jump, phase == 0 || phase == 2);
        if (flightStopTicks_ == 1) logger::info("Creative flight detected: stopping it");
    } else {
        flightStopTicks_ = 0;
    }
    if (out.target.rotation) {
        // forceRotations is Java's "blockInteract" for LookBehavior's mode
        baritone::Rotation wanted{out.target.rotation->yaw, std::clamp(out.target.rotation->pitch, -90.f, 90.f)};
        look_.updateTarget(wanted, out.target.forceRotations, player_.isGliding(), player_.rotation());
    }

    // Clicks act on what the player is looking at, like Baritone's BlockBreakHelper /
    // BlockPlaceHelper (with the rotation applied last frame).
    auto snapshot = platform::WorldTracker::get().snapshot();
    baritone::BlockStateInterface bsi(snapshot);
    auto hit = baritone::rayTrace(bsi, player_.eyePosition(), player_.rotation(), player_.blockReachDistance());
    if (baritone::Settings::get().logMovement) {
        static constexpr const char* names[] = {"F", "B", "L", "R", "CL", "CR", "J", "S", "Sp"};
        std::string inputs;
        for (int i = 0; i < static_cast<int>(BInput::Count); ++i)
            if (out.inputs.test(i)) inputs += std::string(names[i]) + " ";
        auto pos = player_.position();
        auto vel = player_.velocity();
        auto rot = player_.rotation();
        logger::debug("[{}] {} | in: {}| tgt {} | rot {:.1f},{:.1f} pos {:.2f},{:.2f},{:.2f} vel {:.2f},{:.2f},{:.2f} ground {} sneak {} hit {} held {} falling {} breakDelay {}",
                      ticks_, baritone_->pathing().debugState(), inputs,
                      out.target.rotation ? std::format("{:.1f},{:.1f}{}", out.target.rotation->yaw,
                                                        out.target.rotation->pitch, out.target.forceRotations ? "!" : "")
                                          : "-",
                      rot.yaw, rot.pitch, pos.x, pos.y, pos.z, vel.x, vel.y, vel.z, player_.onGround(),
                      player_.isSneaking(), hit ? std::format("{} f{}", hit->pos, static_cast<int>(hit->face)) : "-",
                      player_.hotbar(player_.selectedSlot()).name,
                      [this] {
                          std::string out;
                          for (const auto& p : player_.fallingBlockPositions())
                              out += std::format("{:.2f},{:.2f},{:.2f};", p.x, p.y, p.z);
                          return out.empty() ? std::string("-") : out;
                      }(),
                      breakDelay_);
    }
    if (player_.slotChangePending()) {
        player_.stopBreaking();
        breakHoldGap_ = 0;
        breakPos_.reset();
        return;  // the server doesn't know about the new held item yet
    }
    // Breaking must look like a held mouse button: the game itself breaks
    // the block under the crosshair (crack stages and swing included).
    // Calling the GameMode destroy functions directly every tick broke the
    // block, but the swing animation restarted instead of playing through.
    // So hold the real left button down (renewed each tick) whenever the
    // camera is forced onto the target — the default for block interacts.
    // Ray-tracing the player's rotation made the crosshair hop to a
    // neighbouring block whenever the aim wobbled or lagged a tick, and
    // every hop wiped the block's damage, so trace the steady target
    // rotation the movement asked for, and hold through a tick or two
    // without ClickLeft (aim gate missed) instead of dropping the block.
    // With blockFreeLook (camera stays free) or an unfocused window the
    // crosshair is not ours, so fall back to the direct destroy calls.
    auto breakHit = hit;
    if (out.target.rotation && out.target.forceRotations) {
        baritone::Rotation wanted{out.target.rotation->yaw, std::clamp(out.target.rotation->pitch, -90.f, 90.f)};
        breakHit = baritone::rayTrace(bsi, player_.eyePosition(), wanted, player_.blockReachDistance());
    }
    const baritone::Settings& settings = baritone::Settings::get();
    bool mouseHold = gameWindowInForeground() && !player_.isGliding() && !(settings.freeLook && settings.blockFreeLook);
    if (mouseHold) {
        if (breakPos_) platform::WorldTracker::get().refreshAround(*breakPos_, 0);
        bool latchAlive = false;
        if (breakPos_) {
            const auto& p = bsi.props(breakPos_->x, breakPos_->y, breakPos_->z);
            baritone::Vec3d centre = baritone::blockCenter(bsi, *breakPos_);
            double reach = player_.blockReachDistance() + 1.0;
            latchAlive = p.type != baritone::BlockType::Air && (player_.eyePosition() - centre).lengthSq() <= reach * reach;
        }
        if (out.input(BInput::ClickLeft) && (breakHit || latchAlive)) {
            if (breakHit) breakPos_ = breakHit->pos;
            gamehooks::holdBreak(150);  // renewed every tick while breaking
            breakHoldGap_ = 0;
        } else if (latchAlive && breakHoldGap_ < 3) {
            ++breakHoldGap_;  // finger still held through a brief aim miss
            gamehooks::holdBreak(150);
        } else {
            breakPos_.reset();
            breakHoldGap_ = 0;
            gamehooks::holdBreak(0);
        }
    } else {
        gamehooks::holdBreak(0);
        breakPos_.reset();
        std::optional<baritone::BlockHit> held;
        if (player_.breakingPos() && player_.breakingFace()) {
            const baritone::BlockPos& heldPos = *player_.breakingPos();
            const auto& heldProps = bsi.props(heldPos.x, heldPos.y, heldPos.z);
            baritone::Vec3d centre = baritone::blockCenter(bsi, heldPos);
            double reach = player_.blockReachDistance() + 1.0;
            if (heldProps.type != baritone::BlockType::Air && (player_.eyePosition() - centre).lengthSq() <= reach * reach)
                held = baritone::BlockHit{heldPos, *player_.breakingFace(), centre};
        }
        // Java BlockBreakHelper: after a block that took several ticks, wait blockBreakSpeed ticks
        // (minus the base delay of 1) before hitting the next one
        if (breakDelay_ > 0) {
            --breakDelay_;
        } else if (out.input(BInput::ClickLeft) && (held || breakHit)) {
            const baritone::BlockHit& target = held ? *held : *breakHit;
            if (player_.startOrContinueBreaking(target.pos, target.face)) breakDelay_ = baritone::Settings::get().blockBreakSpeed - 1;
            breakHoldGap_ = 0;
        } else if (held && breakHoldGap_ < 3) {
            ++breakHoldGap_;  // finger still held through a brief aim miss
            if (player_.startOrContinueBreaking(held->pos, held->face)) breakDelay_ = baritone::Settings::get().blockBreakSpeed - 1;
        } else {
            breakHoldGap_ = 0;
            player_.stopBreaking();
        }
    }
    if (rightClickTimer_ > 0) rightClickTimer_--;
    if (out.input(BInput::ClickRight) && !out.input(BInput::ClickLeft) && hit && rightClickTimer_ == 0) {
        player_.useItemOn(hit->pos, hit->face, hit->hit);
        rightClickTimer_ = baritone::Settings::get().rightClickSpeed;
    }
}

void Bot::beforeInputTick(sdk::MoveInputComponent& input) {
    input_.beforeInputTick(input);
}

void Bot::afterInputTick(sdk::MoveInputComponent& input) {
    input_.afterInputTick(input);
}

bool Bot::onChatSend(const std::string& message) {
    return commands_.onChat(message);
}

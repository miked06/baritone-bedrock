#pragma once
#include <atomic>
#include <vector>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "baritone/Baritone.h"
#include "baritone/cache/Waypoints.h"
#include "baritone/pathing/calc/PathPreview.h"
#include "baritone/selection/ClickSelection.h"
#include "baritone/process/GatherProcess.h"
#include "baritone/process/FarmLoopProcess.h"
#include "baritone/process/FishSessionProcess.h"
#include "baritone/process/PenLoopProcess.h"
#include "baritone/schematic/SchematicWorkspace.h"
#include "baritone/schematic/SchematicCatalog.h"
#include "baritone/schematic/QuarryPlan.h"
#include "baritone/schematic/MiningPlan.h"
#include "baritone/schematic/SchematicLoadJob.h"
#include "baritone/schematic/SchematicSurvey.h"
#include "baritone/schematic/BuildAssistance.h"
#include "baritone/task/TaskQueue.h"
#include "baritone/task/Workflow.h"
#include "baritone/task/CheckpointWriter.h"
#include "baritone/world/PortalGraph.h"
#include "baritone/world/PortalJourney.h"
#include "command/CommandManager.h"
#include "core/InputOverride.h"
#include "core/LookBehavior.h"
#include "platform/GamePlayerContext.h"
#include "platform/LookingAtHud.h"
#include "platform/PathRenderer.h"
#include "sdk/Math.h"

namespace sdk {
struct MoveInputComponent;
class LocalPlayer;
}

// Root object of the bot (Baritone's `Baritone` class). Everything that runs on the game
// thread is driven from here.
class Bot {
public:
    static Bot& get();

    // Called from the loader thread.
    bool start();
    void stop();

    // Game thread, from the hooks.
    void onFrame();            // every frame, also in menus and while paused
    void onTick(void* level);  // every client tick (20/s) while in a world and not paused
    void beforeInputTick(sdk::MoveInputComponent& input);
    void afterInputTick(sdk::MoveInputComponent& input);
    bool onChatSend(const std::string& message);  // true when the message was a bot command

    uint64_t ticks() const { return ticks_; }
    void* level() const { return level_; }  // the client Level, from the tick hook

    InputOverride& input() { return input_; }
    command::CommandManager& commands() { return commands_; }
    baritone::Baritone& baritone() { return *baritone_; }
    baritone::PathingBehavior& pathing() { return baritone_->pathing(); }
    baritone::InventoryBehavior& inventory() { return baritone_->inventory(); }
    platform::GamePlayerContext& player() { return player_; }
    // #pearl: starts a throw at a target block; on refusal returns false and sets error.
    bool startPearlThrow(const baritone::BlockPos& target, std::string& error);
    bool pearlBusy() const { return pearlBusy_; }
    // #riptide: launches the player with a riptide trident toward a target block.
    bool startRiptideThrow(const baritone::BlockPos& target, std::string& error);
    bool riptideBusy() const { return riptideBusy_; }
    // #rule: trigger -> action bindings between the automations (per-session).
    struct Rule {
        int triggerKind = 0;  // 1 health<, 2 hunger<, 3 invfull, 4 hostile within, 5 item, 6 noitem
        int triggerValue = 0;
        std::string triggerItem;
        std::string triggerText;
        std::string action;        // eat | flee | stop | goto | deposit
        std::string actionItem;    // deposit: item to deposit
        std::string actionLocation;  // deposit: registered storage location
        int actionCount = 0;       // deposit: amount
        baritone::BlockPos actionPos{};  // goto target
        bool wasTriggered = false;
        uint64_t lastFireTick = 0;
    };
    void addRule(Rule rule);
    bool removeRule(std::size_t index);
    void clearRules();
    const std::vector<Rule>& rules() const { return rules_; }
    bool rulesEnabled() const { return rulesEnabled_; }
    void setRulesEnabled(bool enabled) { rulesEnabled_ = enabled; }
    baritone::WaypointStore& waypoints() { return waypoints_; }
    baritone::SchematicWorkspace& schematics() { return schematics_; }
    baritone::SchematicCatalog& placements() { return placements_; }
    void selectPlacement(const std::string& key);
    void startQuarry(baritone::Selection area, bool lighting, bool excavate);
    void startMiningPlan(baritone::Selection area, std::string method, std::string objective, bool execute);
    const baritone::QuarryPreflight& quarry() const { return quarry_; }
    void setQuarryStorage(std::string name) { quarryStorage_ = std::move(name); }
    bool schematicLoading() const { return schematicLoad_.running(); }
    void loadSchematicAsync(std::string file, baritone::BlockPos origin, bool preview);
    void cancelSchematicLoad() { schematicLoad_.cancel(); }
    void runDiagnosticAsync(std::function<void()> task);
    void startPathPreview(baritone::BlockPos start, baritone::GoalPtr goal);
    void clearPathPreview();
    void startSchematicSurvey(bool materials, bool full = false);
    const baritone::SchematicSurvey& schematicSurvey() const { return survey_; }
    void setBuildAssistance(bool enabled) { assistEnabled_=enabled; assistHint_.reset(); }
    bool buildAssistanceEnabled() const { return assistEnabled_; }
    const auto& buildHint() const { return assistHint_; }
    const std::string& worldName() const { return worldName_; }
    std::filesystem::path worldDataPath(const std::string& category, bool perDimension = true) const;
    baritone::PortalGraph& portals() { return portals_; }
    void startPortalJourney(const std::string& destination);
    void applyProtection(std::shared_ptr<const baritone::ProtectionPolicy> policy);
    baritone::TaskQueue& tasks() { return tasks_; }
    baritone::Workflow& workflow() { return workflow_; }
    void saveWorkflow();
    void resumeWorkflow();
    bool workflowHealthy() const { return workflowHealthy_; }
    void replaceWorkflow(baritone::Workflow flow) { workflow_ = std::move(flow); workflowHealthy_ = true; saveWorkflow(); }
    baritone::WorldIdentity identity() const;
    void saveTasks();
    void saveHistory();
    void resumeTasks();
    void prepareTasks();
    baritone::RecipeBook& recipeBook() { return recipeBook_; }

    // #gather: starts collecting schematic materials (full list, or the survey's
    // remaining list when remaining=true, which starts once the survey finishes).
    void startGather(bool remaining, std::vector<std::string> chests);
    baritone::GatherProcess& gatherProcess() { return *gather_; }
    bool gatherActive() const { return gather_ && gather_->active(); }
    baritone::FarmLoopProcess& farmLoopProcess() { return *farmLoop_; }
    bool farmLoopActive() const { return farmLoop_ && farmLoop_->active(); }
    baritone::FishSessionProcess& fishSessionProcess() { return *fishSession_; }
    bool fishSessionActive() const { return fishSession_ && fishSession_->active(); }
    baritone::PenLoopProcess& penLoopProcess() { return *penLoop_; }
    bool penLoopActive() const { return penLoop_ && penLoop_->active(); }
    // What #autodiag prints about the manual automation features.
    std::string autoDiagText();
    std::string gatherListStatus();
    // #afk: periodic jump pulse so the player is not kicked for idling.
    void setAfk(bool enabled) { afkEnabled_ = enabled; nextAfkJumpTick_ = 0; }
    bool afkEnabled() const { return afkEnabled_; }
    // #findbiome: announce (once) when the heuristic matches nearby.
    void setBiomeSearch(std::string biome) { biomeSearch_ = std::move(biome); }
    const std::string& biomeSearch() const { return biomeSearch_; }

    // #sel pos1 waiting for its pos2 (the selections themselves are in baritone().selections()).
    std::optional<baritone::BlockPos>& selectionPos1() { return selectionPos1_; }
    void saveSettings();
    int loadSettings();
    // Per-world settings profile (#worldprofile): when enabled for the
    // current world, the world-specific settings file takes precedence on
    // world entry and saveSettings() writes there instead of the global file.
    bool enableWorldProfile();
    void disableWorldProfile();
    bool worldProfileActive() const { return settingsPerWorld_; }
    std::string worldProfilePath() const { return settingsWorldFile_.string(); }
    // While a #tower <block> runs, acceptableThrowawayItems is replaced by
    // that single block (the original list is backed up here and restored
    // by cancelAll()) so the pillar movement places the chosen block.
    std::string& towerExtraThrowaway() { return towerExtraThrowaway_; }
    std::vector<std::string>& towerThrowawayBackup() { return towerThrowawayBackup_; }

    void requestUnload() { unloadRequested_ = true; }
    bool unloadRequested() const { return unloadRequested_; }

    // Rotations (pitch, yaw) to apply this frame, if the bot controls them: the player's
    // (what the server sees) and, in LookBehavior's CLIENT mode, the camera's.
    struct LookTarget {
        sdk::Vec2 player;
        std::optional<sdk::Vec2> camera;
    };
    std::optional<LookTarget> rotationTarget() const {
        if (const auto& a = look_.applied()) {
            LookTarget t{sdk::Vec2{a->player.pitch, a->player.yaw}, std::nullopt};
            if (a->camera) t.camera = sdk::Vec2{a->camera->pitch, a->camera->yaw};
            return t;
        }
        if (manualLook_) return LookTarget{*manualLook_, std::nullopt};
        return std::nullopt;
    }

    // Debug helpers
    void walkFor(int ticks, bool sprint, bool sneak = false, int strafe = 0);
    void jumpFor(int ticks) { cancelAll(); jumpTicks_ = ticks; }
    void lookAt(float yaw, float pitch) { manualLook_ = sdk::Vec2{pitch, yaw}; }
    void cancelAll();
    void startClickSelection();
    void stopClickSelection();

    struct TestAction {
        enum Kind { Break, Place } kind;
        baritone::BlockPos pos;
        int ticks = 0;
    };
    void startTestAction(TestAction::Kind kind, const baritone::BlockPos& pos);

    // Runs `fn` at the start of the next client tick. Commands run during a frame, where the
    // game's item registry is not reachable: anything touching item stacks must wait for the tick.
    void runInTick(std::function<void()> fn) { tickTasks_.push_back(std::move(fn)); }

private:
    void bindWorldPlayer(sdk::LocalPlayer* player);
    void applyOutput(const baritone::MovementState& out, bool active);
    void onDeath(sdk::LocalPlayer& player);
    void onRespawn();
    std::vector<std::pair<baritone::BlockPos, baritone::BlockPos>> selectionBoxes() const;
    bool wasDead_ = false;
    bool wasSleeping_ = false;
    void onSleep(sdk::LocalPlayer& player);
    // The game ignores movement keys while its cursor is not grabbed (window in the
    // background). While the bot drives, pretend it is grabbed.
    void updateFocusOverride(bool botControlling);
    std::optional<bool> savedCursorGrabbed_;
    void runTestAction();
    void releaseControl();
    void updateClickSelection();
    baritone::ClickSelection clickSelection_;
    baritone::SchematicWorkspace schematics_;
    baritone::SchematicCatalog placements_;
    std::filesystem::path placementsFile_;
    baritone::PortalGraph portals_;
    baritone::PortalJourney portalJourney_;
    void tickPortalJourney();
    std::filesystem::path portalsFile_;
    baritone::QuarryPreflight quarry_;
    baritone::SchematicSurvey quarryVerification_;
    bool quarryChecking_ = false;
    bool quarryActive_ = false, quarryExcavate_ = false, quarryLayerStarted_ = false;
    bool quarryUnloading_ = false;
    int quarryLayer_ = 0;
    uint64_t quarryDiagnosticStart_ = 0;
    std::string quarryStorage_;
    void tickQuarry();
    void tickMiningPlan();
    // Manual-play automation (autoEat, autoWaterClutch, lookingAtHud, render scans).
    bool tickAutoEat();          // true when eating consumed this tick
    bool beginAutoEat(bool forced);  // start an eat cycle now (forced ignores the autoEat setting)
    void tickRules();            // #rule trigger evaluation (edge-fired actions)
    void tickAutoTotem();
    bool tickAutoEffects();         // true when drinking consumed this tick
    bool tickAutoEquip();           // true while an equip sequence owns the tick
    bool tickShieldAssist();        // true while the shield is raised
    bool tickEmergencyEscape();     // true while a hazard reflex owns the tick
    bool tickPearlThrow();          // true while a #pearl throw sequence owns the tick
    bool tickRiptideThrow();        // true while a #riptide sequence owns the tick
    void tickWaterClutch();
    void resetClutch(bool restoreSlot);
    void tickLookingHud();
    void tickAfk();
    void refreshRenderScans();
    void resetAutoFeatures();
    double clutchFallDistance() const;
    void tickGather();
    std::unique_ptr<baritone::GatherProcess> gather_;
    std::unique_ptr<baritone::FarmLoopProcess> farmLoop_;
    std::unique_ptr<baritone::FishSessionProcess> fishSession_;
    std::unique_ptr<baritone::PenLoopProcess> penLoop_;
    bool gatherAfterSurvey_ = false;
    std::vector<std::string> gatherPendingChests_;
    uint64_t totemCooldownUntil_ = 0;
    // autoEffects state
    bool effectBusy_ = false;
    bool effectMilk_ = false;
    int effectPrevSlot_ = -1;
    int effectSlot_ = -1;
    int effectCountBefore_ = 0;
    uint64_t effectStartedTick_ = 0;
    uint64_t effectCooldownUntil_ = 0;
    std::string effectName_;      // effect being applied (readable name), empty for milk
    std::string effectItemName_;  // item being consumed (for count tracking)
    // autoEquip state
    bool equipBusy_ = false;
    int equipPhase_ = 0;  // 0 = swap from main inventory, 1 = held in hand, 2 = clicked, confirming
    int equipArmorSlot_ = -1;
    int equipHandSlot_ = -1;
    int equipPrevSlot_ = -1;
    bool equipClicked_ = false;
    std::string equipItemName_;
    std::string equipWornBefore_;
    uint64_t equipStartedTick_ = 0;
    uint64_t equipCooldownUntil_ = 0;
    // shieldAssist state
    bool shieldBlocking_ = false;
    bool shieldOffhand_ = false;
    bool shieldOverride_ = false;  // the user changed slot mid-block: stay lowered until the threat clears
    int shieldSlot_ = -1;
    int shieldPrevSlot_ = -1;
    int shieldNoThreatTicks_ = 0;
    std::string shieldThreat_;
    std::unordered_map<uint64_t, baritone::Vec3d> shieldPrevPos_;
    // emergencyEscape state (1 lava, 2 drowning, 3 cobweb/powder snow, 4 void fall)
    int escapeKind_ = 0;
    int escapePrevSlot_ = -1;
    int escapeSlot_ = -1;
    int submergedTicks_ = 0;
    int escapeSurfaceTicks_ = 0;
    uint64_t escapeStartedTick_ = 0;
    uint64_t escapeCooldownUntil_ = 0;
    std::string escapeHazard_;
    // #pearl throw state (0 prepare, 1 aiming, 2 thrown, waiting for the teleport)
    bool pearlBusy_ = false;
    int pearlPhase_ = 0;
    baritone::BlockPos pearlTarget_{};
    int pearlPrevSlot_ = -1;
    int pearlSlot_ = -1;
    uint64_t pearlStartedTick_ = 0;
    baritone::Vec3d pearlThrowPos_{};
    baritone::Rotation pearlWanted_{};
    // #riptide state (0 prepare, 1 aiming, 2 launched, waiting for the landing)
    bool riptideBusy_ = false;
    int riptidePhase_ = 0;
    baritone::BlockPos riptideTarget_{};
    int riptidePrevSlot_ = -1;
    int riptideSlot_ = -1;
    uint64_t riptideStartedTick_ = 0;
    uint64_t riptideChargeTick_ = 0;
    baritone::Vec3d riptideThrowPos_{};
    // #rule state
    std::vector<Rule> rules_;
    bool rulesEnabled_ = true;
    // autoEat state
    bool eating_ = false;
    bool eatForced_ = false;
    int eatPrevSlot_ = -1;
    int eatSlot_ = -1;
    uint64_t eatStartedTick_ = 0;
    // water clutch state
    enum class ClutchPhase { Idle, Falling, Placed };
    ClutchPhase clutchPhase_ = ClutchPhase::Idle;
    double clutchPeakY_ = 0;
    int clutchPrevSlot_ = -1;
    int clutchBucketSlot_ = -1;
    uint64_t clutchLandTick_ = 0;
    bool clutchLookDown_ = false;
    // lookingAtHud overlay
    platform::LookingAtHud lookingHud_;
    // cached render scans (dangerous / highlighted / targeted blocks)
    std::vector<platform::PathRenderer::Frame::ColoredBox> dangerousBoxes_, highlightBoxes_;
    std::vector<platform::PathRenderer::Frame::EntityBox> entityBoxes_;
    std::vector<platform::PathRenderer::Frame::ColoredBox> spawnableBoxes_;
    std::vector<baritone::BlockPos> targetedBoxes_;
    uint64_t lastScanTick_ = 0;
    uint64_t lastStructureScanTick_ = 0;
    uint64_t lastSpawnScanTick_ = 0;
    bool afkEnabled_ = false;
    uint64_t nextAfkJumpTick_ = 0;
    std::string biomeSearch_;
    std::unordered_set<std::string> announcedStructures_;
    int fpsValue_ = 0;
    uint64_t gatherListRevision_ = UINT64_MAX;
    std::vector<std::pair<std::string, int>> gatherListCache_;
    void tickHistory();
    void tickConstructionJournal();
    void pollPathPreview();
    std::future<baritone::PathPreview> pathPreviewJob_;
    std::shared_ptr<const baritone::PathPreview> pathPreview_;
    bool pathPreviewWanted_ = false;
    void updateMap();
    std::future<void> constructionJournal_;
    uint64_t constructionSavedSession_ = 0;
    int constructionSavedPhase_ = -1;
    uint64_t constructionObservedSession_ = 0;
    baritone::WorldIdentity constructionIdentity_;
    void recordIntent(baritone::BlockPos position);
    std::shared_ptr<baritone::MiningPlan> miningPlan_;
    bool miningActive_ = false, miningExecute_ = false, miningStarted_ = false, miningChecking_ = false;
    uint64_t miningDiagnostic_ = 0;
    baritone::SchematicSurvey miningVerification_;
    std::optional<baritone::PlacementPreset> loadingPlacement_;
    std::string loadingSchematicFile_;
    baritone::SchematicLoadJob schematicLoad_;
    baritone::SchematicSurvey survey_;
    bool assistEnabled_ = false;
    std::optional<baritone::BuildHint> assistHint_;
    bool surveyMaterials_ = false, surveyReport_ = false;
    std::string protectionKey_;
    baritone::TaskQueue tasks_;
    baritone::Workflow workflow_;
    std::filesystem::path workflowFile_;
    bool workflowHealthy_ = true;
    void tickWorkflow();
    baritone::RecipeBook recipeBook_ = baritone::RecipeBook::vanillaBasics();
    baritone::CheckpointWriter taskWriter_;
    std::filesystem::path taskCheckpoint_, historyFile_;
    std::size_t historySavedCount_ = 0;
    std::filesystem::path settingsWorldFile_;
    bool settingsPerWorld_ = false;
    std::string towerExtraThrowaway_;
    std::vector<std::string> towerThrowawayBackup_;
    bool dispatchingTask_ = false;
    uint64_t autoResumeAtTick_ = 0;
    uint64_t taskDiagnosticStart_ = 0;
    bool taskBuildStarted_ = false;
    uint64_t taskPlacementRevision_ = 0;
    baritone::GoalPtr taskGoal_;
    std::string lastLoadFailure_;
    void tickTasks();
    baritone::TaskOutcome startTask(const baritone::Task& task);
    baritone::TaskOutcome pollTask(const baritone::Task& task);
    std::mutex diagnosticMutex_;
    std::future<void> diagnosticJob_;
    bool diagnosticsStopped_ = false;
    std::string loadingSchematicName_;
    baritone::BlockPos loadingSchematicOrigin_;
    bool loadingSchematicPreview_ = true;
    uint64_t worldGeneration_ = 0, loadingSchematicGeneration_ = 0;
    void pollSchematicLoad();
    std::shared_ptr<const std::vector<baritone::SchematicWorkspace::PreviewCell>> schematicPreview_;
    bool texturedSchematicPreview_ = false;
    uint64_t schematicPreviewRevision_ = 0;
    std::optional<int> schematicDimension_;
    std::optional<baritone::BlockPos> clickTarget_;
    uint64_t clickSelectionStartedAt_ = 0;
    bool clickCaptureStarted_ = false;
    std::optional<TestAction> testAction_;
    std::vector<std::function<void()>> tickTasks_;

    InputOverride input_;
    command::CommandManager commands_;
    std::atomic<bool> unloadRequested_{false};

    platform::GamePlayerContext player_;
    std::unique_ptr<baritone::Baritone> baritone_;
    baritone::WaypointStore waypoints_;
    std::string worldName_;
    std::string worldKey_;
    std::optional<baritone::BlockPos> selectionPos1_;
    bool controlling_ = false;
    int rightClickTimer_ = 0;
    int breakDelay_ = 0;  // blockBreakSpeed
    int breakHoldGap_ = 0;  // consecutive ticks without ClickLeft while a break is held
    std::optional<baritone::BlockPos> breakPos_;  // block held by the mouse-hold break
    int flightStopTicks_ = 0;

    void* lastPlayer_ = nullptr;
    void* level_ = nullptr;
    uint64_t ticks_ = 0;

    int walkTicks_ = 0;
    int jumpTicks_ = 0;
    bool walkSprint_ = false, walkSneak_ = false;
    int walkStrafe_ = 0;  // +1 left, -1 right
    std::optional<sdk::Vec2> manualLook_;
    LookBehavior look_;
};

#pragma once
#include <mutex>
#include <optional>
#include <vector>
#include <future>
#include <memory>
#include <atomic>

#include "baritone/Settings.h"
#include "baritone/pathing/goals/Goal.h"
#include "baritone/pathing/calc/PathPreview.h"
#include "baritone/cache/CachedMesh.h"
#include "baritone/elytra/ElytraPhysics.h"
#include "baritone/schematic/SchematicWorkspace.h"

namespace sdk {
class LevelRenderer;
class ScreenContext;
}  // namespace sdk

namespace platform {

struct GhostTexturePack;

// Draws the paths, goals and the block being broken in the world (Baritone's
// PathRenderer). update() on the game thread, render() from the render hook.
class PathRenderer {
public:
    static PathRenderer& get();

    struct Frame {
        std::optional<baritone::BlockPos> clickTarget, clickStart;
        // A block outline with its own color (dangerous blocks, #highlight).
        struct ColoredBox {
            baritone::BlockPos pos;
            baritone::Color color;
        };
        std::vector<baritone::BlockPos> targeted;    // renderTargetedBlocks, closest first
        bool targetedIgnoreDepth = true;
        std::vector<ColoredBox> dangerous;           // renderDangerousBlocks
        std::vector<ColoredBox> highlighted;         // #highlight
        struct EntityBox {
            baritone::Vec3d min, max;
            baritone::Color color;
        };
        std::vector<EntityBox> entities;             // renderEntities
        std::vector<ColoredBox> spawnable;           // renderSpawnableBlocks
        bool chunkBorders = false;                   // renderChunkBorders
        int minY = -64, maxY = 320;
        std::optional<baritone::BlockPos> assistedBlock;
        std::optional<std::pair<baritone::BlockPos, baritone::BlockPos>> schematicBounds;
        std::shared_ptr<const std::vector<baritone::SchematicWorkspace::PreviewCell>> schematicPreview;
        std::vector<baritone::BlockPos> path, next, calculating;
        std::shared_ptr<const baritone::PathPreview> pathPreview;
        std::size_t pathPosition = 0;                        // drawn from 3 movements before it
        std::vector<baritone::BlockPos> mostRecent;           // colorMostRecentConsidered
        std::vector<baritone::BlockPos> toBreak, toPlace, toWalkInto;
        std::optional<baritone::Vec3d> player;                // GoalYLevel box center
        baritone::GoalPtr goal;
        std::optional<baritone::BlockPos> breaking;
        std::optional<baritone::BlockPos> selPos1;                                  // #sel pos1 waiting for pos2
        std::vector<std::pair<baritone::BlockPos, baritone::BlockPos>> selections;  // pos1, pos2
        std::optional<std::pair<baritone::BlockPos, baritone::BlockPos>> build;  // schematic being built
        std::vector<baritone::BlockPos> elytraPath;
        std::optional<baritone::Vec3d> elytraAim;         // point the elytra steers to
        std::optional<baritone::BlockPos> elytraLanding;
        std::vector<baritone::Vec3d> elytraSimulation;    // elytraRenderSimulation
        std::vector<baritone::elytra::DebugRay> elytraRaytraces;
        std::vector<baritone::elytra::CollisionSample> elytraHitboxSamples;
        std::shared_ptr<const std::vector<baritone::CachedFace>> cachedMesh;
    };

    void update(Frame frame);
    void clear() { update({}); }
    void shutdown();  // join geometry work before the DLL is unmapped
    void render(sdk::LevelRenderer* renderer, sdk::ScreenContext* screen);
    std::shared_ptr<const GhostTexturePack> ghostTextures();
    uint64_t ghostPackGeneration();
    bool finishGhostPackLoad(uint64_t request, std::shared_ptr<const GhostTexturePack> pack);
    void clearGhostTextures();

private:
    std::mutex mutex_;
    std::mutex updateMutex_;
    std::atomic<bool> stopping_{false};
    Frame frame_;
    std::shared_ptr<const GhostTexturePack> ghostTextures_;
    uint64_t ghostPackGeneration_ = 0;
    uint64_t meshTicks_ = 0, meshStarted_ = 0;
    std::shared_ptr<baritone::CachedWorld> meshSource_, buildingSource_;
    std::shared_ptr<const std::vector<baritone::CachedFace>> cachedMesh_;
    std::future<std::vector<baritone::CachedFace>> meshFuture_;
};

}  // namespace platform

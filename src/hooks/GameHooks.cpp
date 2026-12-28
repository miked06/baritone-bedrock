#include "hooks/GameHooks.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <format>
#include <string>
#include <mutex>
#include <deque>

#include "baritone/Settings.h"
#include "baritone/world/BlockStateInterface.h"
#include "core/Bot.h"
#include "core/GameVersion.h"
#include "core/Log.h"
#include "core/Perf.h"
#include "core/Safe.h"
#include "memory/Hooks.h"
#include "memory/Signatures.h"
#include "platform/PathRenderer.h"
#include "platform/WorldTracker.h"
#include "sdk/Game.h"
#include "sdk/Recipes.h"
#include "sdk/Render.h"

namespace gamehooks {
namespace {

DWORD g_updateThread = 0;  // the thread running MinecraftGame::_update (logged with the mouse thread)
std::atomic<uint64_t> g_holdUseUntil{0};
std::atomic<uint64_t> g_holdBreakUntil{0};

// manualAutoTool vtable detours, defined further below.
void ensureGameModeHooks();
void tickManualToolRestore();

// ---- MultiPlayerLevel::_subTick: one call per client tick (20/s) while in a world ----
using SubTickFn = void(__fastcall*)(void* level);
SubTickFn g_subTick = nullptr;

void __fastcall subTick(void* level) {
    hooks::Guard guard;
    if (hooks::stopping()) { g_subTick(level); return; }
    sdk::g_tickLevel = static_cast<sdk::Level*>(level);
    safe::run("tick", [level] { Bot::get().onTick(level); });
    safe::run("manual tool restore", [] { tickManualToolRestore(); });
    g_subTick(level);
}

// ---- MinecraftGame::_update: every frame, even in menus or paused ----
using UpdateFn = void(__fastcall*)(void* game);
UpdateFn g_update = nullptr;

void __fastcall update(void* game) {
    hooks::Guard guard;
    if (hooks::stopping()) { g_update(game); return; }
    perf::markFrame();
    perf::Scope timing(perf::Metric::GameUpdate);
    g_updateThread = GetCurrentThreadId();
    g_update(game);
    safe::run("game mode hooks", [] { ensureGameModeHooks(); });
    safe::run("frame", [] { Bot::get().onFrame(); });
}

// ---- LevelRenderer::renderLevel: draw paths and goals over the world ----
using RenderLevelFn = void(__fastcall*)(sdk::LevelRenderer* renderer, sdk::ScreenContext* screen, void* unk);
RenderLevelFn g_renderLevel = nullptr;

void __fastcall renderLevel(sdk::LevelRenderer* renderer, sdk::ScreenContext* screen, void* unk) {
    hooks::Guard guard;
    if (hooks::stopping()) { g_renderLevel(renderer, screen, unk); return; }
    g_renderLevel(renderer, screen, unk);
    safe::run("render", [&] { platform::PathRenderer::get().render(renderer, screen); });
}

// ---- UpdatePlayerFromCameraSystemUtil::_updatePlayer: camera -> player rotation ----
// While the bot looks somewhere, the player is rotated without touching the camera
// (Baritone's freeLook): swap the camera quaternion for the call, then restore it.
using UpdatePlayerFn = void(__fastcall*)(sdk::CameraComponent* camera, void* a, void* b);
UpdatePlayerFn g_updatePlayer = nullptr;

void __fastcall updatePlayer(sdk::CameraComponent* camera, void* a, void* b) {
    hooks::Guard guard;
    if (hooks::stopping()) { g_updatePlayer(camera, a, b); return; }
    std::optional<Bot::LookTarget> target;
    safe::run("look", [&] { target = Bot::get().rotationTarget(); });
    if (!target) {
        g_updatePlayer(camera, a, b);
        return;
    }
    sdk::Vec4 saved = camera->lookAngles;
    camera->lookAngles = sdk::rotationToQuaternion(target->player.x, target->player.y);
    g_updatePlayer(camera, a, b);
    // SERVER mode: give the camera back; CLIENT mode: the camera turns too (possibly smoothed)
    camera->lookAngles = target->camera ? sdk::rotationToQuaternion(target->camera->x, target->camera->y) : saved;
}

// ---- ClientInputUpdateSystemInternal::tickUpdateClientInput ----
// The real signature has many arguments; forwarding 18 integer slots covers all of them.
using InputTickFn = void(__fastcall*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                      uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                                      uintptr_t, uintptr_t, uintptr_t, uintptr_t);
InputTickFn g_inputTick = nullptr;

sdk::MoveInputComponent* localMoveInput() {
    auto* client = sdk::ClientInstance::get();
    auto* player = client ? client->localPlayer() : nullptr;
    return player ? player->moveInput() : nullptr;
}

void __fastcall inputTick(uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4, uintptr_t a5, uintptr_t a6,
                          uintptr_t a7, uintptr_t a8, uintptr_t a9, uintptr_t a10, uintptr_t a11, uintptr_t a12,
                          uintptr_t a13, uintptr_t a14, uintptr_t a15, uintptr_t a16, uintptr_t a17, uintptr_t a18) {
    hooks::Guard guard;
    if (hooks::stopping()) {
        g_inputTick(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18);
        return;
    }
    sdk::MoveInputComponent* input = nullptr;
    safe::run("input (before)", [&] {
        input = localMoveInput();
        if (input) Bot::get().beforeInputTick(*input);
    });
    g_inputTick(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16, a17, a18);
    if (input) safe::run("input (after)", [&] { Bot::get().afterInputTick(*input); });
}

// ---- ClientInstanceScreenModel::sendChatMessage: returns false to drop the message ----
using SendChatFn = bool(__fastcall*)(void* model, std::string& message);
SendChatFn g_sendChat = nullptr;

bool __fastcall sendChat(void* model, std::string& message) {
    hooks::Guard guard;
    if (hooks::stopping()) return g_sendChat(model, message);
    // every message goes through the bot: the prefix setting, chatControl (Java
    // ExampleBaritoneControl); a message it used is not sent
    bool used = false;
    safe::run("command", [&] { used = Bot::get().onChatSend(message); });
    if (used) return false;
    return g_sendChat(model, message);
}

// ---- ItemStackNetManagerClient::handleItemStackResponse: the server's answers to inventory
// requests (logged: the server refuses a request silently otherwise) ----
using HandleResponseFn = void(__fastcall*)(void* manager, const void* responses);
HandleResponseFn g_handleResponse = nullptr;
using AddActionFn = void(__fastcall*)(void*,void**);
AddActionFn g_addAction = nullptr;
void __fastcall addAction(void* manager,void** owned) {
    hooks::Guard guard;
    if (hooks::stopping()) { g_addAction(manager, owned); return; }
    safe::run("craft request capture",[&] { if (owned && *owned) sdk::captureRecipeAction(manager,*owned); });
    g_addAction(manager,owned);
}

void __fastcall handleResponse(void* manager, const void* responses) {
    hooks::Guard guard;
    if (hooks::stopping()) { g_handleResponse(manager, responses); return; }
    safe::run("item response", [&] {
        // std::vector<ItemStackResponseInfo>, 0x30 bytes each: result, request id at +0x10
        auto first = *reinterpret_cast<const uint8_t* const*>(responses);
        auto last = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<const uint8_t*>(responses) + 8);
        for (const uint8_t* r = first; r && r < last; r += 0x30) {
            auto containers = (*reinterpret_cast<const uintptr_t*>(r + 0x20) - *reinterpret_cast<const uintptr_t*>(r + 0x18));
            int id = *reinterpret_cast<const int32_t*>(r + 0x10);
            logger::debug("ItemStackResponse: request {} result {} ({} bytes of container info)", id, r[0], containers);
            if (containers && containers <= 5120 && containers % 40 == 0) {
                const auto* c = *reinterpret_cast<const uint8_t* const*>(r + 0x18);
                if (mem::isReadable(c, 40)) {
                    const auto* slots = mem::member<const uint8_t*>(c, 16);
                    const auto* end = mem::member<const uint8_t*>(c, 24);
                    logger::debug("ItemStackResponse layout: first container {}, slot bytes {}", c[0], end - slots);
                }
            }
            Bot::get().player().onItemStackResponse(id, r[0], r);
        }
    });
    g_handleResponse(manager, responses);
}

// ---- GameCore::handleMouseInput: the game feeds its mouse queue here; a requested click is
// fed the same way, so the game uses the held item exactly as for a real right click. The
// button stays down a bit more than one tick: using an item on a block is done by the tick
// while the button is held, not on the press itself ----
using MouseInputFn = bool(__fastcall*)(void*, void*, void*);
MouseInputFn g_mouseInput = nullptr;
// 26.70: feed gained a uint32 parameter before forceMotionless (9 args total).
using FeedFn = void(__fastcall*)(void* device, char button, char state, short x, short y, short dx, short dy,
                                 unsigned int extra, bool forceMotionless);
FeedFn g_feed = nullptr;
std::atomic<bool> g_captureSelection{false};
std::mutex g_selectionMutex;
std::deque<SelectionClick> g_selectionClicks;

void __fastcall feedMouse(void* device, char button, char state, short x, short y, short dx, short dy,
                          unsigned int extra, bool forceMotionless) {
    hooks::Guard guard;
    if (hooks::stopping()) { g_feed(device, button, state, x, y, dx, dy, extra, forceMotionless); return; }
    bool consumed = false;
    safe::run("click selection input", [&] {
        if (g_captureSelection && button != 0)
            logger::debug("Selection mouse event: button {} state {}", static_cast<int>(button), static_cast<int>(state));
        if (!g_captureSelection || (button != 1 && button != 2)) return;
        std::lock_guard lock(g_selectionMutex);
        if (!g_captureSelection) return;
        if (g_selectionClicks.size() < 32) g_selectionClicks.push_back({button, state != 0});
        consumed = true;
    });
    if (!consumed) g_feed(device, button, state, x, y, dx, dy, extra, forceMotionless);
}

std::atomic<int> g_clickRequest{0};  // mouse button to click (2 = right), 0 = none
int g_pressedButton = 0;             // currently held down by us
ULONGLONG g_pressedAt = 0;
constexpr ULONGLONG kClickHoldMs = 80;  // > one tick (50 ms), < the game's repeat delay
uint64_t g_mouseCalls = 0;
std::atomic<ULONGLONG> g_autoUseUntil{0};  // right click as soon as the game targets a block

// the game's own pick (what a click would use) is on a block
bool targetingBlock() {
    sdk::Level* level = Bot::get().player().level();
    if (!level) return false;
    const sdk::HitResult* hit = level->hitResult();
    if (!mem::isReadable(hit, sizeof(sdk::HitResult)) || hit->type != 0) return false;
    // the game's pick can reach further than a placement is allowed: blockReachDistance from the eyes
    baritone::Vec3d eye = Bot::get().player().eyePosition();
    double dx = hit->pos.x - eye.x, dy = hit->pos.y - eye.y, dz = hit->pos.z - eye.z;
    double reach = baritone::Settings::get().blockReachDistance;
    return dx * dx + dy * dy + dz * dz <= reach * reach;
}

// Center of the largest visible window of this process, in client pixels.
// The MouseDevice's stored coordinates go stale (they do not follow cursor
// warps), and a stale point over the hotbar makes the game swallow synthetic
// clicks instead of using the held item; the crosshair is at the center.
std::pair<short, short> clientCenter(short fallbackX, short fallbackY) {
    static std::pair<short, short> cached{0, 0};
    if (cached.first > 0 && cached.second > 0) return cached;
    struct Ctx {
        DWORD pid;
        HWND best;
        LONG bestArea;
    } ctx{GetCurrentProcessId(), nullptr, 0};
    EnumWindows(
        [](HWND hwnd, LPARAM lp) {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != c->pid || !IsWindowVisible(hwnd)) return TRUE;
            RECT rc{};
            if (GetClientRect(hwnd, &rc)) {
                const LONG area = (rc.right - rc.left) * (rc.bottom - rc.top);
                if (area > c->bestArea) {
                    c->bestArea = area;
                    c->best = hwnd;
                }
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    if (ctx.best) {
        RECT rc{};
        GetClientRect(ctx.best, &rc);
        cached = {static_cast<short>((rc.right - rc.left) / 2), static_cast<short>((rc.bottom - rc.top) / 2)};
        logger::debug("holdUse: client center {},{} ({}x{})", cached.first, cached.second, rc.right - rc.left,
                      rc.bottom - rc.top);
        return cached;
    }
    return {fallbackX, fallbackY};
}

bool __fastcall mouseInput(void* a1, void* a2, void* a3) {
    hooks::Guard guard;
    if (hooks::stopping()) return g_mouseInput(a1, a2, a3);
    // Feed bot clicks BEFORE the original poll: the game drains/processes the
    // device queue inside handleMouseInput, so events fed after it returns are
    // discarded on the next call instead of being consumed (fireworks while
    // gliding never fired). Feeding first puts them in the same cycle as
    // physical clicks.
    safe::run("mouse input", [] {
        if (++g_mouseCalls == 1)
            logger::debug("handleMouseInput on thread {} (update thread {})", GetCurrentThreadId(), g_updateThread);
        auto* device = reinterpret_cast<uint8_t*>(sigs::MouseDevice_instance.address);
        auto feed = g_feed;  // bot-generated clicks bypass the physical selection capture
        if (!device || !feed) return;
        short x = *reinterpret_cast<int16_t*>(device + 4), y = *reinterpret_cast<int16_t*>(device + 6);
        if (GetTickCount64() < g_holdUseUntil.load()) {
            if (g_pressedButton == 2) return;
            if (!g_pressedButton) {
                const auto [cx, cy] = clientCenter(x, y);
                logger::debug("holdUse: feeding right-press down at {},{}", cx, cy);
                feed(device, 2, 1, cx, cy, 0, 0, 0, false);
                g_pressedButton = 2; g_pressedAt = GetTickCount64(); return;
            }
        }
        if (GetTickCount64() < g_holdBreakUntil.load()) {
            // Left button held for breaking: press once at the crosshair and
            // keep it down while the bot renews the hold every tick. The
            // game then breaks the block itself (crack stages, swing).
            if (g_pressedButton == 2) return;
            if (!g_pressedButton) {
                const auto [cx, cy] = clientCenter(x, y);
                feed(device, 1, 1, cx, cy, 0, 0, 0, false);
                g_pressedButton = 1;
                g_pressedAt = GetTickCount64();
            }
            return;
        }
        if (g_pressedButton) {
            if (GetTickCount64() - g_pressedAt < kClickHoldMs) return;
            // Release at the crosshair too: releasing at the MouseDevice's
            // stale coordinates can land over the hotbar, where the game
            // swallows the click — block uses (bone meal, planting) that
            // resolve on release then never fire, while air uses (pearl)
            // still work from the press alone.
            const auto [cx, cy] = clientCenter(x, y);
            feed(device, static_cast<char>(g_pressedButton), 0, cx, cy, 0, 0, 0, false);
            g_pressedButton = 0;
        } else if (int button = g_clickRequest.exchange(0)) {
            const auto [cx, cy] = clientCenter(x, y);  // stale device coords can land on the hotbar and be swallowed
            {
                static std::atomic<uint64_t> clickCounter{0};
                if (++clickCounter % 50 == 1) {
                    const sdk::HitResult* hit = Bot::get().player().level() ? Bot::get().player().level()->hitResult() : nullptr;
                    const bool readable = hit && mem::isReadable(hit, sizeof(sdk::HitResult));
                    logger::debug("clickRequest: button {} center {},{} device {},{} gamehit type={} block {} {} {} face {}",
                                  button, cx, cy, x, y, readable ? static_cast<int>(hit->type) : -1,
                                  readable ? hit->block.x : 0, readable ? hit->block.y : 0, readable ? hit->block.z : 0,
                                  readable ? static_cast<int>(hit->face) : -1);
                }
            }
            feed(device, static_cast<char>(button), 1, cx, cy, 0, 0, 0, false);
            g_pressedButton = button;
            g_pressedAt = GetTickCount64();
        } else if (GetTickCount64() < g_autoUseUntil && targetingBlock()) {
            // checked every frame: the first frame a block comes within reach (water bucket clutch)
            const auto [cx, cy] = clientCenter(x, y);
            feed(device, 2, 1, cx, cy, 0, 0, 0, false);
            g_pressedButton = 2;
            g_pressedAt = GetTickCount64();
            logger::debug("auto use: right click on the targeted block");
        }
    });
    return g_mouseInput(a1, a2, a3);
}

// ---- EnchantingContainerManagerModel::recalculateOptions: while the bot is
// waiting for the server-provided option list, flip the recalculation guards
// for the duration of this call only, so the no-op branch preserves the list
// instead of clearing it (or replacing it with a locally computed one, which
// the server refuses). See sdk::EnchantRecalcGuard.
using EnchantRecalcFn = void(__fastcall*)(void*);
EnchantRecalcFn g_enchantRecalc = nullptr;

void __fastcall enchantRecalculate(void* model) {
    hooks::Guard guard;
    if (hooks::stopping()) { g_enchantRecalc(model); return; }
    if (sdk::enchantOptionsPreserve()) {
        sdk::EnchantRecalcGuard recalcGuard(model);
        g_enchantRecalc(model);
        return;
    }
    g_enchantRecalc(model);
}

// ---- manualAutoTool: swap the GameMode vtable destroy entries so a manual mine
// switches to the fastest hotbar tool before the game starts breaking. A vtable
// slot is data, so MinHook cannot detour it: the entries are replaced directly
// (the page is made writable) and restored on unload. ----
using StartDestroyFn = bool(__fastcall*)(void*, const sdk::BlockPos&, uint8_t, bool&);
using ContinueDestroyFn = bool(__fastcall*)(void*, const sdk::BlockPos&, uint8_t, const sdk::Vec3&, bool&);
using StopDestroyFn = void(__fastcall*)(void*, const sdk::BlockPos&);
bool __fastcall startDestroyBlock(void* self, const sdk::BlockPos& pos, uint8_t face, bool& hasDestroyed);
bool __fastcall continueDestroyBlock(void* self, const sdk::BlockPos& pos, uint8_t face, const sdk::Vec3& playerPos,
                                     bool& hasDestroyed);
void __fastcall stopDestroyBlock(void* self, const sdk::BlockPos& pos);
StartDestroyFn g_origStartDestroy = nullptr;
ContinueDestroyFn g_origContinueDestroy = nullptr;
StopDestroyFn g_origStopDestroy = nullptr;
void** g_gameModeVt = nullptr;
bool g_gameModeHooked = false;
std::atomic<bool> g_unloading{false};

struct ManualToolState {
    bool active = false;
    int originalSlot = -1;
    int toolSlot = -1;
    bool userOverride = false;
    uint64_t restoreAtTick = 0;  // Bot ticks; 0 = not scheduled
    baritone::BlockPos pos{};
    bool hasPos = false;
};
ManualToolState g_manualTool;

bool patchVtableSlot(void** vt, int slot, void* fn) {
    DWORD oldProtection = 0;
    if (!VirtualProtect(&vt[slot], sizeof(void*), PAGE_READWRITE, &oldProtection)) return false;
    vt[slot] = fn;
    DWORD ignored = 0;
    VirtualProtect(&vt[slot], sizeof(void*), oldProtection, &ignored);
    return true;
}

void restoreGameModeVtable() {
    if (!g_gameModeHooked || !g_gameModeVt) return;
    if (g_origStartDestroy) patchVtableSlot(g_gameModeVt, 1, reinterpret_cast<void*>(g_origStartDestroy));
    if (g_origContinueDestroy) patchVtableSlot(g_gameModeVt, 3, reinterpret_cast<void*>(g_origContinueDestroy));
    if (g_origStopDestroy) patchVtableSlot(g_gameModeVt, 4, reinterpret_cast<void*>(g_origStopDestroy));
    g_gameModeHooked = false;
    g_gameModeVt = nullptr;
}

void ensureGameModeHooks() {
    if (g_unloading.load()) return;  // never re-patch the vtable while stopping (the game may be inside a detour)
    auto* client = sdk::ClientInstance::get();
    auto* player = client ? client->localPlayer() : nullptr;
    if (!player) return;
    auto* gameMode = player->gameMode();
    if (!gameMode || !mem::isReadable(gameMode, sizeof(void*))) return;
    void** vt = mem::vtable(gameMode);
    if (!vt || !mem::isReadable(vt, 5 * sizeof(void*))) return;
    if (g_gameModeHooked && g_gameModeVt == vt) return;
    if (g_gameModeHooked) restoreGameModeVtable();
    // Validate the slots look like game code before touching anything: during
    // death/respawn transitions the GameMode object can be mid-recreation,
    // and patching a stale vtable used to leave detours installed with null
    // originals (jump to 0x0 on the next destroy call).
    const auto looksLikeCode = [](const void* ptr) {
        if (!ptr) return false;
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(ptr, &info, sizeof(info))) return false;
        const DWORD protect = info.Protect & 0xFF;
        return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ ||
               protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY;
    };
    if (!looksLikeCode(vt[1]) || !looksLikeCode(vt[3]) || !looksLikeCode(vt[4])) return;
    g_origStartDestroy = reinterpret_cast<StartDestroyFn>(vt[1]);
    g_origContinueDestroy = reinterpret_cast<ContinueDestroyFn>(vt[3]);
    g_origStopDestroy = reinterpret_cast<StopDestroyFn>(vt[4]);
    const bool patched1 = patchVtableSlot(vt, 1, reinterpret_cast<void*>(&startDestroyBlock));
    const bool patched3 = patched1 && patchVtableSlot(vt, 3, reinterpret_cast<void*>(&continueDestroyBlock));
    const bool patched4 = patched3 && patchVtableSlot(vt, 4, reinterpret_cast<void*>(&stopDestroyBlock));
    if (!patched4) {
        // Roll back whatever was patched so no detour is left calling a
        // null original.
        if (patched3) patchVtableSlot(vt, 3, reinterpret_cast<void*>(g_origContinueDestroy));
        if (patched1) patchVtableSlot(vt, 1, reinterpret_cast<void*>(g_origStartDestroy));
        g_origStartDestroy = nullptr;
        g_origContinueDestroy = nullptr;
        g_origStopDestroy = nullptr;
        return;
    }
    g_gameModeVt = vt;
    g_gameModeHooked = true;
    logger::debug("manualAutoTool: GameMode vtable destroy entries replaced");
}

// True only for a human-driven mine: the bot's own breaking goes through the
// same GameMode slots but while it controls the player (process in control,
// input override active, or its breaking_ tracker set).
bool manualToolAllowed() {
    const auto& settings = baritone::Settings::get();
    if (!settings.manualAutoTool) return false;
    auto& bot = Bot::get();
    auto& player = bot.player();
    if (!player.valid() || player.isCreative()) return false;
    if (player.breakingPos()) return false;
    if (bot.input().controlling()) return false;
    if (bot.baritone().control().mostRecentInControl()) return false;
    return true;
}

void applyManualTool(const baritone::BlockPos& pos, bool isStart) {
    auto& bot = Bot::get();
    auto& player = bot.player();
    auto snapshot = platform::WorldTracker::get().snapshot();
    if (!snapshot) return;
    baritone::BlockStateInterface blocks(snapshot);
    const baritone::BlockProps& props = blocks.props(pos.x, pos.y, pos.z);
    if (props.type == baritone::BlockType::Air || props.hardness < 0) return;
    const int best = bot.inventory().bestSlotFor(props, baritone::Settings::get().preferSilkTouch);
    const int selected = player.selectedSlot();
    if (!g_manualTool.active) {
        g_manualTool.active = true;
        g_manualTool.originalSlot = selected;
        g_manualTool.userOverride = false;
        g_manualTool.toolSlot = selected;
    } else if (g_manualTool.userOverride) {
        g_manualTool.pos = pos;
        g_manualTool.hasPos = true;
        return;  // the player changed slot by hand while mining: leave it alone
    }
    g_manualTool.restoreAtTick = 0;
    g_manualTool.pos = pos;
    g_manualTool.hasPos = true;
    if (selected != g_manualTool.toolSlot && !isStart && g_manualTool.toolSlot >= 0 &&
        selected != g_manualTool.originalSlot) {
        g_manualTool.userOverride = true;  // moved away from our slot themselves
        return;
    }
    if (selected == best) {
        g_manualTool.toolSlot = best;
        return;
    }
    if (isStart || selected == g_manualTool.toolSlot ||
        (g_manualTool.hasPos && pos == g_manualTool.pos)) {
        player.selectSlot(best);
        g_manualTool.toolSlot = best;
    }
}

bool __fastcall startDestroyBlock(void* self, const sdk::BlockPos& pos, uint8_t face, bool& hasDestroyed) {
    hooks::Guard guard;
    if (hooks::stopping() || !g_origStartDestroy) return g_origStartDestroy ? g_origStartDestroy(self, pos, face, hasDestroyed) : false;
    safe::run("manual auto tool (start)", [&] {
        if (manualToolAllowed()) applyManualTool({pos.x, pos.y, pos.z}, true);
    });
    return g_origStartDestroy(self, pos, face, hasDestroyed);
}

bool __fastcall continueDestroyBlock(void* self, const sdk::BlockPos& pos, uint8_t face, const sdk::Vec3& playerPos,
                                     bool& hasDestroyed) {
    hooks::Guard guard;
    if (hooks::stopping() || !g_origContinueDestroy) return g_origContinueDestroy ? g_origContinueDestroy(self, pos, face, playerPos, hasDestroyed) : false;
    safe::run("manual auto tool (continue)", [&] {
        if (manualToolAllowed()) applyManualTool({pos.x, pos.y, pos.z}, false);
    });
    return g_origContinueDestroy(self, pos, face, playerPos, hasDestroyed);
}

void __fastcall stopDestroyBlock(void* self, const sdk::BlockPos& pos) {
    hooks::Guard guard;
    if (hooks::stopping() || !g_origStopDestroy) { if (g_origStopDestroy) g_origStopDestroy(self, pos); return; }
    safe::run("manual auto tool (stop)", [&] {
        if (g_manualTool.active && !g_manualTool.userOverride &&
            baritone::Settings::get().manualAutoToolSwitchBack && manualToolAllowed())
            g_manualTool.restoreAtTick = Bot::get().ticks() + 3;
    });
    g_origStopDestroy(self, pos);
}

void tickManualToolRestore() {
    if (!g_manualTool.active || !g_manualTool.restoreAtTick) return;
    auto& bot = Bot::get();
    if (bot.ticks() < g_manualTool.restoreAtTick) return;
    g_manualTool.restoreAtTick = 0;
    auto& player = bot.player();
    if (!g_manualTool.userOverride && player.valid() && g_manualTool.originalSlot >= 0 &&
        player.selectedSlot() == g_manualTool.toolSlot)
        player.selectSlot(g_manualTool.originalSlot);
    g_manualTool.active = false;
    g_manualTool.originalSlot = -1;
    g_manualTool.toolSlot = -1;
    g_manualTool.userOverride = false;
    g_manualTool.hasPos = false;
}

}  // namespace

void requestClick(int button) { g_clickRequest = button; }
void holdUseItem(int milliseconds) { g_holdUseUntil = milliseconds > 0 ? GetTickCount64() + milliseconds : 0; }
void holdBreak(int milliseconds) { g_holdBreakUntil = milliseconds > 0 ? GetTickCount64() + milliseconds : 0; }

void autoUseWhileTargeting(int ms) { g_autoUseUntil = GetTickCount64() + ms; }

void captureSelectionClicks(bool enabled) {
    if (enabled) { g_clickRequest = 0; g_autoUseUntil = 0; }
    std::lock_guard lock(g_selectionMutex);
    g_selectionClicks.clear();
    g_captureSelection = enabled;
}

std::optional<SelectionClick> pollSelectionClick() {
    std::lock_guard lock(g_selectionMutex);
    if (g_selectionClicks.empty()) return std::nullopt;
    SelectionClick click = g_selectionClicks.front();
    g_selectionClicks.pop_front();
    return click;
}

void uninstallGameModeHooks() {
    g_holdBreakUntil = 0;
    if (g_pressedButton == 1 && g_feed) {  // never leave the game thinking LMB is held
        auto* device = reinterpret_cast<uint8_t*>(sigs::MouseDevice_instance.address);
        if (device) {
            short x = *reinterpret_cast<int16_t*>(device + 4), y = *reinterpret_cast<int16_t*>(device + 6);
            const auto [cx, cy] = clientCenter(x, y);
            g_feed(device, 1, 0, cx, cy, 0, 0, 0, false);
        }
        g_pressedButton = 0;
    }
    g_unloading.store(true);
    restoreGameModeVtable();
    g_manualTool = {};
}

ManualToolInfo manualToolInfo() {
    ManualToolInfo info;
    info.enabled = baritone::Settings::get().manualAutoTool;
    info.active = g_manualTool.active;
    info.originalSlot = g_manualTool.originalSlot;
    info.toolSlot = g_manualTool.toolSlot;
    info.userOverride = g_manualTool.userOverride;
    if (g_manualTool.hasPos) info.pos = g_manualTool.pos;
    return info;
}

bool install() {
    bool ok = true;
    ok &= hooks::create("ItemStackNetManagerClient::addRequestAction",sigs::ItemStackNet_addRequestAction.address,&addAction,&g_addAction);
    ok &= hooks::create("MouseDevice::feed", sigs::MouseDevice_feed.address, &feedMouse, &g_feed);
    ok &= hooks::create("GameCore::handleMouseInput", sigs::GameCore_handleMouseInput.address, &mouseInput,
                        &g_mouseInput);
    ok &= hooks::create("ItemStackNetManagerClient::handleItemStackResponse", sigs::ItemStackNet_handleResponse.address,
                        &handleResponse, &g_handleResponse);
    ok &= hooks::create("MultiPlayerLevel::_subTick", sigs::Level_subTick.address, &subTick, &g_subTick);
    ok &= hooks::create("ClientInputUpdateSystem::tickUpdateClientInput", sigs::ClientInput_tick.address, &inputTick,
                        &g_inputTick);
    ok &= hooks::create("ClientInstanceScreenModel::sendChatMessage", sigs::ChatScreen_sendChat.address, &sendChat,
                        &g_sendChat);
    ok &= hooks::create("MinecraftGame::_update", sigs::MinecraftGame_update.address, &update, &g_update);
    ok &= hooks::create("UpdatePlayerFromCameraSystemUtil::_updatePlayer", sigs::UpdatePlayerFromCamera.address,
                        &updatePlayer, &g_updatePlayer);
    ok &= hooks::create("LevelRenderer::renderLevel", sigs::LevelRenderer_renderLevel.address, &renderLevel,
                        &g_renderLevel);
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    ok &= hooks::create("EnchantingContainerManagerModel::recalculateOptions",
                        base + gameversion::profile().enchantRecalc, &enchantRecalculate, &g_enchantRecalc);
    return ok;
}

}  // namespace gamehooks

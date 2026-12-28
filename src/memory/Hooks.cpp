#include "memory/Hooks.h"

#include <Windows.h>
#include <MinHook.h>

#include <string>
#include <vector>

#include "core/Log.h"

namespace hooks {

std::atomic<int> g_activeCalls{0};
std::atomic<bool> g_stopping{false};

namespace {

struct Entry {
    std::string name;
    void* target;
};

std::vector<Entry> g_hooks;
bool g_initialized = false;

}  // namespace

bool initialize() {
    MH_STATUS status = MH_Initialize();
    if (status != MH_OK) {
        logger::error("MH_Initialize failed: {}", MH_StatusToString(status));
        return false;
    }
    g_initialized = true;
    return true;
}

bool create(std::string_view name, void* target, void* detour, void** original) {
    if (!target) {
        logger::error("Hook {}: null target", name);
        return false;
    }
    MH_STATUS status = MH_CreateHook(target, detour, original);
    if (status != MH_OK) {
        logger::error("Hook {}: MH_CreateHook failed: {}", name, MH_StatusToString(status));
        return false;
    }
    status = MH_EnableHook(target);
    if (status != MH_OK) {
        logger::error("Hook {}: MH_EnableHook failed: {}", name, MH_StatusToString(status));
        MH_RemoveHook(target);
        return false;
    }
    g_hooks.push_back({std::string(name), target});
    logger::debug("Hooked {}", name);
    return true;
}

bool stopping() { return g_stopping.load(std::memory_order_acquire); }

void beginShutdown() {
    if (g_stopping.exchange(true, std::memory_order_acq_rel)) return;  // already begun
    if (!g_initialized) return;
    MH_DisableHook(MH_ALL_HOOKS);

    // A detour that started before the disable may still be running (e.g. a tick
    // executing a command). Wait until none is running, with a short continuous
    // quiescence so a caller between trampoline and guard cannot slip in later.
    const ULONGLONG deadline = GetTickCount64() + 10000;
    ULONGLONG zeroSince = 0;
    while (GetTickCount64() < deadline) {
        if (g_activeCalls.load() == 0) {
            if (!zeroSince) zeroSince = GetTickCount64();
            else if (GetTickCount64() - zeroSince >= 250) break;
        } else {
            zeroSince = 0;
        }
        Sleep(10);
    }
    if (g_activeCalls.load() > 0)
        logger::warn("{} detours still running at unload", g_activeCalls.load());
}

void shutdown() {
    // Soft unload: the DLL stays mapped, so MinHook trampolines must stay valid.
    // beginShutdown() has already disabled the hooks and drained the detours;
    // removing hooks / MH_Uninitialize here would free trampoline memory that a
    // late game thread could still jump through (historical unload crashes).
    beginShutdown();
}

}  // namespace hooks

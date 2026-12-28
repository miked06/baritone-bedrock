#pragma once
#include <cstdint>
#include <optional>

#include "baritone/utils/BlockPos.h"

// Detours on the game functions that drive the bot: level tick, input tick, chat send, mouse.
namespace gamehooks {

bool install();

// Clicks a mouse button (1 left, 2 right) through the game's mouse queue on its next mouse
// update: pressed then released one update later, like a real click.
void requestClick(int button);
void holdUseItem(int milliseconds);
// Hold the left mouse button down (renewed every tick by the bot while it
// wants to break a block) so the game itself breaks the block under the
// crosshair — with its own crack/swing animation — instead of packets.
void holdBreak(int milliseconds);
// For the next `ms` milliseconds, right click on the first frame the game targets a block.
void autoUseWhileTargeting(int ms);
// Physical mouse events consumed by #click; polled only on the game frame thread.
struct SelectionClick { int button; bool pressed; };
void captureSelectionClicks(bool enabled);
std::optional<SelectionClick> pollSelectionClick();

// Restores the GameMode vtable entries replaced for manualAutoTool. Called from
// Bot::stop, before the DLL unmaps, so the game never calls into freed code.
void uninstallGameModeHooks();

// What manualAutoTool is currently doing (for #autodiag).
struct ManualToolInfo {
    bool enabled = false;    // setting on
    bool active = false;     // it switched (or is holding) a tool slot right now
    int originalSlot = -1;   // slot held before it first switched
    int toolSlot = -1;       // slot it switched to
    bool userOverride = false;
    std::optional<baritone::BlockPos> pos;
};
ManualToolInfo manualToolInfo();

}  // namespace gamehooks

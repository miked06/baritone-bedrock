#pragma once
#include <Windows.h>

#include <mutex>
#include <string>
#include <thread>

// Click-through overlay showing the block name under the crosshair above the
// game's coordinates. Owns a dedicated window thread (created from the game
// thread, destroyed cleanly at unload); update() is safe from any thread.
namespace platform {

class LookingAtHud {
public:
    static constexpr const wchar_t* kClassName = L"BaritoneBedrockLookingAtHud";

    ~LookingAtHud() { shutdown(); }

    // text empty (or show=false) hides the overlay. anchor is the game window's
    // client rect in screen coordinates.
    void update(const std::wstring& text, const RECT& anchor, bool show, int offsetX, int offsetY, double scale);
    void shutdown();

private:
    void threadMain();
    void redraw();  // window thread only

    std::mutex mutex_;
    std::wstring text_;
    RECT anchor_{0, 0, 0, 0};
    bool visible_ = false;
    int offsetX_ = 0, offsetY_ = 0;
    double scale_ = 1.0;
    std::wstring lastKey_;  // change detection, under mutex_

    HWND hwnd_ = nullptr;
    std::thread thread_;
    bool started_ = false;
};

}  // namespace platform

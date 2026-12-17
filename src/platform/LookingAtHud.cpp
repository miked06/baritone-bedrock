#include "platform/LookingAtHud.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>

namespace platform {
namespace {

constexpr UINT kRedraw = WM_USER + 1;

LRESULT CALLBACK hudWndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

struct DibBitmap {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    uint8_t* bits = nullptr;
    int width = 0, height = 0;
    ~DibBitmap() {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
};

}  // namespace

void LookingAtHud::update(const std::wstring& text, const RECT& anchor, bool show, int offsetX, int offsetY,
                          double scale) {
    std::lock_guard lock(mutex_);
    const wchar_t* mode = (show && !text.empty()) ? L"1" : L"0";
    std::wstring key = std::format(L"{}|{}|{}|{}|{}|{}|{}|{}", mode, text, anchor.left, anchor.top, anchor.right,
                                   anchor.bottom, offsetX, offsetY);
    if (key == lastKey_ && started_) return;
    lastKey_ = key;
    text_ = text;
    anchor_ = anchor;
    visible_ = show && !text.empty();
    offsetX_ = offsetX;
    offsetY_ = offsetY;
    scale_ = scale > 0.1 ? scale : 1.0;
    if (!started_) {
        started_ = true;
        thread_ = std::thread([this] { threadMain(); });
        return;  // the thread redraws once it has a window
    }
    if (hwnd_) PostMessageW(hwnd_, kRedraw, 0, 0);
}

void LookingAtHud::shutdown() {
    HWND hwnd = nullptr;
    {
        std::lock_guard lock(mutex_);
        hwnd = hwnd_;
        started_ = false;
        lastKey_.clear();
    }
    if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (thread_.joinable()) thread_.join();
    std::lock_guard lock(mutex_);
    hwnd_ = nullptr;
}

void LookingAtHud::threadMain() {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = hudWndProc;
    wc.hInstance = instance;
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, kClassName,
                                L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    {
        std::lock_guard lock(mutex_);
        hwnd_ = hwnd;
    }
    if (hwnd) redraw();
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == kRedraw) redraw();
        else {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    DestroyWindow(hwnd);
    std::lock_guard lock(mutex_);
    hwnd_ = nullptr;
}

void LookingAtHud::redraw() {
    std::wstring text;
    RECT anchor{};
    bool visible = false;
    double scale = 1.0;
    int offsetX = 0, offsetY = 0;
    {
        std::lock_guard lock(mutex_);
        text = text_;
        anchor = anchor_;
        visible = visible_;
        scale = scale_;
        offsetX = offsetX_;
        offsetY = offsetY_;
    }
    if (!hwnd_ || !visible || text.empty()) {
        if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
        return;
    }
    const int fontHeight = static_cast<int>(std::lround(18.0 * scale));
    HFONT font = CreateFontW(-fontHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_MODERN, L"Consolas");
    if (!font) return;
    struct FontGuard {
        HFONT font;
        ~FontGuard() { DeleteObject(font); }
    } fontGuard{font};

    HDC screenDc = GetDC(nullptr);
    HDC measureDc = CreateCompatibleDC(screenDc);
    HFONT oldFont = static_cast<HFONT>(SelectObject(measureDc, font));
    // Multi-line HUD: split on '\n', measure the widest line.
    std::vector<std::wstring> hudLines;
    for (std::size_t start = 0; start <= text.size();) {
        const std::size_t end = text.find(L'\n', start);
        hudLines.push_back(text.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    if (hudLines.empty()) hudLines.push_back(text);
    int widest = 0;
    for (const auto& line : hudLines) {
        SIZE extent{0, 0};
        GetTextExtentPoint32W(measureDc, line.c_str(), static_cast<int>(line.size()), &extent);
        widest = std::max(widest, static_cast<int>(extent.cx));
    }
    SelectObject(measureDc, oldFont);
    DeleteDC(measureDc);

    const int pad = static_cast<int>(std::lround(6.0 * scale)) + 2;
    const int lineHeight = fontHeight + std::max(2, static_cast<int>(std::lround(4.0 * scale)));
    const int width = widest + pad * 2;
    const int height = lineHeight * static_cast<int>(hudLines.size()) + pad;
    DibBitmap dib;
    dib.width = width;
    dib.height = height;
    dib.dc = CreateCompatibleDC(screenDc);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    dib.bitmap = CreateDIBSection(screenDc, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&dib.bits), nullptr, 0);
    if (!dib.dc || !dib.bitmap || !dib.bits) {
        ReleaseDC(nullptr, screenDc);
        return;
    }
    HGDIOBJ oldBitmap = SelectObject(dib.dc, dib.bitmap);
    HGDIOBJ oldFont2 = SelectObject(dib.dc, font);
    SetBkMode(dib.dc, TRANSPARENT);
    // Shadow first in dark gray, then the text in white. The per-pixel alpha
    // pass below turns luminance into alpha: white text is opaque, the gray
    // shadow becomes a translucent halo, untouched pixels stay transparent.
    const int shadow = std::max(1, static_cast<int>(std::lround(scale)));
    SetTextColor(dib.dc, RGB(48, 48, 48));
    for (std::size_t i = 0; i < hudLines.size(); ++i) {
        const int y = pad / 2 + static_cast<int>(i) * lineHeight;
        TextOutW(dib.dc, pad + shadow, y + shadow, hudLines[i].c_str(), static_cast<int>(hudLines[i].size()));
    }
    SetTextColor(dib.dc, RGB(255, 255, 255));
    for (std::size_t i = 0; i < hudLines.size(); ++i) {
        const int y = pad / 2 + static_cast<int>(i) * lineHeight;
        TextOutW(dib.dc, pad, y, hudLines[i].c_str(), static_cast<int>(hudLines[i].size()));
    }
    // The DIB must stay selected during UpdateLayeredWindow: that call copies
    // from the bitmap currently selected in the source DC. Deselecting first
    // would leave the layered window at the DC's default 1x1 size.
    for (int i = 0; i < width * height; ++i) {
        uint8_t* pixel = dib.bits + i * 4;  // BGRA
        const uint8_t luminance = std::max({pixel[0], pixel[1], pixel[2]});
        pixel[3] = luminance;
    }

    POINT dst{anchor.left + 10 + offsetX, anchor.top + static_cast<int>(std::lround(52.0 * scale)) + offsetY};
    SIZE size{width, height};
    POINT src{0, 0};
    BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd_, screenDc, &dst, &size, dib.dc, &src, 0, &blend, ULW_ALPHA);
    SelectObject(dib.dc, oldFont2);
    SelectObject(dib.dc, oldBitmap);
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    ReleaseDC(nullptr, screenDc);
}

}  // namespace platform

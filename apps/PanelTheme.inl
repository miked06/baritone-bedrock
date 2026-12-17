// Shared colors and native control drawing for the Windows panel.
// Cheat-client style: near-black surfaces, one violet accent, square-ish
// buttons, uppercase micro-labels, white-on-accent primary actions.
constexpr COLORREF background = RGB(10, 10, 16);
constexpr COLORREF sidebar = RGB(8, 8, 13);
constexpr COLORREF surface = RGB(18, 18, 27);
constexpr COLORREF surfaceHover = RGB(27, 27, 39);
constexpr COLORREF inputBackground = RGB(12, 12, 20);
constexpr COLORREF border = RGB(38, 38, 54);
constexpr COLORREF foreground = RGB(238, 238, 246);
constexpr COLORREF muted = RGB(140, 140, 160);
constexpr COLORREF accent = RGB(139, 92, 246);
constexpr COLORREF accentDark = RGB(109, 40, 217);
constexpr COLORREF accentSoft = RGB(34, 26, 54);
constexpr COLORREF danger = RGB(244, 63, 94);
constexpr COLORREF dangerDark = RGB(190, 24, 53);
constexpr COLORREF success = RGB(52, 211, 153);
constexpr COLORREF successSoft = RGB(18, 48, 40);

UINT dpi = 96;
double uiScale = 1.0;  // layout scale on top of the DPI scale (window resizing)
HWND mainPanelWindow = nullptr;  // the main panel window (controls registered for scaling live here)
struct LayoutControl { HWND hwnd; int x, y, w, h; };
std::vector<LayoutControl> layoutControls;
int selectedPage = NavigationPage;
HFONT font, smallFont, boldFont, titleFont, valueFont, monoFont, iconFont, headingFont, presetFont;
HBRUSH backgroundBrush, inputBrush;
HWND hoveredButton = nullptr;

int px(int logical) { return static_cast<int>(std::lround(logical * (dpi / 96.0) * uiScale)); }
RECT rect(int x, int y, int w, int h) { return {px(x), px(y), px(x + w), px(y + h)}; }

HFONT makeFont(int size, int weight, const wchar_t* family = L"Segoe UI") {
    return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
}

void createFonts() {
    font = makeFont(14, FW_NORMAL);
    smallFont = makeFont(12, FW_NORMAL);
    boldFont = makeFont(14, FW_SEMIBOLD);
    headingFont = makeFont(13, FW_BOLD);
    presetFont = makeFont(12, FW_SEMIBOLD);
    titleFont = makeFont(27, FW_SEMIBOLD);
    valueFont = makeFont(20, FW_SEMIBOLD);
    monoFont = makeFont(13, FW_NORMAL, L"Consolas");
    iconFont = makeFont(16, FW_NORMAL, L"Segoe MDL2 Assets");
}

void destroyFonts() {
    for (auto object : {font, smallFont, boldFont, titleFont, valueFont, monoFont, iconFont, headingFont, presetFont}) DeleteObject(object);
}

void createTheme() {
    createFonts();
    backgroundBrush = CreateSolidBrush(background);
    inputBrush = CreateSolidBrush(inputBackground);
}

void destroyTheme() {
    destroyFonts();
    DeleteObject(backgroundBrush);
    DeleteObject(inputBrush);
}

void darkTitle(HWND hwnd) {
    constexpr DWORD immersiveDarkMode = 20;
    constexpr DWORD captionColor = 35;
    const BOOL enabled = TRUE;
    DwmSetWindowAttribute(hwnd, immersiveDarkMode, &enabled, sizeof(enabled));
    DwmSetWindowAttribute(hwnd, captionColor, &background, sizeof(background));
}

HWND panelWindow(const wchar_t* name, const wchar_t* title, int width, int height, HWND owner, HINSTANCE instance) {
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN;
    RECT client = rect(0, 0, width, height);
    AdjustWindowRectExForDpi(&client, style, FALSE, WS_EX_CONTROLPARENT, GetDpiForSystem());
    const int outerWidth = client.right - client.left;
    const int outerHeight = client.bottom - client.top;
    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
        const auto work = monitor.rcWork;
        RECT anchor = work;
        if (owner) GetWindowRect(owner, &anchor);
        x = std::clamp<int>((anchor.left + anchor.right - outerWidth) / 2, work.left, std::max<int>(work.left, work.right - outerWidth));
        y = std::clamp<int>((anchor.top + anchor.bottom - outerHeight) / 2, work.top, std::max<int>(work.top, work.bottom - outerHeight));
    }
    auto hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, name, title, style, x, y,
        outerWidth, outerHeight, owner, nullptr, instance, nullptr);
    if (hwnd) darkTitle(hwnd);
    return hwnd;
}

void fill(HDC dc, const RECT& area, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void roundBox(HDC dc, const RECT& area, int radius, COLORREF color, COLORREF outline) {
    const auto oldPen = SelectObject(dc, GetStockObject(DC_PEN));
    const auto oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCPenColor(dc, outline);
    SetDCBrushColor(dc, color);
    RoundRect(dc, area.left, area.top, area.right, area.bottom, px(radius), px(radius));
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
}

void drawText(HDC dc, const std::wstring& text, RECT bounds, HFONT face, COLORREF color,
              UINT format = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX) {
    const auto old = SelectObject(dc, face);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &bounds, format);
    SelectObject(dc, old);
}

LRESULT CALLBACK trackButton(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (message == WM_MOUSEMOVE && hoveredButton != hwnd) {
        if (hoveredButton) InvalidateRect(hoveredButton, nullptr, FALSE);
        hoveredButton = hwnd;
        TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&tracking);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if ((message == WM_MOUSELEAVE || message == WM_NCDESTROY) && hoveredButton == hwnd) {
        hoveredButton = nullptr;
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, trackButton, id);
    return DefSubclassProc(hwnd, message, wp, lp);
}

HWND control(const wchar_t* type, const wchar_t* label, DWORD style, int x, int y, int width, int height, int id = 0) {
    const std::wstring_view kind(type);
    const bool edit = kind == L"EDIT";
    const bool clickable = kind == L"BUTTON";
    if (clickable) style = (style & ~BS_TYPEMASK) | BS_OWNERDRAW;
    if (edit) style |= WS_BORDER;
    const HWND parent = window;
    HWND out = CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | style,
        px(x), px(y), px(width), px(height), parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    if (parent == mainPanelWindow) layoutControls.push_back({out, x, y, width, height});
    SendMessageW(out, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    if (clickable) SetWindowSubclass(out, trackButton, 1, 0);
    if (edit || kind == L"LISTBOX") SetWindowTheme(out, L"DarkMode_Explorer", nullptr);
    if (edit) SendMessageW(out, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(10), px(10)));
    return out;
}

HWND button(const wchar_t* label, int x, int y, int width, int id, int height = 34) {
    return control(L"BUTTON", label, WS_TABSTOP, x, y, width, height, id);
}

void paintButton(const DRAWITEMSTRUCT& item) {
    const int id = static_cast<int>(item.CtlID);
    const bool nav = id >= NavigationPage && id <= GatherPage;
    const bool current = nav && id == selectedPage;
    const bool hover = hoveredButton == item.hwndItem;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const HWND parent = GetParent(item.hwndItem);
    const bool mainPanel = parent == window;
    const bool stop = id == Stop || id == MapStop || id == UnloadBot || id == Clear;
    const bool primary = id == Send || id == Go || id == Mine || id == Preview || id == BuildNow ||
        id == TaskRun || id == FlowApply || id == MapGo;
    const bool toggle = id == ToggleBreak || id == TogglePlace || id == FeatToggleTool || id == FeatToggleSwitchBack ||
        id == FeatToggleEat || id == FeatToggleClutch || id == FeatTogglePickup || id == AutoUpdateToggle ||
        id == FeatToggleEntities || id == FeatToggleStructure;
    const std::wstring text = value(item.hwndItem);
    const bool toggleOn = toggle && text.size() >= 2 && text.compare(text.size() - 2, 2, L"ON") == 0;

    COLORREF bg = surfaceHover, edge = border, fg = foreground;
    if (nav) { bg = current ? accentSoft : sidebar; edge = current ? accentSoft : sidebar; fg = current ? accent : muted; }
    else if (toggle) {
        bg = toggleOn ? successSoft : RGB(44, 24, 30);
        edge = toggleOn ? success : danger;
        fg = toggleOn ? success : RGB(255, 128, 145);
    }
    else if (primary) { bg = accentDark; edge = accentDark; fg = RGB(255, 255, 255); }
    else if (stop) { bg = dangerDark; edge = dangerDark; fg = RGB(255, 255, 255); }
    if (hover && !disabled && !nav) {
        if (primary) bg = accent;
        else if (stop) bg = danger;
        else if (!toggle) { bg = RGB(36, 36, 52); edge = RGB(74, 74, 98); }
    }
    if (hover && !disabled && nav && !current) { bg = RGB(18, 18, 27); fg = foreground; }
    if (pressed) bg = nav ? accentSoft : inputBackground;
    if (disabled) { bg = inputBackground; edge = border; fg = muted; }

    fill(item.hDC, item.rcItem, nav ? sidebar : mainPanel && id != Pause && id != Resume && id != Stop ? surface : background);
    roundBox(item.hDC, item.rcItem, 7, bg, edge);
    auto label = item.rcItem;
    UINT flags = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;
    if (nav) {
        constexpr std::array<const wchar_t*, 8> symbols{L"\uE80F", L"\uE7B8", L"\uE9D9", L"\uE713", L"\uE756", L"\uE8A5", L"\uE9E9", L"\uE8F1"};
        auto icon = label;
        icon.left += px(13);
        icon.right = icon.left + px(24);
        auto marker = item.rcItem;
        marker.right = marker.left + px(3);
        marker.top += px(10);
        marker.bottom -= px(10);
        if (current) fill(item.hDC, marker, accent);
        drawText(item.hDC, symbols[static_cast<std::size_t>(id - NavigationPage)], icon, iconFont, current ? accent : muted, flags | DT_CENTER);
        label.left += px(48);
        label.right -= px(8);
    } else {
        label.left += px(5);
        label.right -= px(5);
        flags |= DT_CENTER;
    }
    drawText(item.hDC, text, label, !nav && id >= PresetWood && id <= PresetStone ? presetFont : boldFont, fg, flags);
    if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) {
        auto focus = item.rcItem;
        InflateRect(&focus, -px(2), -px(2));
        const auto pen = CreatePen(PS_SOLID, px(1), accent);
        const auto oldPen = SelectObject(item.hDC, pen);
        const auto oldBrush = SelectObject(item.hDC, GetStockObject(NULL_BRUSH));
        RoundRect(item.hDC, focus.left, focus.top, focus.right, focus.bottom, px(7), px(7));
        SelectObject(item.hDC, oldBrush);
        SelectObject(item.hDC, oldPen);
        DeleteObject(pen);
    }
}

std::optional<LRESULT> themeMessage(UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_DRAWITEM) {
        const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (item.CtlType == ODT_BUTTON) { paintButton(item); return TRUE; }
    }
    if (message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX || message == WM_CTLCOLORSTATIC) {
        HDC dc = reinterpret_cast<HDC>(wp);
        wchar_t kind[16]{};
        GetClassNameW(reinterpret_cast<HWND>(lp), kind, 16);
        const bool editor = message != WM_CTLCOLORSTATIC || std::wstring_view(kind) == L"Edit";
        SetTextColor(dc, editor ? foreground : muted);
        SetBkColor(dc, editor ? inputBackground : background);
        return reinterpret_cast<LRESULT>(editor ? inputBrush : backgroundBrush);
    }
    return {};
}

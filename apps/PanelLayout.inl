constexpr int panelWidth = 1100;
constexpr int panelHeight = 700;
constexpr int railWidth = 212;
constexpr int contentX = 238;
constexpr int contentWidth = 838;
constexpr int halfWidth = 411;
constexpr int rightX = 665;
constexpr unsigned navigation = 1 << 0;
constexpr unsigned schematics = 1 << 1;
constexpr unsigned workflows = 1 << 2;
constexpr unsigned settingsPage = 1 << 3;
constexpr unsigned console = 1 << 4;
constexpr unsigned commandsPageMask = 1 << 5;
constexpr unsigned featuresPageMask = 1 << 6;
constexpr unsigned gatherPageMask = 1 << 7;
constexpr std::array<const wchar_t*, 8> pageNames{L"Dashboard", L"Build", L"Automation", L"Settings", L"Console", L"Commands", L"Features", L"Gather"};

struct PageControl { HWND control; unsigned pages; };
std::vector<PageControl> pageControls;
HWND playerBox = nullptr, breakToggleBtn = nullptr, placeToggleBtn = nullptr;
HWND cmdSearchBox = nullptr, cmdListBox = nullptr, cmdPageLabel = nullptr;
HWND featToolBtn = nullptr, featSwitchBackBtn = nullptr, featEatBtn = nullptr, featClutchBtn = nullptr,
     featPickupBtn = nullptr, autoUpdateBtn = nullptr, featEntitiesBtn = nullptr, featStructureBtn = nullptr;
HWND featEatBelowEdit = nullptr, featClutchMinEdit = nullptr, featPickupDelayEdit = nullptr;
HWND gatherListView = nullptr, gatherChestsEdit = nullptr, gatherCraftTableEdit = nullptr, gatherCraftFurnaceEdit = nullptr;
HWND queueListView = nullptr, queueKindEdit = nullptr, queueArgsEdit = nullptr, queueTimeoutEdit = nullptr, queueRetriesEdit = nullptr;
int queueSelected = -1;
HWND settingsAutoUpdateBtn = nullptr;
HICON panelLogoIcon = nullptr;
bool logRefreshPending = true;
std::string lastLog;

// Defined in PanelUpdates.inl (included after this file).
void rebuildCommandList();
void initGatherListView();
void populateGatherList();
void initQueueListView();
void populateQueueList();
void handleQueueSelection(NMHDR* header);

std::string field(std::string_view name) {
    const auto it = latestFields.find(std::string(name));
    return it == latestFields.end() ? std::string{} : it->second;
}

void updateLog(const std::string& tail) {
    if (tail == lastLog) return;
    lastLog = tail;
    std::string normalized;
    normalized.reserve(tail.size());
    for (std::size_t i = 0; i < tail.size(); ++i) {
        if (tail[i] == '\n' && (i == 0 || tail[i - 1] != '\r')) normalized += '\r';
        normalized += tail[i];
    }
    const auto text = wide(normalized);
    SetWindowTextW(logBox, text.c_str());
    SendMessageW(logBox, EM_SETSEL, text.size(), text.size());
    SendMessageW(logBox, EM_SCROLLCARET, 0, 0);
}

void switchPage(int page) {
    selectedPage = page;
    const unsigned mask = 1u << (page - NavigationPage);
    for (const auto& child : pageControls)
        ShowWindow(child.control, (child.pages & mask) ? SW_SHOWNA : SW_HIDE);
    for (int id = NavigationPage; id <= GatherPage; ++id)
        InvalidateRect(GetDlgItem(window, id), nullptr, FALSE);
    if (page == CommandsPage) rebuildCommandList();
    if (page == GatherPage) {
        initGatherListView();
        populateGatherList();
    }
    if (page == WorkflowsPage) {
        initQueueListView();
        populateQueueList();
    }
    logRefreshPending = page == ConsolePage;
    InvalidateRect(window, nullptr, FALSE);
}

HWND panelButton(unsigned pages, const wchar_t* label, int x, int y, int width, int id, int height = 34) {
    auto hwnd = button(label, x, y, width, id, height);
    pageControls.push_back({hwnd, pages});
    return hwnd;
}

HWND panelEdit(unsigned pages, const wchar_t* initial, int x, int y, int width, const wchar_t* cue = nullptr) {
    auto hwnd = control(L"EDIT", initial, ES_AUTOHSCROLL | WS_TABSTOP, x, y, width, 34);
    if (cue) SendMessageW(hwnd, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(cue));
    if (pages) pageControls.push_back({hwnd, pages});
    return hwnd;
}

LRESULT CALLBACK commandKeys(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (message == WM_GETDLGCODE && wp == VK_RETURN)
        return DefSubclassProc(hwnd, message, wp, lp) | DLGC_WANTMESSAGE;
    if (message == WM_KEYDOWN && wp == VK_RETURN) {
        if ((lp & (1LL << 30)) == 0) SendMessageW(window, WM_COMMAND, MAKEWPARAM(Send, BN_CLICKED), 0);
        return 0;
    }
    if (message == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN)) {
        if (!commandHistory.empty()) {
            if (wp == VK_UP) commandHistoryCursor = std::max(0, commandHistoryCursor - 1);
            else commandHistoryCursor = std::min(static_cast<int>(commandHistory.size()), commandHistoryCursor + 1);
            const auto text = commandHistoryCursor < static_cast<int>(commandHistory.size())
                ? wide(commandHistory[static_cast<std::size_t>(commandHistoryCursor)]) : std::wstring{};
            SetWindowTextW(hwnd, text.c_str());
            SendMessageW(hwnd, EM_SETSEL, text.size(), text.size());
        }
        return 0;
    }
    if (message == WM_CHAR && wp == VK_RETURN) return 0;
    if (message == WM_NCDESTROY) RemoveWindowSubclass(hwnd, commandKeys, id);
    return DefSubclassProc(hwnd, message, wp, lp);
}

void createControls() {
    panelLogoIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, px(48), px(48), LR_DEFAULTCOLOR));
    if (panelLogoIcon) {
        SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(panelLogoIcon));
        SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(panelLogoIcon));
    }
    for (std::size_t i = 0; i < pageNames.size(); ++i)
        button(pageNames[i], 16, 104 + static_cast<int>(i) * 46, 180, NavigationPage + static_cast<int>(i), 40);
    button(L"Inject", 16, 472, 88, InjectDll, 34);
    button(L"Reload", 108, 472, 88, ReloadDll, 34);
    button(L"Fullscreen", 16, 512, 88, FullscreenToggle, 34);
    button(L"Updates", 108, 512, 88, CheckUpdates, 34);
    button(L"Pause", 776, 28, 92, Pause, 36);
    button(L"Resume", 876, 28, 92, Resume, 36);
    button(L"Stop all", 976, 28, 100, Stop, 36);

    // Dashboard: destination + mining.
    xBox = panelEdit(navigation, L"~", 258, 264, 115, L"X");
    yBox = panelEdit(navigation, L"~", 386, 264, 115, L"Y");
    zBox = panelEdit(navigation, L"~", 514, 264, 115, L"Z");
    panelButton(navigation, L"Go to destination", 258, 310, 170, Go);
    panelButton(navigation, L"Queue goal", 440, 310, 104, AddGoal);
    panelButton(navigation, L"Map", 552, 310, 77, WorldMap);
    panelButton(navigation, L"+X", 258, 378, 86, DirPlusX, 32);
    panelButton(navigation, L"-X", 353, 378, 86, DirMinusX, 32);
    panelButton(navigation, L"+Z", 448, 378, 86, DirPlusZ, 32);
    panelButton(navigation, L"-Z", 543, 378, 86, DirMinusZ, 32);

    itemBox = panelEdit(navigation, L"diamond", 685, 264, 258, L"Block or item ID");
    countBox = panelEdit(navigation, L"64", 953, 264, 103, L"Qty");
    panelButton(navigation, L"Wood", 685, 332, 68, PresetWood, 32);
    panelButton(navigation, L"Diamond", 761, 332, 68, PresetDiamond, 32);
    panelButton(navigation, L"Iron", 837, 332, 68, PresetIron, 32);
    panelButton(navigation, L"Coal", 913, 332, 68, PresetCoal, 32);
    panelButton(navigation, L"Stone", 989, 332, 68, PresetStone, 32);
    panelButton(navigation, L"Mine now", 685, 376, 175, Mine, 36);
    panelButton(navigation, L"Queue mining", 868, 376, 188, AddMine, 36);

    // Dashboard: quick actions.
    panelButton(navigation, L"Explore", 258, 492, 150, QuickExplore);
    panelButton(navigation, L"Farm", 418, 492, 150, QuickFarm);
    panelButton(navigation, L"Surface", 578, 492, 150, QuickSurface);
    panelButton(navigation, L"Axis", 738, 492, 150, QuickAxis);
    panelButton(navigation, L"Tunnel", 898, 492, 158, QuickTunnel);
    playerBox = panelEdit(navigation, L"", 258, 536, 300, L"Follow a player: name");
    panelButton(navigation, L"Follow", 568, 536, 150, FollowGo);
    panelButton(navigation, L"Fly to X, Z", 728, 536, 160, FlyGo);
    panelButton(navigation, L"Go to item/block", 898, 536, 158, GoToBlock);

    // Build page.
    fileBox = panelEdit(schematics, L"", 258, 264, 262, L".schem, .litematic, .mcstructure...");
    panelButton(schematics, L"Browse...", 530, 264, 99, Browse);
    panelButton(schematics, L"Load preview", 258, 312, 180, Preview);
    panelButton(schematics, L"Build now", 449, 312, 180, BuildNow);
    panelButton(schematics, L"Verify", 258, 356, 180, Verify);
    panelButton(schematics, L"Materials needed", 449, 356, 180, Requirements);
    panelButton(schematics, L"Repair / build", 258, 400, 180, Repair);
    panelButton(schematics, L"Clear placement", 449, 400, 180, Clear);

    panelButton(schematics, L"0°", 685, 264, 86, Rotate0);
    panelButton(schematics, L"90°", 780, 264, 86, Rotate90);
    panelButton(schematics, L"180°", 875, 264, 86, Rotate180);
    panelButton(schematics, L"270°", 970, 264, 86, Rotate270);
    panelButton(schematics, L"Mirror X", 685, 332, 179, MirrorX);
    panelButton(schematics, L"Reset mirror", 873, 332, 183, MirrorNone);
    panelButton(schematics, L"Build guide", 685, 400, 179, ManualBuild);
    panelButton(schematics, L"Export 3D view", 873, 400, 183, TexturedPreview);
    panelButton(schematics, L"Technical audit", 685, 444, 371, TechnicalAudit);

    // Automation page: production queue editor (list + kind escapes + configure).
    queueListView = control(L"SysListView32", L"", LVS_REPORT | LVS_SINGLESEL | WS_BORDER | WS_TABSTOP | WS_VSCROLL, 258, 264, 798, 128, QueueList);
    pageControls.push_back({queueListView, workflows});
    queueKindEdit = panelEdit(workflows, L"", 258, 400, 140, L"Kind: goto/mine/…");
    queueArgsEdit = panelEdit(workflows, L"", 406, 400, 332, L"Extra args (station, targets, …)");
    panelButton(workflows, L"Add task", 746, 400, 110, QueueAdd, 34);
    queueTimeoutEdit = panelEdit(workflows, L"600", 258, 442, 140, L"Timeout (s)");
    queueRetriesEdit = panelEdit(workflows, L"0", 406, 442, 110, L"Retries");
    panelButton(workflows, L"Configure", 524, 442, 110, QueueConfigure, 34);
    panelButton(workflows, L"Remove selected", 642, 442, 150, QueueRemove, 34);
    panelButton(workflows, L"Refresh", 800, 442, 100, QueueRefresh, 34);
    panelButton(workflows, L"Run queue", 258, 484, 180, TaskRun);
    panelButton(workflows, L"Pause queue", 448, 484, 180, TaskPause);
    panelButton(workflows, L"Explain failure", 638, 484, 180, Why);
    waitBox = panelEdit(workflows, L"64", 258, 526, 180, L"Seconds");
    panelButton(workflows, L"Queue wait", 448, 526, 180, AddWait);
    panelButton(workflows, L"Open workflow editor", 638, 526, 418, WorkflowEditor);

    // Settings page.
    breakToggleBtn = panelButton(settingsPage, L"Breaking  ON", 449, 252, 180, ToggleBreak, 36);
    placeToggleBtn = panelButton(settingsPage, L"Placing  ON", 449, 316, 180, TogglePlace, 36);
    panelButton(settingsPage, L"Toggle placing in fluids", 258, 400, 371, ToggleFluidsPlace, 36);
    panelButton(settingsPage, L"Toggle free look", 685, 252, 371, ToggleFreeLook, 36);
    panelButton(settingsPage, L"Toggle chunk cache", 685, 298, 371, ToggleChunkCache, 36);
    panelButton(settingsPage, L"Toggle movement log", 685, 344, 371, ToggleLogMovement, 36);
    panelButton(settingsPage, L"Toggle elytra auto-jump", 685, 390, 371, ToggleElytraJump, 36);
    panelButton(settingsPage, L"List settings", 685, 444, 179, SettingsList);
    panelButton(settingsPage, L"Save settings", 873, 444, 183, SettingsSave);
    settingsAutoUpdateBtn = panelButton(settingsPage, L"Panel auto-update  ON", 685, 492, 371, AutoUpdateToggle, 36);
    panelButton(settingsPage, L"Reset settings", 728, 536, 160, SettingsReset, 36);
    panelButton(settingsPage, L"Unload bot", 898, 536, 158, UnloadBot, 36);

    // Commands page: every registered command, 10 per page, with search.
    cmdSearchBox = panelEdit(commandsPageMask, L"", 258, 232, 500, L"Search commands by name, usage or description...");
    SetWindowLongPtrW(cmdSearchBox, GWLP_ID, CmdSearchEdit);
    cmdPageLabel = control(L"STATIC", L"Page 1 of 1", 0, 770, 238, 286, 24);
    pageControls.push_back({cmdPageLabel, commandsPageMask});
    cmdListBox = control(L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | WS_TABSTOP | WS_BORDER, 258, 276, 798, 278, CmdList);
    SendMessageW(cmdListBox, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont), FALSE);
    pageControls.push_back({cmdListBox, commandsPageMask});
    panelButton(commandsPageMask, L"Put in command bar", 258, 566, 190, CmdPut, 36);
    panelButton(commandsPageMask, L"Run now", 456, 566, 150, CmdRun, 36);
    panelButton(commandsPageMask, L"Show help", 614, 566, 150, CmdHelpBtn, 36);
    panelButton(commandsPageMask, L"Prev", 772, 566, 90, CmdPrev, 36);
    panelButton(commandsPageMask, L"Next", 870, 566, 90, CmdNext, 36);

    // Features page: manual-play automation switches, mirrored live from the bot.
    featToolBtn = panelButton(featuresPageMask, L"ON", 449, 252, 180, FeatToggleTool, 36);
    featSwitchBackBtn = panelButton(featuresPageMask, L"ON", 449, 308, 180, FeatToggleSwitchBack, 36);
    featEatBtn = panelButton(featuresPageMask, L"ON", 449, 364, 180, FeatToggleEat, 36);
    featEatBelowEdit = panelEdit(featuresPageMask, L"12", 258, 420, 120, L"Eats below");
    panelButton(featuresPageMask, L"Apply food level", 386, 420, 243, FeatEatBelowApply, 36);
    autoUpdateBtn = panelButton(featuresPageMask, L"ON", 449, 476, 180, AutoUpdateToggle, 36);
    featEntitiesBtn = panelButton(featuresPageMask, L"ON", 449, 524, 180, FeatToggleEntities, 36);
    featStructureBtn = panelButton(featuresPageMask, L"ON", 449, 562, 180, FeatToggleStructure, 30);
    featClutchBtn = panelButton(featuresPageMask, L"ON", 873, 252, 180, FeatToggleClutch, 36);
    featPickupBtn = panelButton(featuresPageMask, L"ON", 873, 308, 180, FeatTogglePickup, 36);
    featClutchMinEdit = panelEdit(featuresPageMask, L"5", 685, 364, 120, L"Min fall");
    panelButton(featuresPageMask, L"Apply min fall", 813, 364, 243, FeatClutchMinApply, 36);
    featPickupDelayEdit = panelEdit(featuresPageMask, L"0.25", 685, 420, 120, L"Pickup wait (s)");
    panelButton(featuresPageMask, L"Apply pickup time", 813, 420, 243, FeatPickupDelayApply, 36);

    // Gather page: schematic materials with collected/needed counts and exclude checkboxes.
    gatherChestsEdit = panelEdit(gatherPageMask, L"", 258, 232, 798, L"Registered chest names, space separated (optional)");
    gatherListView = control(L"SysListView32", L"", LVS_REPORT | LVS_SINGLESEL | WS_BORDER | WS_TABSTOP | WS_VSCROLL, 258, 272, 798, 206, GatherListView);
    pageControls.push_back({gatherListView, gatherPageMask});
    panelButton(gatherPageMask, L"Start (full)", 258, 490, 150, GatherStart, 36);
    panelButton(gatherPageMask, L"Start (remaining)", 416, 490, 180, GatherRemaining, 36);
    panelButton(gatherPageMask, L"Stop", 604, 490, 130, GatherStop, 36);
    panelButton(gatherPageMask, L"Refresh", 742, 490, 130, GatherRefresh, 36);
    gatherCraftTableEdit = panelEdit(gatherPageMask, L"", 258, 542, 240, L"Crafting table station");
    gatherCraftFurnaceEdit = panelEdit(gatherPageMask, L"", 506, 542, 240, L"Furnace station (optional)");
    panelButton(gatherPageMask, L"Set craft stations", 754, 542, 302, GatherCraftApply, 36);

    // Console page.
    panelButton(console, L"Compatibility", 748, 206, 150, Doctor, 32);
    panelButton(console, L"Export report", 906, 206, 150, ExportReport, 32);
    panelButton(console, L"#help", 258, 248, 90, ChipHelp, 30);
    panelButton(console, L"#debug", 356, 248, 90, ChipDebug, 30);
    panelButton(console, L"#inv all", 454, 248, 110, ChipInv, 30);
    panelButton(console, L"#stop", 572, 248, 90, ChipStop, 30);
    panelButton(console, L"Clear view", 670, 248, 120, LogClear, 30);
    logBox = control(L"EDIT", L"No log entries yet.", ES_READONLY | WS_TABSTOP | ES_MULTILINE |
        ES_AUTOVSCROLL | ES_AUTOHSCROLL | WS_VSCROLL | WS_HSCROLL, 258, 290, 798, 268);
    SendMessageW(logBox, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont), FALSE);
    pageControls.push_back({logBox, console});

    commandBox = panelEdit(0, L"", 296, 623, 654, L"Type a command, e.g. #goto ~20 ~ ~");
    SendMessageW(commandBox, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont), FALSE);
    SendMessageW(commandBox, EM_SETLIMITTEXT, 4096, 0);
    SetWindowSubclass(commandBox, commandKeys, 1, 0);
    button(L"Send", 962, 623, 94, Send);
    switchPage(NavigationPage);
    SetTimer(window, 1, 100, nullptr);
}

void paintPanel(HWND hwnd) {
    PAINTSTRUCT paint;
    HDC dc = BeginPaint(hwnd, &paint);
    RECT client;
    GetClientRect(hwnd, &client);
    fill(dc, client, background);
    fill(dc, RECT{0, 0, px(railWidth), client.bottom}, sidebar);
    fill(dc, RECT{px(railWidth - 1), 0, px(railWidth), client.bottom}, border);
    fill(dc, rect(0, 0, railWidth, 3), accent);

    const auto label = [&](const std::wstring& text, int x, int y, int width, int height = 20) {
        drawText(dc, text, rect(x, y, width, height), smallFont, muted);
    };
    const auto card = [&](int x, int y, int w, int h) {
        roundBox(dc, rect(x, y, w, h), 10, surface, border);
    };
    const auto heading = [&](const wchar_t* text, int x, int y, int width) {
        fill(dc, rect(x, y + 5, 8, 8), accent);
        drawText(dc, text, rect(x + 16, y, width - 16, 20), headingFont, foreground);
    };

    if (panelLogoIcon) {
        const RECT iconRect = rect(16, 18, 44, 44);
        DrawIconEx(dc, iconRect.left, iconRect.top, panelLogoIcon, iconRect.right - iconRect.left,
                   iconRect.bottom - iconRect.top, 0, nullptr, DI_NORMAL);
    } else {
        roundBox(dc, rect(16, 18, 44, 44), 10, accentDark, accentDark);
        drawText(dc, L"B", rect(16, 18, 44, 44), valueFont, RGB(255, 255, 255), DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    }
    drawText(dc, L"BARITONE", rect(70, 20, 132, 22), boldFont, foreground);
    label(L"BEDROCK PANEL", 70, 43, 132);
    fill(dc, rect(16, 82, 180, 1), border);

    const auto connection = field("connection");
    const auto world = field("world");
    const auto version = field("version");
    const bool online = connection == "Connected" && !world.empty();
    const bool waiting = connection.empty() || connection == "Loading world";
    const auto connectionTitle = online ? L"Connected" : waiting ? L"Connecting" : L"Disconnected";
    const auto connectionColor = online ? success : waiting ? accent : danger;
    roundBox(dc, rect(16, 606, 180, 72), 10, inputBackground, border);
    roundBox(dc, rect(30, 624, 9, 9), 9, connectionColor, connectionColor);
    drawText(dc, connectionTitle, rect(47, 618, 140, 24), boldFont, connectionColor);
    label(version.empty() ? L"Minecraft Bedrock" : L"Baritone " + wide(version) + L" · " + wide(world), 30, 646, 156);

    drawText(dc, pageNames[selectedPage - NavigationPage], rect(contentX, 24, 500, 40), titleFont, foreground);
    fill(dc, rect(contentX, 84, contentWidth, 1), border);

    const auto stat = [&](int x, const wchar_t* name, std::string text, std::string detail) {
        card(x, 96, 202, 84);
        label(name, x + 16, 108, 170);
        drawText(dc, text.empty() ? L"—" : wide(text), rect(x + 16, 128, 170, 26), valueFont, foreground);
        label(wide(detail), x + 16, 156, 170);
    };
    const auto pos = field("position");
    const auto dimension = field("dimension");
    const auto queue = field("queue_progress");
    const auto latest = field("latest");
    stat(contentX, L"WORLD", world, dimension.empty() ? "No active world" : "Dimension " + dimension);
    stat(450, L"POSITION · X Y Z", pos, pos.empty() ? "Waiting for player" : "Player coordinates");
    stat(662, L"ACTIVITY", field("activity"), !latest.empty() ? latest : field("production") == "Running" ? "Production running" : "Nothing running");
    stat(874, L"TASK QUEUE", queue, field("queue").empty() ? "No queue" : field("queue"));
    unsigned done = 0, total = 0;
    char slash = 0;
    std::istringstream numbers(queue);
    if (numbers >> done >> slash >> total && slash == '/' && total > 0) {
        fill(dc, rect(890, 172, 170, 3), border);
        fill(dc, rect(890, 172, static_cast<int>(170ull * std::min(done, total) / total), 3), accent);
    }

    if (selectedPage == NavigationPage) {
        card(contentX, 196, halfWidth, 236);
        card(rightX, 196, halfWidth, 236);
        heading(L"DESTINATION", 258, 212, 342);
        heading(L"MINING", 685, 212, 342);
        label(L"X", 258, 242, 115);
        label(L"Y", 386, 242, 115);
        label(L"Z", 514, 242, 115);
        label(L"QUICK MOVE · 10 BLOCKS", 258, 356, 342);
        label(L"ITEM", 685, 242, 258);
        label(L"QTY", 953, 242, 103);
        label(L"QUICK MINE · ONE CLICK", 685, 310, 342);
        card(contentX, 448, contentWidth, 132);
        heading(L"QUICK ACTIONS", 258, 463, 500);
        label(L"Follow a player or fly to a column below.", 640, 465, 416);
    }
    if (selectedPage == SchematicsPage) {
        card(contentX, 196, halfWidth, 316);
        card(rightX, 196, halfWidth, 316);
        heading(L"PLACEMENT", 258, 212, 342);
        heading(L"TRANSFORM & TOOLS", 685, 212, 342);
        label(L"SCHEMATIC FILE", 258, 242, 342);
        label(L"ROTATION", 685, 242, 342);
        label(L"MIRROR", 685, 310, 342);
        label(L"BOT HELPERS", 685, 378, 342);
        card(contentX, 528, contentWidth, 52);
        fill(dc, rect(258, 549, 8, 8), accent);
        label(L"SCHEMATIC", 274, 544, 110);
        auto loaded = field("schematic");
        const auto hint = field("build_assistance");
        if (!hint.empty()) loaded = hint;
        if (loaded.empty()) loaded = "No schematic loaded";
        drawText(dc, wide(loaded), rect(390, 542, 660, 24), boldFont, foreground);
    }
    if (selectedPage == WorkflowsPage) {
        card(contentX, 196, contentWidth, 364);
        heading(L"PRODUCTION QUEUE", 258, 212, 500);
        label(L"Select a pending task to configure or remove it. Kind shortcuts reuse the Dashboard fields (coordinates, item, count, file).", 258, 238, 798);
        label(L"KIND / EXTRA ARGS", 258, 382, 400);
        label(L"TIMEOUT (S) / RETRIES", 258, 424, 400);
        const auto task = field("task_text");
        if (!task.empty()) drawText(dc, wide(std::string("Current: ") + task), rect(258, 562, 798, 18), smallFont, foreground);
        drawText(dc, L"Tip: run the queue, then watch the current task below. A failed step stops it — use “Explain failure”.", rect(258, 582, 798, 18), smallFont, muted);
    }
    if (selectedPage == SettingsPage) {
        card(contentX, 196, halfWidth, 316);
        card(rightX, 196, halfWidth, 316);
        heading(L"WORLD EDITING", 258, 212, 342);
        heading(L"BOT SETTINGS", 685, 212, 342);
        drawText(dc, L"Breaking blocks", rect(258, 250, 185, 22), boldFont, foreground);
        label(L"Allow the bot to break blocks", 258, 274, 185);
        drawText(dc, L"Placing blocks", rect(258, 314, 185, 22), boldFont, foreground);
        label(L"Allow the bot to place blocks", 258, 338, 185);
        label(L"PLACING IN FLUIDS", 258, 378, 342);
        label(L"Breaking / placing apply to every process.", 258, 452, 342);
        label(L"Toggle buttons apply immediately in Minecraft.", 685, 484, 342);
        card(contentX, 528, contentWidth, 52);
        fill(dc, rect(258, 549, 8, 8), danger);
        drawText(dc, L"DANGER ZONE", rect(274, 544, 200, 20), headingFont, danger);
    }
    if (selectedPage == ConsolePage) {
        card(contentX, 196, contentWidth, 380);
        heading(L"ACTIVITY LOG", 258, 212, 460);
    }
    if (selectedPage == CommandsPage) {
        card(contentX, 196, contentWidth, 380);
        heading(L"COMMANDS", 258, 204, 300);
        label(L"Double-click a row (or use the buttons) to fill the command bar.", 640, 206, 416);
        label(L"SEARCH", 258, 214, 300);
    }
    if (selectedPage == FeaturesPage) {
        card(contentX, 196, halfWidth, 316);
        card(rightX, 196, halfWidth, 316);
        heading(L"AUTO TOOL & EAT", 258, 212, 342);
        heading(L"WATER BUCKET CLUTCH", 685, 212, 342);
        drawText(dc, L"Manual auto tool", rect(258, 256, 185, 22), boldFont, foreground);
        label(L"Switches to the fastest tool when you mine by hand", 258, 278, 185);
        drawText(dc, L"Switch back", rect(258, 312, 185, 22), boldFont, foreground);
        label(L"Return to your slot a few ticks after stopping", 258, 334, 185);
        drawText(dc, L"Auto eat", rect(258, 368, 185, 22), boldFont, foreground);
        label(L"Eats the most filling safe food when hungry", 258, 390, 185);
        label(L"EAT BELOW THIS FOOD LEVEL", 258, 404, 360);
        drawText(dc, L"Panel auto-update", rect(258, 480, 185, 22), boldFont, foreground);
        label(L"Check GitHub for a newer release every 6 hours", 258, 502, 185);
        drawText(dc, L"Entity outlines", rect(258, 528, 185, 22), boldFont, foreground);
        drawText(dc, L"Structure finder", rect(258, 566, 185, 22), boldFont, foreground);
        drawText(dc, L"Water clutch", rect(685, 256, 185, 22), boldFont, foreground);
        label(L"Place water just before landing and scoop it back", 685, 278, 185);
        drawText(dc, L"Pick the water back up", rect(685, 312, 185, 22), boldFont, foreground);
        label(L"After landing, wait the pickup time below", 685, 334, 185);
        label(L"MINIMUM FALL (BLOCKS)", 685, 348, 360);
        label(L"PICKUP WAIT AFTER LANDING (SECONDS)", 685, 404, 360);
    }
    if (selectedPage == GatherPage) {
        card(contentX, 196, contentWidth, 392);
        heading(L"GATHER MATERIALS", 258, 204, 300);
        const auto gatherStatus = field("gather_status");
        drawText(dc, wide(gatherStatus.empty() ? "Idle" : gatherStatus), rect(600, 204, 456, 20), boldFont, foreground);
        label(L"DEPOSIT CHESTS (registered names, space separated)", 258, 216, 500);
        label(L"MATERIALS - untick a material to exclude it", 258, 254, 500);
        label(L"CRAFT STATIONS (for #gather craft)", 258, 526, 500);
    }

    card(contentX, 606, contentWidth, 68);
    drawText(dc, L">#", rect(258, 624, 34, 32), monoFont, accent, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    if (!panelMessage.empty())
        drawText(dc, wide(panelMessage), rect(contentX + 5, 584, contentWidth - 10, 18), smallFont, danger);
    EndPaint(hwnd, &paint);
}

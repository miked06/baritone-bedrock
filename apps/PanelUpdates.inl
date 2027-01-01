// PanelUpdates: layout scaling, borderless fullscreen, the Commands/Features/
// Gather pages' logic, the built-in injector and GitHub auto-update.
// (System headers are included at the top of ControlPanel.cpp: this file is
// included inside the anonymous namespace.)

// ------------------------------------------------------------ layout scale

void applyLayoutScale() {
    if (!mainPanelWindow) return;
    RECT client{};
    GetClientRect(mainPanelWindow, &client);
    const double designW = panelWidth * (dpi / 96.0);
    const double designH = panelHeight * (dpi / 96.0);
    if (designW <= 0 || designH <= 0) return;
    const double sx = static_cast<double>(client.right - client.left) / designW;
    const double sy = static_cast<double>(client.bottom - client.top) / designH;
    const double next = std::clamp(std::min(sx, sy), 0.6, 3.0);
    const bool fontsChanged = std::abs(next - uiScale) > 0.03;
    uiScale = next;
    if (fontsChanged) {
        destroyFonts();
        createFonts();
        for (const auto& entry : layoutControls)
            SendMessageW(entry.hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        if (logBox) SendMessageW(logBox, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont), TRUE);
        if (commandBox) SendMessageW(commandBox, WM_SETFONT, reinterpret_cast<WPARAM>(monoFont), TRUE);
    }
    if (layoutControls.empty()) return;
    HDWP defer = BeginDeferWindowPos(static_cast<int>(layoutControls.size()));
    for (const auto& entry : layoutControls)
        defer = DeferWindowPos(defer, entry.hwnd, nullptr, px(entry.x), px(entry.y), px(entry.w), px(entry.h),
                               SWP_NOZORDER | SWP_NOACTIVATE);
    EndDeferWindowPos(defer);
    InvalidateRect(mainPanelWindow, nullptr, FALSE);
}

// --------------------------------------------------------------- fullscreen

bool panelFullscreen = false;
WINDOWPLACEMENT panelPlacement{sizeof(WINDOWPLACEMENT)};

void togglePanelFullscreen() {
    if (!panelFullscreen) {
        GetWindowPlacement(window, &panelPlacement);
        HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) return;
        SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP | WS_CLIPCHILDREN);
        SetWindowPos(window, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top,
                     info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        panelFullscreen = true;
    } else {
        SetWindowLongPtrW(window, GWL_STYLE,
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME |
                              WS_CLIPCHILDREN);
        SetWindowPlacement(window, &panelPlacement);
        panelFullscreen = false;
    }
    applyLayoutScale();
}

// ----------------------------------------------------------------- panel.ini

std::filesystem::path panelDataDir() {
    wchar_t buffer[32768]{};
    std::filesystem::path dir;
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, 32768))
        dir = std::filesystem::path(buffer) / L"BaritoneBedrock";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}

std::string iniGet(const std::string& key, const std::string& fallback = {}) {
    std::ifstream in(panelDataDir() / "panel.ini");
    std::string line;
    while (std::getline(in, line))
        if (const auto eq = line.find('='); eq != std::string::npos && line.substr(0, eq) == key) return line.substr(eq + 1);
    return fallback;
}

void iniSet(const std::string& key, const std::string& value) {
    const auto file = panelDataDir() / "panel.ini";
    std::map<std::string, std::string> entries;
    {
        std::ifstream in(file);
        std::string line;
        while (std::getline(in, line))
            if (const auto eq = line.find('='); eq != std::string::npos) entries[line.substr(0, eq)] = line.substr(eq + 1);
    }
    entries[key] = value;
    std::ofstream out(file, std::ios::trunc);
    for (const auto& [name, entryValue] : entries) out << name << '=' << entryValue << '\n';
}

std::filesystem::path panelExePath() {
    wchar_t buffer[32768]{};
    GetModuleFileNameW(nullptr, buffer, 32768);
    return buffer;
}

long long unixNow() { return static_cast<long long>(std::time(nullptr)); }

// ----------------------------------------------------------------- WinHTTP

bool httpGetText(const wchar_t* url, std::string& out) {
    HINTERNET session = WinHttpOpen(L"BaritoneBedrock-ControlPanel/1.13.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    bool ok = false;
    HINTERNET connect = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", url, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (request) {
        WinHttpAddRequestHeaders(request, L"Accept: application/vnd.github+json\r\nUser-Agent: BaritoneBedrock-ControlPanel/1.13.0\r\n", -1, WINHTTP_ADDREQ_FLAG_ADD);
        if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                ok = true;
                DWORD available = 0;
                while (WinHttpQueryDataAvailable(request, &available) && available) {
                    std::string chunk(available, '\0');
                    DWORD read = 0;
                    if (!WinHttpReadData(request, chunk.data(), available, &read)) { ok = false; break; }
                    chunk.resize(read);
                    out += chunk;
                }
            }
        }
        WinHttpCloseHandle(request);
    }
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return ok;
}

bool httpDownload(const std::string& urlUtf8, const std::filesystem::path& target) {
    const std::wstring url = wide(urlUtf8);
    const std::wstring hostPath = url.starts_with(L"https://") ? url.substr(8) : url;
    const auto slash = hostPath.find('/');
    if (slash == std::wstring::npos) return false;
    HINTERNET session = WinHttpOpen(L"BaritoneBedrock-ControlPanel/1.13.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    bool ok = false;
    HINTERNET connect = WinHttpConnect(session, hostPath.substr(0, slash).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", hostPath.substr(slash).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
    if (request) {
        WinHttpAddRequestHeaders(request, L"User-Agent: BaritoneBedrock-ControlPanel/1.13.0\r\n", -1, WINHTTP_ADDREQ_FLAG_ADD);
        if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr)) {
            std::ofstream file(target, std::ios::binary | std::ios::trunc);
            ok = static_cast<bool>(file);
            DWORD available = 0;
            while (ok && WinHttpQueryDataAvailable(request, &available) && available) {
                std::vector<char> chunk(available);
                DWORD read = 0;
                if (!WinHttpReadData(request, chunk.data(), available, &read)) { ok = false; break; }
                file.write(chunk.data(), read);
            }
            ok = ok && static_cast<bool>(file);
        }
        WinHttpCloseHandle(request);
    }
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return ok;
}

std::string jsonStringField(const std::string& json, const std::string& field, std::size_t startAt = 0) {
    // GitHub's API returns minified JSON ("tag_name":"v1.13.1", no spaces), so
    // tolerate optional whitespace around the colon.
    const std::string needle = "\"" + field + "\"";
    const auto at = json.find(needle, startAt);
    if (at == std::string::npos) return {};
    const auto colon = json.find(':', at + needle.size());
    if (colon == std::string::npos) return {};
    std::size_t begin = colon + 1;
    while (begin < json.size() && (json[begin] == ' ' || json[begin] == '\t')) ++begin;
    if (begin >= json.size() || json[begin] != '"') return {};
    ++begin;
    std::string out;
    for (std::size_t i = begin; i < json.size(); ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            out += json[++i];
        } else if (json[i] == '"') {
            return out;
        } else {
            out += json[i];
        }
    }
    return {};
}

int compareVersions(std::string_view a, std::string_view b) {
    const auto parts = [](std::string_view version) {
        std::vector<int> out;
        std::size_t start = 0;
        while (start <= version.size()) {
            const auto dot = version.find('.', start);
            const auto piece = version.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
            int value = 0;
            for (char c : piece) {
                if (c < '0' || c > '9') break;
                value = value * 10 + (c - '0');
            }
            out.push_back(value);
            if (dot == std::string_view::npos) break;
            start = dot + 1;
        }
        return out;
    };
    const auto left = parts(a), right = parts(b);
    for (std::size_t i = 0; i < std::max(left.size(), right.size()); ++i) {
        const int l = i < left.size() ? left[i] : 0, r = i < right.size() ? right[i] : 0;
        if (l != r) return l < r ? -1 : 1;
    }
    return 0;
}

struct ReleaseAssets {
    std::string tag;
    std::map<std::string, std::string> downloads;  // asset name -> browser_download_url
};

bool fetchLatestRelease(ReleaseAssets& out) {
    std::string json;
    if (!httpGetText(L"/repos/miked06/baritone-bedrock/releases/latest", json)) return false;
    out.tag = jsonStringField(json, "tag_name");
    if (out.tag.starts_with('v')) out.tag.erase(out.tag.begin());
    for (const char* asset : {"BaritoneControlPanel.exe", "BaritoneBedrock.dll", "BaritoneBedrock.pdb"}) {
        // Find this asset's object by its "name" value, then take the
        // browser_download_url that follows it inside the same object.
        std::size_t at = 0;
        while (true) {
            const std::size_t nameAt = json.find("\"name\"", at);
            if (nameAt == std::string::npos) break;
            // Reuse the tolerant field reader from this position: temporarily
            // search from nameAt by extracting the value at the colon.
            const auto colon = json.find(':', nameAt + 6);
            std::string value;
            if (colon != std::string::npos) {
                std::size_t begin = colon + 1;
                while (begin < json.size() && (json[begin] == ' ' || json[begin] == '\t')) ++begin;
                if (begin < json.size() && json[begin] == '"') {
                    const auto end = json.find('"', begin + 1);
                    if (end != std::string::npos) value = json.substr(begin + 1, end - begin - 1);
                }
            }
            if (value == asset) {
                const std::string url = jsonStringField(json, "browser_download_url", nameAt);
                if (!url.empty()) out.downloads[asset] = url;
                break;
            }
            at = nameAt + 6;
        }
    }
    return !out.tag.empty();
}

// ---------------------------------------------------------------- auto-update

struct UpdateOutcome {
    bool ok = false;
    bool newer = false;
    bool manual = false;
    std::string version;
    std::string error;
    std::filesystem::path downloadDir;
};

std::future<UpdateOutcome> updateJob;
bool updateJobManual = false;
ULONGLONG lastUpdatePollMs = 0;
bool autoUpdateCheckedOnce = false;

UpdateOutcome runUpdateCheck(bool manual) {
    UpdateOutcome outcome;
    outcome.manual = manual;
    ReleaseAssets release;
    if (!fetchLatestRelease(release)) {
        outcome.error = "Update check failed (GitHub unreachable)";
        return outcome;
    }
    outcome.ok = true;
    outcome.version = release.tag;
    outcome.newer = compareVersions(release.tag, kPanelVersion) > 0;
    if (!outcome.newer) return outcome;
    const auto dir = panelDataDir() / "update";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    outcome.downloadDir = dir;
    for (const char* asset : {"BaritoneControlPanel.exe", "BaritoneBedrock.dll", "BaritoneBedrock.pdb"}) {
        const auto found = release.downloads.find(asset);
        if (found == release.downloads.end()) continue;  // optional assets may be absent
        if (!httpDownload(found->second, dir / asset)) {
            outcome.ok = false;
            outcome.error = std::string("Downloading ") + asset + " failed";
            outcome.newer = false;
            return outcome;
        }
    }
    return outcome;
}

void applyUpdateAndRestart(const UpdateOutcome& outcome) {
    const auto& dir = outcome.downloadDir;
    std::error_code ec;
    const auto exe = panelExePath();
    const auto downloadedExe = dir / "BaritoneControlPanel.exe";
    if (std::filesystem::exists(downloadedExe, ec)) {
        // The running panel renames aside first, then the new copy takes its place.
        auto aside = exe; aside += L".old";
        std::filesystem::remove(aside, ec);
        ec.clear();
        std::filesystem::rename(exe, aside, ec);
        if (!ec) std::filesystem::copy_file(downloadedExe, exe, std::filesystem::copy_options::overwrite_existing, ec);
    }
    std::filesystem::path dllTarget = iniGet("dll_path").empty() ? std::filesystem::path{} : iniGet("dll_path");
    if (dllTarget.empty() || !std::filesystem::exists(dllTarget, ec)) dllTarget = exe.parent_path() / L"BaritoneBedrock.dll";
    const auto downloadedDll = dir / "BaritoneBedrock.dll";
    if (std::filesystem::exists(downloadedDll, ec)) {
        auto aside = dllTarget; aside += L".old";
        std::filesystem::remove(aside, ec);
        ec.clear();
        if (std::filesystem::exists(dllTarget, ec)) std::filesystem::rename(dllTarget, aside, ec);
        ec.clear();
        std::filesystem::copy_file(downloadedDll, dllTarget, std::filesystem::copy_options::overwrite_existing, ec);
        iniSet("dll_path", dllTarget.string());
    }
    const auto downloadedPdb = dir / "BaritoneBedrock.pdb";
    if (std::filesystem::exists(downloadedPdb, ec)) {
        auto pdbTarget = dllTarget;
        pdbTarget.replace_extension(L".pdb");
        std::filesystem::copy_file(downloadedPdb, pdbTarget, std::filesystem::copy_options::overwrite_existing, ec);
    }
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (CreateProcessW(exe.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, exe.parent_path().c_str(), &startup, &process)) {
        CloseHandle(process.hProcess);
        CloseHandle(process.hThread);
    }
    PostMessageW(window, WM_CLOSE, 0, 0);
}

void startUpdateCheck(bool manual) {
    if (updateJob.valid()) return;
    updateJobManual = manual;
    panelMessage = "Checking for updates...";
    InvalidateRect(window, nullptr, FALSE);
    updateJob = std::async(std::launch::async, [manual] { return runUpdateCheck(manual); });
}

void pollUpdateJob() {
    if (!updateJob.valid() || updateJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    auto outcome = updateJob.get();
    lastUpdatePollMs = GetTickCount64();
    iniSet("last_update_check", std::to_string(unixNow()));
    if (!outcome.ok) {
        panelMessage = outcome.error;
    } else if (!outcome.newer) {
        panelMessage = "Panel is up to date (" + std::string(kPanelVersion) + ")";
    } else {
        panelMessage = "Updating panel to " + outcome.version + "...";
        InvalidateRect(window, nullptr, FALSE);
        applyUpdateAndRestart(outcome);
        return;
    }
    InvalidateRect(window, nullptr, FALSE);
}

void maybePeriodicUpdateCheck() {
    const ULONGLONG now = GetTickCount64();
    if (updateJob.valid()) return;
    if (!autoUpdateCheckedOnce) {
        autoUpdateCheckedOnce = true;
        lastUpdatePollMs = now;
        if (iniGet("auto_update", "1") != "0") startUpdateCheck(false);
        return;
    }
    if (iniGet("auto_update", "1") == "0") return;
    if (now - lastUpdatePollMs > 6ull * 60 * 60 * 1000) startUpdateCheck(false);
}

// ------------------------------------------------------------------ injector

std::filesystem::path newestDll(std::error_code& ec) {
    std::filesystem::path best;
    std::filesystem::file_time_type bestTime{};
    const auto consider = [&](const std::filesystem::path& candidate) {
        if (!std::filesystem::is_regular_file(candidate, ec)) return;
        const auto when = std::filesystem::last_write_time(candidate, ec);
        if (ec) return;
        if (best.empty() || when > bestTime) {
            best = candidate;
            bestTime = when;
        }
    };
    const std::string remembered = iniGet("dll_path");
    if (!remembered.empty()) consider(remembered);
    consider(panelExePath().parent_path() / L"BaritoneBedrock.dll");
    wchar_t documents[32768]{};
    if (SHGetFolderPathW(nullptr, CSIDL_PERSONAL, nullptr, 0, documents) == S_OK) {
        const auto root = std::filesystem::path(documents) / L"baritone-re";
        int visited = 0;
        for (std::filesystem::recursive_directory_iterator it(root, std::filesystem::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            if (++visited > 20000) break;
            const auto relative = std::filesystem::relative(it->path(), root, ec);
            if (!ec && relative.begin() != relative.end() &&
                std::distance(relative.begin(), relative.end()) > 6) {
                it.disable_recursion_pending();
                continue;
            }
            if (it->path().filename() == L"BaritoneBedrock.dll") consider(it->path());
        }
    }
    return best;
}

bool injectDllFile(const std::filesystem::path& dll, DWORD pid, std::string& error) {
    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!process) {
        error = "Could not open Minecraft (access denied?)";
        return false;
    }
    bool ok = false;
    void* remote = nullptr;
    HANDLE thread = nullptr;
    const std::wstring path = dll.wstring();
    remote = VirtualAllocEx(process, nullptr, (path.size() + 1) * sizeof(wchar_t), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote && WriteProcessMemory(process, remote, path.c_str(), (path.size() + 1) * sizeof(wchar_t), nullptr)) {
        const auto loadLibrary = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));
        thread = loadLibrary ? CreateRemoteThread(process, nullptr, 0, loadLibrary, remote, 0, nullptr) : nullptr;
        if (thread) {
            ok = WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0;
            DWORD code = 0;
            if (ok && GetExitCodeThread(thread, &code)) ok = code != 0;
        }
    }
    if (thread) CloseHandle(thread);
    if (remote) VirtualFreeEx(process, remote, 0, MEM_RELEASE);
    CloseHandle(process);
    if (!ok) error = "LoadLibrary in Minecraft failed";
    return ok;
}

std::string runInjectJob(bool reload) {
    const DWORD pid = findMinecraft();
    if (!pid) return "Minecraft is not running";
    if (reload) {
        (void)transact(pid, "#unload", false);
        Sleep(2500);
    }
    std::error_code ec;
    auto source = newestDll(ec);
    const auto injectDir = panelDataDir() / "inject";
    std::filesystem::create_directories(injectDir, ec);
    if (source.empty()) {
        // No installed build anywhere: fetch the latest release DLL.
        ReleaseAssets release;
        if (!fetchLatestRelease(release)) return "No BaritoneBedrock.dll found and the release download failed";
        const auto found = release.downloads.find("BaritoneBedrock.dll");
        if (found == release.downloads.end()) return "No BaritoneBedrock.dll found and the release download failed";
        source = injectDir / L"BaritoneBedrock.dll";
        if (!httpDownload(found->second, source)) return "Downloading BaritoneBedrock.dll failed";
    }
    const auto copyName = L"BaritoneBedrock-" + std::to_wstring(GetTickCount64()) + L".dll";
    const auto copy = injectDir / copyName;
    std::filesystem::copy_file(source, copy, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) return "Could not copy the DLL to the private inject folder";
    std::string error;
    if (!injectDllFile(copy, pid, error)) return error;
    iniSet("dll_path", source.string());
    return "Injected " + source.filename().string();
}

std::future<std::string> injectJob;

void startInject(bool reload) {
    if (injectJob.valid()) return;
    panelMessage = reload ? "Reloading DLL (unloading and injecting the newest build)..." : "Injecting...";
    InvalidateRect(window, nullptr, FALSE);
    injectJob = std::async(std::launch::async, [reload] { return runInjectJob(reload); });
}

void pollInjectJob() {
    if (!injectJob.valid() || injectJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    panelMessage = injectJob.get();
    InvalidateRect(window, nullptr, FALSE);
}

// ------------------------------------------------------------- Commands page

std::vector<const PanelCommand*> cmdFiltered;
int cmdPageIndex = 0;
constexpr std::size_t kCommandsPerPage = 10;

const PanelCommand* selectedPanelCommand() {
    if (!cmdListBox) return nullptr;
    const int selection = static_cast<int>(SendMessageW(cmdListBox, LB_GETCURSEL, 0, 0));
    if (selection < LB_ERR) {
        const std::size_t index = static_cast<std::size_t>(cmdPageIndex) * kCommandsPerPage + static_cast<std::size_t>(selection);
        if (index < cmdFiltered.size()) return cmdFiltered[index];
    }
    return nullptr;
}

void rebuildCommandList() {
    if (!cmdListBox) return;
    std::wstring needle = cmdSearchBox ? value(cmdSearchBox) : L"";
    for (auto& ch : needle) ch = static_cast<wchar_t>(std::towlower(ch));
    cmdFiltered.clear();
    for (const auto& command : panelCommands) {
        if (needle.empty()) {
            cmdFiltered.push_back(&command);
            continue;
        }
        const auto haystack = [&] {
            std::wstring text = wide(command.name) + L" " + wide(command.usage) + L" " + wide(command.description);
            for (auto& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
            return text;
        }();
        if (haystack.find(needle) != std::wstring::npos) cmdFiltered.push_back(&command);
    }
    const int pages = std::max(1, static_cast<int>((cmdFiltered.size() + kCommandsPerPage - 1) / kCommandsPerPage));
    cmdPageIndex = std::clamp(cmdPageIndex, 0, pages - 1);
    SendMessageW(cmdListBox, LB_RESETCONTENT, 0, 0);
    const std::size_t begin = static_cast<std::size_t>(cmdPageIndex) * kCommandsPerPage;
    const std::size_t end = std::min(cmdFiltered.size(), begin + kCommandsPerPage);
    for (std::size_t i = begin; i < end; ++i) {
        const auto& command = *cmdFiltered[i];
        const std::wstring line = L"#" + wide(command.name) + L"   " + wide(command.usage);
        SendMessageW(cmdListBox, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
    }
    if (cmdPageLabel)
        SetWindowTextW(cmdPageLabel,
                       std::format(L"Page {} of {} ({} commands)", cmdPageIndex + 1, pages, cmdFiltered.size()).c_str());
}

void putSelectedInCommandBar() {
    const auto* command = selectedPanelCommand();
    if (!command) {
        panelMessage = "Select a command first";
        InvalidateRect(window, nullptr, FALSE);
        return;
    }
    SetWindowTextW(commandBox, (L"#" + wide(command->name) + L" ").c_str());
    SetFocus(commandBox);
    SendMessageW(commandBox, EM_SETSEL, GetWindowTextLengthW(commandBox), GetWindowTextLengthW(commandBox));
}

// ---------------------------------------------------------------- Features page

void setToggleText(HWND buttonControl, const std::string& state) {
    if (!buttonControl) return;
    const wchar_t* text = state == "true" ? L"ON" : L"OFF";
    if (value(buttonControl) != text) SetWindowTextW(buttonControl, text);
}

void syncFeatureButtons() {
    setToggleText(featToolBtn, field("manual_auto_tool"));
    setToggleText(featSwitchBackBtn, field("manual_auto_tool_switch_back"));
    setToggleText(featEatBtn, field("auto_eat"));
    setToggleText(featClutchBtn, field("auto_water_clutch"));
    setToggleText(featPickupBtn, field("water_clutch_pickup"));
    setToggleText(featEntitiesBtn, field("render_entities"));
    setToggleText(featStructureBtn, field("structure_finder"));
    setToggleText(autoUpdateBtn, iniGet("auto_update", "1") == "0" ? "false" : "true");
    if (settingsAutoUpdateBtn)
        SetWindowTextW(settingsAutoUpdateBtn, iniGet("auto_update", "1") == "0" ? L"Panel auto-update  OFF" : L"Panel auto-update  ON");
    if (breakToggleBtn) SetWindowTextW(breakToggleBtn, field("allowBreak") == "true" ? L"Breaking  ON" : L"Breaking  OFF");
    if (placeToggleBtn) SetWindowTextW(placeToggleBtn, field("allowPlace") == "true" ? L"Placing  ON" : L"Placing  OFF");
}

void toggleSetting(HWND buttonControl, const char* setting, const std::string& current) {
    (void)buttonControl;
    send(std::string("#set ") + setting + (current == "true" ? " false" : " true"));
}

// ----------------------------------------------------------------- Queue editor

std::string lastQueueSnapshot;
std::vector<std::tuple<int, std::string, std::string, std::string, std::string>> queueRows;

std::string queueUnescape(const std::string& value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size()) out.push_back(value[++i]);
        else out.push_back(value[i]);
    }
    return out;
}

std::vector<std::string> queueSplit(const std::string& text, char separator) {
    std::vector<std::string> parts;
    std::string current;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) { current += text[i]; current += text[i + 1]; ++i; continue; }
        if (text[i] == separator) { parts.push_back(current); current.clear(); continue; }
        current += text[i];
    }
    parts.push_back(current);
    return parts;
}

void initQueueListView() {
    if (!queueListView) return;
    static bool initialized = false;
    if (initialized) return;
    initialized = true;
    ListView_SetExtendedListViewStyle(queueListView, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    const auto column = [&](int index, const wchar_t* title, int width) {
        LVCOLUMNW info{};
        info.mask = LVCF_TEXT | LVCF_WIDTH;
        info.pszText = const_cast<wchar_t*>(title);
        info.cx = px(width);
        ListView_InsertColumn(queueListView, index, &info);
    };
    column(0, L"#", 34);
    column(1, L"Status", 86);
    column(2, L"Task", 384);
    column(3, L"Attempts", 118);
    column(4, L"Detail", 176);
}

void populateQueueList() {
    if (!queueListView) return;
    const std::string snapshot = field("task_queue");
    if (snapshot == lastQueueSnapshot && !queueRows.empty()) return;
    lastQueueSnapshot = snapshot;
    queueRows.clear();
    queueSelected = -1;
    ListView_DeleteAllItems(queueListView);
    if (snapshot.empty()) return;
    int row = 0;
    for (const auto& entry : queueSplit(snapshot, ';')) {
        if (entry.empty()) continue;
        const auto parts = queueSplit(entry, '|');
        if (parts.size() < 3) continue;
        const int index = std::atoi(parts[0].c_str());
        const std::string& status = parts[1];
        const std::string kind = queueUnescape(parts[2]);
        std::string args;
        std::string attempts, detail;
        for (std::size_t i = 3; i < parts.size(); ++i) {
            const std::string part = queueUnescape(parts[i]);
            if (part.starts_with("attempts=") || part.starts_with("retries=") || part.starts_with("timeout=")) {
                if (!attempts.empty()) attempts += " ";
                attempts += part;
            } else if (part.starts_with("reason=")) {
                detail = part.substr(7);
            } else {
                if (!args.empty()) args += " ";
                args += part;
            }
        }
        const std::string text = kind + (args.empty() ? "" : " " + args);
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = row;
        const std::wstring indexText = std::to_wstring(index);
        item.pszText = const_cast<wchar_t*>(indexText.c_str());
        ListView_InsertItem(queueListView, &item);
        ListView_SetItemText(queueListView, row, 1, const_cast<wchar_t*>(wide(status).c_str()));
        ListView_SetItemText(queueListView, row, 2, const_cast<wchar_t*>(wide(text).c_str()));
        ListView_SetItemText(queueListView, row, 3, const_cast<wchar_t*>(wide(attempts).c_str()));
        ListView_SetItemText(queueListView, row, 4, const_cast<wchar_t*>(wide(detail).c_str()));
        queueRows.push_back({index, status, kind, args, detail});
        ++row;
    }
    if (!queueRows.empty()) {
        ListView_SetItemState(queueListView, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        queueSelected = std::get<0>(queueRows[0]);
    }
}

void handleQueueSelection(NMHDR* header) {
    auto* change = reinterpret_cast<NMLISTVIEW*>(header);
    if (!(change->uChanged & LVIF_STATE) || !(change->uNewState & LVIS_SELECTED)) return;
    const int row = change->iItem;
    if (row < 0 || static_cast<std::size_t>(row) >= queueRows.size()) return;
    queueSelected = std::get<0>(queueRows[static_cast<std::size_t>(row)]);
    const std::string& kind = std::get<2>(queueRows[static_cast<std::size_t>(row)]);
    const std::string& args = std::get<3>(queueRows[static_cast<std::size_t>(row)]);
    if (queueKindEdit) SetWindowTextW(queueKindEdit, wide(kind).c_str());
    if (queueArgsEdit) SetWindowTextW(queueArgsEdit, wide(args).c_str());
}

// ----------------------------------------------------------------- Gather page

std::string lastGatherStatus;

struct GatherRow {
    std::string item;
    bool excluded = false;
};
std::vector<GatherRow> gatherRows;

std::string stateWord(const std::string& code) {
    if (code == "NEEDSCRAFT") return "Needs crafting";
    if (code == "CANTCRAFT") return "Can't craft";
    if (code == "DONE") return "Done";
    if (code == "CRAFTING") return "Crafting";
    if (code == "TIMEOUT") return "Timed out";
    if (code == "SKIPPED") return "Skipped";
    if (code == "EXCLUDED") return "Excluded";
    return "Gathering";
}

bool parseGatherMaterials(const std::string& text, std::vector<std::tuple<std::string, std::string, std::string, bool>>& rows) {
    rows.clear();
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = text.find(';', start);
        const std::string piece = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        start = end == std::string::npos ? text.size() : end + 1;
        const auto lastColon = piece.rfind(':');
        if (lastColon == std::string::npos) return false;
        const std::string excluded = piece.substr(lastColon + 1);
        const auto stateColon = piece.rfind(':', lastColon - 1);
        if (stateColon == std::string::npos) return false;
        const std::string code = piece.substr(stateColon + 1, lastColon - stateColon - 1);
        const auto slash = piece.rfind('/', stateColon);
        if (slash == std::string::npos || slash < 1) return false;
        const auto itemColon = piece.rfind(':', slash - 1);
        if (itemColon == std::string::npos) return false;
        const std::string item = piece.substr(0, itemColon);
        const std::string haveNeed = piece.substr(itemColon + 1, slash - itemColon - 1) + "/" +
                                     piece.substr(slash + 1, stateColon - slash - 1);
        rows.push_back({item, haveNeed, stateWord(code), excluded == "1"});
    }
    return true;
}

void populateGatherList() {
    if (!gatherListView) return;
    const std::string status = field("gather_materials");
    if (status == lastGatherStatus && !gatherRows.empty()) return;
    lastGatherStatus = status;
    gatherRows.clear();
    ListView_DeleteAllItems(gatherListView);
    if (status.empty()) return;
    std::vector<std::tuple<std::string, std::string, std::string, bool>> parsed;
    if (!parseGatherMaterials(status, parsed)) return;
    int row = 0;
    for (auto& [item, counts, state, excluded] : parsed) {
        LVITEMW entry{};
        entry.mask = LVIF_TEXT;
        entry.iItem = row;
        const std::wstring itemWide = wide(item);
        entry.pszText = const_cast<wchar_t*>(itemWide.c_str());
        ListView_InsertItem(gatherListView, &entry);
        ListView_SetItemText(gatherListView, row, 1, const_cast<wchar_t*>(wide(counts).c_str()));
        ListView_SetItemText(gatherListView, row, 2, const_cast<wchar_t*>(wide(state).c_str()));
        ListView_SetCheckState(gatherListView, row, !excluded);
        gatherRows.push_back({item, excluded});
        ++row;
    }
}

void initGatherListView() {
    if (!gatherListView) return;
    static bool initialized = false;
    if (initialized) return;
    initialized = true;
    ListView_SetExtendedListViewStyle(gatherListView, LVS_EX_FULLROWSELECT | LVS_EX_CHECKBOXES);
    const auto column = [&](int index, const wchar_t* title, int width) {
        LVCOLUMNW info{};
        info.mask = LVCF_TEXT | LVCF_WIDTH;
        info.pszText = const_cast<wchar_t*>(title);
        info.cx = px(width);
        ListView_InsertColumn(gatherListView, index, &info);
    };
    column(0, L"Material", 320);
    column(1, L"Collected / needed", 200);
    column(2, L"State", 260);
}

void startGatherFromPanel(bool remaining) {
    std::string command = remaining ? "#gather remaining" : "#gather full";
    const std::string chests = utf8(value(gatherChestsEdit));
    if (!chests.empty()) command += " " + chests;
    send(std::move(command));
}

void handleGatherNotification(NMHDR* header) {
    auto* click = reinterpret_cast<NMITEMACTIVATE*>(header);
    if (click->hdr.code != NM_CLICK || click->iItem < 0) return;
    POINT point = click->ptAction;
    RECT bounds{};
    if (!ListView_GetItemRect(gatherListView, click->iItem, &bounds, LVIR_BOUNDS)) return;
    ScreenToClient(gatherListView, &point);
    if (point.x - bounds.left > px(26)) return;  // only the checkbox toggles exclusion
    const std::size_t row = static_cast<std::size_t>(click->iItem);
    if (row >= gatherRows.size()) return;
    const bool nowChecked = !ListView_GetCheckState(gatherListView, static_cast<int>(row));
    ListView_SetCheckState(gatherListView, static_cast<int>(row), nowChecked);
    gatherRows[row].excluded = !nowChecked;
    send(std::string(nowChecked ? "#gather include " : "#gather exclude ") + gatherRows[row].item);
    lastGatherStatus.clear();  // refresh from the next status reply
}

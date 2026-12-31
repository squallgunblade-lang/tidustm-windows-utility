#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <restartmanager.h>
#include <tlhelp32.h>
#include <algorithm>
#include <atomic>
#include <cwctype>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kWindowClass[] = L"SbloccaCartellaWindow";
constexpr wchar_t kRenameClass[] = L"SbloccaCartellaRename";
constexpr UINT WM_APP_SCAN_DONE = WM_APP + 1;
constexpr UINT WM_APP_START_SCAN = WM_APP + 2;

enum ControlId {
    IDC_PATH = 1001,
    IDC_BROWSE,
    IDC_ANALYZE,
    IDC_RECURSIVE,
    IDC_STATUS,
    IDC_PROGRESS,
    IDC_LIST,
    IDC_CLOSE_NORMAL,
    IDC_TERMINATE_SELECTED,
    IDC_TERMINATE_ALL,
    IDC_REFRESH,
    IDC_RENAME,
    IDC_RECYCLE,
    IDC_OPEN_FOLDER,
    IDC_CONTEXT_MENU,
    IDC_ADMIN,
    IDC_CANCEL_SCAN,
    IDC_TITLE,
    IDC_SUBTITLE,
    IDC_PATH_LABEL,
    IDC_FOOTER,
    IDC_RENAME_EDIT = 2001,
    IDC_RENAME_OK,
    IDC_RENAME_CANCEL
};

constexpr UINT_PTR TIMER_PROGRESS = 1;
constexpr UINT_PTR TIMER_RESCAN = 2;

struct LockRow {
    DWORD pid = 0;
    FILETIME startTime{};
    std::wstring processName;
    std::wstring exePath;
    std::wstring lockedPath;
    std::wstring details;
    std::wstring serviceName;
    UINT appType = RmUnknownApp;
};

struct ScanResult {
    std::wstring root;
    std::vector<LockRow> rows;
    size_t total = 0;
    size_t scanned = 0;
    size_t skipped = 0;
    size_t inaccessible = 0;
    bool cancelled = false;
    std::wstring error;
};

struct RmProcess {
    DWORD pid = 0;
    FILETIME startTime{};
    std::wstring appName;
    std::wstring serviceName;
    UINT appType = RmUnknownApp;
    ULONG appStatus = 0;
    BOOL restartable = FALSE;
};

HWND g_main = nullptr;
HWND g_title = nullptr;
HWND g_subtitle = nullptr;
HWND g_pathLabel = nullptr;
HWND g_pathEdit = nullptr;
HWND g_browse = nullptr;
HWND g_analyze = nullptr;
HWND g_recursive = nullptr;
HWND g_cancelScan = nullptr;
HWND g_status = nullptr;
HWND g_progress = nullptr;
HWND g_list = nullptr;
HWND g_closeNormal = nullptr;
HWND g_terminateSelected = nullptr;
HWND g_terminateAll = nullptr;
HWND g_refresh = nullptr;
HWND g_rename = nullptr;
HWND g_recycle = nullptr;
HWND g_openFolder = nullptr;
HWND g_contextMenu = nullptr;
HWND g_admin = nullptr;
HWND g_footer = nullptr;
HWND g_tooltip = nullptr;

HFONT g_font = nullptr;
HFONT g_titleFont = nullptr;
HFONT g_smallFont = nullptr;

std::vector<LockRow> g_rows;
std::wstring g_currentRoot;
bool g_scanning = false;
std::thread g_scanThread;
std::atomic<bool> g_cancelRequested{false};
std::atomic<size_t> g_scanTotal{0};
std::atomic<size_t> g_scanDone{0};
std::atomic<size_t> g_scanFound{0};
std::atomic<int> g_scanPhase{0}; // 0 = lettura, 1 = file, 2 = cartelle di lavoro

std::wstring Trim(const std::wstring& value) {
    size_t begin = 0;
    while (begin < value.size() && std::iswspace(value[begin])) ++begin;
    size_t end = value.size();
    while (end > begin && std::iswspace(value[end - 1])) --end;
    return value.substr(begin, end - begin);
}

std::wstring StripQuotes(std::wstring value) {
    value = Trim(value);
    if (value.size() >= 2 && value.front() == L'"' && value.back() == L'"') {
        value = Trim(value.substr(1, value.size() - 2));
    }
    return value;
}

std::wstring ToLower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return value;
}

std::wstring NormalizeSlashes(std::wstring value) {
    std::replace(value.begin(), value.end(), L'/', L'\\');
    while (value.size() > 3 && value.back() == L'\\') value.pop_back();
    return value;
}

std::wstring ExpandEnvironment(const std::wstring& value) {
    DWORD needed = ExpandEnvironmentStringsW(value.c_str(), nullptr, 0);
    if (needed == 0) return value;
    std::vector<wchar_t> buffer(needed + 1);
    DWORD written = ExpandEnvironmentStringsW(value.c_str(), buffer.data(), static_cast<DWORD>(buffer.size()));
    if (written == 0) return value;
    return std::wstring(buffer.data());
}

std::wstring FullPath(const std::wstring& value) {
    std::wstring cleaned = NormalizeSlashes(ExpandEnvironment(StripQuotes(value)));
    if (cleaned.empty()) return cleaned;
    DWORD needed = GetFullPathNameW(cleaned.c_str(), 0, nullptr, nullptr);
    if (needed == 0) return cleaned;
    std::vector<wchar_t> buffer(needed + 1);
    DWORD written = GetFullPathNameW(cleaned.c_str(), static_cast<DWORD>(buffer.size()), buffer.data(), nullptr);
    if (written == 0) return cleaned;
    return NormalizeSlashes(std::wstring(buffer.data()));
}

std::wstring JoinPath(const std::wstring& folder, const std::wstring& name) {
    if (folder.empty()) return name;
    if (folder.back() == L'\\' || folder.back() == L'/') return folder + name;
    return folder + L"\\" + name;
}

std::wstring BaseName(const std::wstring& path) {
    std::wstring p = NormalizeSlashes(path);
    size_t pos = p.find_last_of(L"\\");
    if (pos == std::wstring::npos) return p;
    return p.substr(pos + 1);
}

std::wstring ParentPath(const std::wstring& path) {
    std::wstring p = NormalizeSlashes(path);
    size_t pos = p.find_last_of(L"\\");
    if (pos == std::wstring::npos) return L"";
    if (pos == 2 && p.size() >= 3 && p[1] == L':') return p.substr(0, 3);
    return p.substr(0, pos);
}

bool PathExists(const std::wstring& path, DWORD* attrsOut = nullptr) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrsOut) *attrsOut = attrs;
    return attrs != INVALID_FILE_ATTRIBUTES;
}

bool IsDirectoryPath(const std::wstring& path) {
    DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsInsideOrEqual(const std::wstring& child, const std::wstring& parent) {
    std::wstring c = ToLower(NormalizeSlashes(FullPath(child)));
    std::wstring p = ToLower(NormalizeSlashes(FullPath(parent)));
    if (c == p) return true;
    if (p.size() == 3 && p[1] == L':' && p[2] == L'\\') {
        return c.rfind(p, 0) == 0;
    }
    return c.rfind(p + L"\\", 0) == 0;
}

std::wstring RelativeDisplayPath(const std::wstring& root, const std::wstring& path) {
    if (ToLower(NormalizeSlashes(root)) == ToLower(NormalizeSlashes(path))) {
        return IsDirectoryPath(path) ? L"(la cartella stessa)" : path;
    }
    if (IsInsideOrEqual(path, root) && IsDirectoryPath(root)) {
        std::wstring r = NormalizeSlashes(root);
        std::wstring p = NormalizeSlashes(path);
        size_t start = r.size();
        if (start < p.size() && p[start] == L'\\') ++start;
        return p.substr(start);
    }
    return path;
}

std::wstring FormatNumber(size_t value) {
    std::wstring digits = std::to_wstring(value);
    std::wstring out;
    int group = 0;
    for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
        if (group == 3) {
            out.push_back(L'.');
            group = 0;
        }
        out.push_back(*it);
        ++group;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

std::wstring WindowText(HWND hwnd) {
    int length = GetWindowTextLengthW(hwnd);
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
    GetWindowTextW(hwnd, buffer.data(), static_cast<int>(buffer.size()));
    return std::wstring(buffer.data());
}

std::wstring OwnExePath() {
    std::vector<wchar_t> buffer(32768);
    DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0) return L"";
    return std::wstring(buffer.data(), length);
}

std::wstring ErrorText(DWORD error) {
    if (error == 0) return L"Errore sconosciuto.";
    LPWSTR message = nullptr;
    DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                      FORMAT_MESSAGE_IGNORE_INSERTS,
                                  nullptr, error, MAKELANGID(LANG_ITALIAN, SUBLANG_DEFAULT),
                                  reinterpret_cast<LPWSTR>(&message), 0, nullptr);
    std::wstring result;
    if (length && message) {
        result.assign(message, length);
        LocalFree(message);
        result = Trim(result);
    }
    if (result.empty()) result = L"Codice errore " + std::to_wstring(error) + L".";
    return result;
}

bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD returned = 0;
    bool ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &returned) &&
              elevation.TokenIsElevated != 0;
    CloseHandle(token);
    return ok;
}

int CurrentDpi(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static GetDpiForWindowFn getDpi = []() -> GetDpiForWindowFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (!user32) return nullptr;
        return reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow"));
    }();
    if (getDpi && hwnd) {
        UINT dpi = getDpi(hwnd);
        if (dpi >= 72 && dpi <= 480) return static_cast<int>(dpi);
    }
    HDC dc = GetDC(hwnd);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) ReleaseDC(hwnd, dc);
    return dpi > 0 ? dpi : 96;
}

int Scale(HWND hwnd, int value) {
    return MulDiv(value, CurrentDpi(hwnd), 96);
}

void DeleteFonts() {
    if (g_font) DeleteObject(g_font);
    if (g_titleFont) DeleteObject(g_titleFont);
    if (g_smallFont) DeleteObject(g_smallFont);
    g_font = g_titleFont = g_smallFont = nullptr;
}

void CreateFonts(HWND hwnd) {
    DeleteFonts();
    int dpi = CurrentDpi(hwnd);
    auto makeFont = [dpi](int points, int weight) {
        return CreateFontW(-MulDiv(points, dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };
    g_font = makeFont(10, FW_NORMAL);
    g_titleFont = makeFont(18, FW_SEMIBOLD);
    g_smallFont = makeFont(9, FW_NORMAL);
}

void ApplyFonts() {
    HWND controls[] = {g_subtitle, g_pathLabel, g_pathEdit, g_browse, g_analyze, g_recursive,
                       g_cancelScan, g_status, g_list, g_closeNormal, g_terminateSelected,
                       g_terminateAll, g_refresh, g_rename, g_recycle, g_openFolder,
                       g_contextMenu, g_admin};
    for (HWND hwnd : controls) {
        if (hwnd) SendMessageW(hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
    }
    if (g_title) SendMessageW(g_title, WM_SETFONT, reinterpret_cast<WPARAM>(g_titleFont), TRUE);
    if (g_footer) SendMessageW(g_footer, WM_SETFONT, reinterpret_cast<WPARAM>(g_smallFont), TRUE);
}

void SetStatus(const std::wstring& text) {
    if (g_status) SetWindowTextW(g_status, text.c_str());
}

void AddTooltip(HWND control, const wchar_t* text) {
    if (!g_tooltip || !control) return;
    TOOLINFOW info{};
    info.cbSize = sizeof(info);
    info.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    info.hwnd = g_main;
    info.uId = reinterpret_cast<UINT_PTR>(control);
    info.lpszText = const_cast<LPWSTR>(text);
    GetClientRect(control, &info.rect);
    SendMessageW(g_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
}

HWND CreateControl(const wchar_t* className, const wchar_t* text, DWORD style,
                   int id, HWND parent, DWORD exStyle = 0) {
    return CreateWindowExW(exStyle, className, text, WS_CHILD | WS_VISIBLE | style,
                           0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                           GetModuleHandleW(nullptr), nullptr);
}

std::wstring AppTypeText(UINT appType) {
    switch (appType) {
        case RmMainWindow: return L"Programma con finestra";
        case RmOtherWindow: return L"Programma";
        case RmService: return L"Servizio Windows";
        case RmExplorer: return L"Esplora file";
        case RmConsole: return L"Programma console";
        case RmCritical: return L"Processo critico di Windows";
        default: return L"Processo";
    }
}

std::wstring ProcessImagePath(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return L"";
    std::vector<wchar_t> buffer(32768);
    DWORD size = static_cast<DWORD>(buffer.size());
    std::wstring result;
    if (QueryFullProcessImageNameW(process, 0, buffer.data(), &size)) {
        result.assign(buffer.data(), size);
    }
    CloseHandle(process);
    return result;
}

FILETIME ProcessStartTime(DWORD pid) {
    FILETIME creation{}, exit{}, kernel{}, user{};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        GetProcessTimes(process, &creation, &exit, &kernel, &user);
        CloseHandle(process);
    }
    return creation;
}

std::wstring NormalizeNtPath(std::wstring path) {
    if (path.rfind(L"\\??\\UNC\\", 0) == 0) {
        path = L"\\\\" + path.substr(8);
    } else if (path.rfind(L"\\??\\", 0) == 0) {
        path = path.substr(4);
    } else if (path.rfind(L"\\\\?\\UNC\\", 0) == 0) {
        path = L"\\\\" + path.substr(8);
    } else if (path.rfind(L"\\\\?\\", 0) == 0) {
        path = path.substr(4);
    }
    return NormalizeSlashes(path);
}

// Restart Manager vede i file aperti, ma non un processo che ha semplicemente
// la cartella come "cartella di lavoro" (per esempio un terminale aperto lì).
// Per quei processi leggiamo la cartella corrente dai parametri del processo.
std::wstring ProcessCurrentDirectory(DWORD pid) {
    using NtQueryInformationProcessFn = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static NtQueryInformationProcessFn ntQuery = []() -> NtQueryInformationProcessFn {
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll) return nullptr;
        return reinterpret_cast<NtQueryInformationProcessFn>(
            GetProcAddress(ntdll, "NtQueryInformationProcess"));
    }();
    if (!ntQuery) return L"";

    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process) return L"";

    auto readMemory = [process](ULONG_PTR address, void* buffer, SIZE_T size) {
        SIZE_T read = 0;
        return address != 0 &&
               ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), buffer, size, &read) &&
               read == size;
    };
    auto readString = [&](ULONG_PTR address, USHORT lengthBytes) {
        std::wstring value;
        if (address == 0 || lengthBytes == 0 || lengthBytes > 65534 || (lengthBytes % 2) != 0) {
            return value;
        }
        value.resize(lengthBytes / sizeof(wchar_t));
        if (!readMemory(address, value.data(), lengthBytes)) return std::wstring();
        while (!value.empty() && value.back() == L'\0') value.pop_back();
        return NormalizeNtPath(value);
    };

    std::wstring result;
    ULONG_PTR wow64Peb = 0;
    LONG status = ntQuery(process, 26 /* ProcessWow64Information */, &wow64Peb,
                          sizeof(wow64Peb), nullptr);
    if (status >= 0 && wow64Peb != 0) {
        ULONG parameters = 0;
        struct UnicodeString32 {
            USHORT length;
            USHORT maximumLength;
            ULONG buffer;
        } current{};
        if (readMemory(wow64Peb + 0x10, &parameters, sizeof(parameters)) &&
            readMemory(parameters + 0x24, &current, sizeof(current))) {
            result = readString(current.buffer, current.length);
        }
    } else {
        struct ProcessBasicInformation {
            LONG exitStatus;
            ULONG_PTR pebBaseAddress;
            ULONG_PTR affinityMask;
            LONG basePriority;
            ULONG_PTR uniqueProcessId;
            ULONG_PTR inheritedFromUniqueProcessId;
        } info{};
        status = ntQuery(process, 0 /* ProcessBasicInformation */, &info, sizeof(info), nullptr);
        if (status >= 0 && info.pebBaseAddress != 0) {
            ULONG_PTR parameters = 0;
            struct UnicodeString64 {
                USHORT length;
                USHORT maximumLength;
                ULONG padding;
                ULONG_PTR buffer;
            } current{};
            if (readMemory(info.pebBaseAddress + 0x20, &parameters, sizeof(parameters)) &&
                readMemory(parameters + 0x38, &current, sizeof(current))) {
                result = readString(current.buffer, current.length);
            }
        }
    }
    CloseHandle(process);
    return result;
}

bool QueryRestartManager(const std::vector<std::wstring>& resources, size_t begin, size_t end,
                         std::vector<RmProcess>& out, DWORD& error) {
    out.clear();
    error = ERROR_SUCCESS;
    if (begin >= end) return true;

    DWORD session = 0;
    wchar_t sessionKey[CCH_RM_SESSION_KEY + 1]{};
    DWORD rc = RmStartSession(&session, 0, sessionKey);
    if (rc != ERROR_SUCCESS) {
        error = rc;
        return false;
    }

    std::vector<LPCWSTR> pointers;
    pointers.reserve(end - begin);
    for (size_t i = begin; i < end; ++i) pointers.push_back(resources[i].c_str());

    rc = RmRegisterResources(session, static_cast<UINT>(pointers.size()), pointers.data(),
                             0, nullptr, 0, nullptr);
    if (rc != ERROR_SUCCESS) {
        error = rc;
        RmEndSession(session);
        return false;
    }

    UINT needed = 0;
    UINT count = 0;
    DWORD rebootReason = RmRebootReasonNone;
    rc = RmGetList(session, &needed, &count, nullptr, &rebootReason);
    if (rc == ERROR_SUCCESS) {
        RmEndSession(session);
        return true;
    }
    if (rc != ERROR_MORE_DATA) {
        error = rc;
        RmEndSession(session);
        return false;
    }

    for (int attempt = 0; attempt < 6; ++attempt) {
        std::vector<RM_PROCESS_INFO> infos(std::max<UINT>(needed, 1));
        count = static_cast<UINT>(infos.size());
        rc = RmGetList(session, &needed, &count, infos.data(), &rebootReason);
        if (rc == ERROR_SUCCESS) {
            infos.resize(count);
            out.reserve(infos.size());
            for (const auto& info : infos) {
                RmProcess process;
                process.pid = info.Process.dwProcessId;
                process.startTime = info.Process.ProcessStartTime;
                process.appName = info.strAppName;
                process.serviceName = info.strServiceShortName;
                process.appType = info.ApplicationType;
                process.appStatus = info.AppStatus;
                process.restartable = info.bRestartable;
                out.push_back(std::move(process));
            }
            RmEndSession(session);
            return true;
        }
        if (rc != ERROR_MORE_DATA) break;
    }

    error = rc;
    RmEndSession(session);
    return false;
}

void ScanWorker(std::wstring root, bool recursive, HWND hwnd) {
    auto result = std::make_unique<ScanResult>();
    result->root = root;
    g_scanPhase.store(0);
    g_scanTotal.store(0);
    g_scanDone.store(0);
    g_scanFound.store(0);

    DWORD attrs = GetFileAttributesW(root.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        result->error = L"La cartella non esiste oppure non è accessibile: " + root;
        PostMessageW(hwnd, WM_APP_SCAN_DONE, 0, reinterpret_cast<LPARAM>(result.release()));
        return;
    }

    // Restart Manager accetta solo percorsi di file, non di cartelle:
    // registriamo quindi ogni file contenuto nella cartella scelta.
    std::vector<std::wstring> resources;
    resources.reserve(4096);
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        resources.push_back(root);
    }

    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        std::vector<std::wstring> stack;
        stack.push_back(root);
        while (!stack.empty() && !g_cancelRequested.load()) {
            std::wstring folder = stack.back();
            stack.pop_back();
            std::wstring pattern = JoinPath(folder, L"*");
            WIN32_FIND_DATAW data{};
            HANDLE find = FindFirstFileW(pattern.c_str(), &data);
            if (find == INVALID_HANDLE_VALUE) {
                ++result->inaccessible;
                continue;
            }
            do {
                if (g_cancelRequested.load()) break;
                std::wstring name = data.cFileName;
                if (name == L"." || name == L"..") continue;
                std::wstring full = JoinPath(folder, name);
                bool isDirectory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                bool isReparse = (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                if (!isDirectory) {
                    resources.push_back(full);
                } else if (recursive && !isReparse) {
                    stack.push_back(full);
                }
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
    }

    result->total = resources.size();
    g_scanTotal.store(resources.size());
    g_scanPhase.store(1);

    std::map<DWORD, std::pair<std::wstring, std::wstring>> processCache;
    auto describeProcess = [&](const RmProcess& process, LockRow& row) {
        auto it = processCache.find(process.pid);
        if (it == processCache.end()) {
            std::wstring exe = ProcessImagePath(process.pid);
            std::wstring name = exe.empty() ? process.appName : BaseName(exe);
            if (name.empty()) name = L"Processo " + std::to_wstring(process.pid);
            it = processCache.emplace(process.pid, std::make_pair(name, exe)).first;
        }
        row.processName = it->second.first;
        row.exePath = it->second.second;
        if (!process.serviceName.empty()) {
            row.details = L"Servizio: " + process.serviceName;
        } else if (!row.exePath.empty()) {
            row.details = row.exePath;
        } else {
            row.details = AppTypeText(process.appType);
            if (!process.appName.empty() && ToLower(process.appName) != ToLower(row.processName)) {
                row.details += L" • " + process.appName;
            }
        }
    };

    std::function<void(size_t, size_t)> scanRange = [&](size_t begin, size_t end) {
        if (g_cancelRequested.load() || begin >= end) return;
        std::vector<RmProcess> processes;
        DWORD error = ERROR_SUCCESS;
        bool ok = QueryRestartManager(resources, begin, end, processes, error);
        if (!ok) {
            if (end - begin > 1) {
                size_t middle = begin + (end - begin) / 2;
                scanRange(begin, middle);
                scanRange(middle, end);
            } else {
                ++result->skipped;
                ++result->scanned;
                g_scanDone.store(result->scanned);
            }
            return;
        }
        if (processes.empty()) {
            result->scanned += end - begin;
            g_scanDone.store(result->scanned);
            return;
        }
        if (end - begin > 1) {
            size_t middle = begin + (end - begin) / 2;
            scanRange(begin, middle);
            scanRange(middle, end);
            return;
        }

        ++result->scanned;
        g_scanDone.store(result->scanned);
        DWORD ownPid = GetCurrentProcessId();
        for (const auto& process : processes) {
            if (process.pid == ownPid) continue;
            LockRow row;
            row.pid = process.pid;
            row.startTime = process.startTime;
            row.lockedPath = resources[begin];
            row.serviceName = process.serviceName;
            row.appType = process.appType;
            describeProcess(process, row);
            result->rows.push_back(std::move(row));
            g_scanFound.store(result->rows.size());
        }
    };

    constexpr size_t kChunkSize = 512;
    for (size_t begin = 0; begin < resources.size() && !g_cancelRequested.load(); begin += kChunkSize) {
        size_t end = std::min(resources.size(), begin + kChunkSize);
        scanRange(begin, end);
    }

    // Un processo può bloccare la cartella anche solo avendola come cartella
    // di lavoro, senza tenere aperto nessun file al suo interno.
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 && !g_cancelRequested.load()) {
        g_scanPhase.store(2);
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W entry{};
            entry.dwSize = sizeof(entry);
            if (Process32FirstW(snapshot, &entry)) {
                do {
                    if (g_cancelRequested.load()) break;
                    DWORD pid = entry.th32ProcessID;
                    if (pid == 0 || pid == GetCurrentProcessId()) continue;
                    std::wstring cwd = ProcessCurrentDirectory(pid);
                    if (cwd.empty() || !IsInsideOrEqual(cwd, root)) continue;
                    LockRow row;
                    row.pid = pid;
                    row.startTime = ProcessStartTime(pid);
                    row.lockedPath = cwd;
                    row.exePath = ProcessImagePath(pid);
                    row.processName = row.exePath.empty() ? std::wstring(entry.szExeFile)
                                                          : BaseName(row.exePath);
                    if (row.processName.empty()) {
                        row.processName = L"Processo " + std::to_wstring(pid);
                    }
                    row.appType = ToLower(row.processName) == L"explorer.exe" ? RmExplorer
                                                                               : RmUnknownApp;
                    row.details = L"Cartella di lavoro del processo";
                    if (!row.exePath.empty()) row.details += L" • " + row.exePath;
                    result->rows.push_back(std::move(row));
                    g_scanFound.store(result->rows.size());
                } while (Process32NextW(snapshot, &entry));
            }
            CloseHandle(snapshot);
        }
    }

    result->cancelled = g_cancelRequested.load();
    if (result->cancelled) {
        result->scanned = g_scanDone.load();
    } else {
        result->scanned = resources.size();
    }

    std::sort(result->rows.begin(), result->rows.end(), [](const LockRow& a, const LockRow& b) {
        std::wstring an = ToLower(a.processName);
        std::wstring bn = ToLower(b.processName);
        if (an != bn) return an < bn;
        if (a.pid != b.pid) return a.pid < b.pid;
        return ToLower(a.lockedPath) < ToLower(b.lockedPath);
    });
    result->rows.erase(std::unique(result->rows.begin(), result->rows.end(),
                                   [](const LockRow& a, const LockRow& b) {
                                       return a.pid == b.pid &&
                                              ToLower(a.lockedPath) == ToLower(b.lockedPath) &&
                                              a.startTime.dwLowDateTime == b.startTime.dwLowDateTime &&
                                              a.startTime.dwHighDateTime == b.startTime.dwHighDateTime;
                                   }),
                       result->rows.end());

    PostMessageW(hwnd, WM_APP_SCAN_DONE, 0, reinterpret_cast<LPARAM>(result.release()));
}

bool ContextMenuInstalled() {
    HKEY key = nullptr;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER,
                            L"Software\\Classes\\Directory\\shell\\SbloccaCartella",
                            0, KEY_READ, &key);
    if (key) RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

void UpdateContextMenuButton() {
    if (!g_contextMenu) return;
    SetWindowTextW(g_contextMenu, ContextMenuInstalled() ? L"Tasto destro: rimuovi" : L"Tasto destro: aggiungi");
}

void UpdateAdminButton() {
    if (!g_admin) return;
    bool elevated = IsElevated();
    SetWindowTextW(g_admin, elevated ? L"Amministratore attivo" : L"Come amministratore");
    EnableWindow(g_admin, !elevated && !g_scanning);
}

void UpdateButtons() {
    int selected = g_list ? ListView_GetSelectedCount(g_list) : 0;
    bool hasRows = !g_rows.empty();
    bool hasPath = !Trim(WindowText(g_pathEdit)).empty();

    EnableWindow(g_browse, !g_scanning);
    EnableWindow(g_analyze, !g_scanning && hasPath);
    EnableWindow(g_recursive, !g_scanning);
    EnableWindow(g_pathEdit, !g_scanning);
    EnableWindow(g_cancelScan, g_scanning);
    EnableWindow(g_closeNormal, !g_scanning && selected > 0);
    EnableWindow(g_terminateSelected, !g_scanning && selected > 0);
    EnableWindow(g_terminateAll, !g_scanning && hasRows);
    EnableWindow(g_refresh, !g_scanning && hasPath);
    EnableWindow(g_rename, !g_scanning && hasPath);
    EnableWindow(g_recycle, !g_scanning && hasPath);
    EnableWindow(g_openFolder, !g_scanning && hasPath);
    EnableWindow(g_contextMenu, !g_scanning);
    UpdateAdminButton();
}

void PopulateList() {
    ListView_DeleteAllItems(g_list);
    for (size_t i = 0; i < g_rows.size(); ++i) {
        const LockRow& row = g_rows[i];
        LVITEMW item{};
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = static_cast<int>(i);
        item.lParam = static_cast<LPARAM>(i);
        item.pszText = const_cast<LPWSTR>(row.processName.c_str());
        int index = ListView_InsertItem(g_list, &item);
        if (index < 0) continue;
        std::wstring pid = std::to_wstring(row.pid);
        std::wstring locked = RelativeDisplayPath(g_currentRoot, row.lockedPath);
        ListView_SetItemText(g_list, index, 1, const_cast<LPWSTR>(pid.c_str()));
        ListView_SetItemText(g_list, index, 2, const_cast<LPWSTR>(locked.c_str()));
        ListView_SetItemText(g_list, index, 3, const_cast<LPWSTR>(row.details.c_str()));
    }
    UpdateButtons();
}

void StartScan() {
    if (g_scanning) return;
    std::wstring root = FullPath(WindowText(g_pathEdit));
    if (root.empty()) {
        MessageBoxW(g_main, L"Scegli prima una cartella da analizzare.", L"Sblocca Cartella",
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (!PathExists(root)) {
        MessageBoxW(g_main, (L"La cartella non esiste oppure non è accessibile:\n\n" + root).c_str(),
                    L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
        return;
    }

    SetWindowTextW(g_pathEdit, root.c_str());
    g_currentRoot = root;
    g_rows.clear();
    PopulateList();
    g_scanning = true;
    g_cancelRequested.store(false);
    g_scanTotal.store(0);
    g_scanDone.store(0);
    g_scanFound.store(0);
    g_scanPhase.store(0);
    SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    SetStatus(L"Sto leggendo la cartella...");
    UpdateButtons();
    SetTimer(g_main, TIMER_PROGRESS, 180, nullptr);

    bool recursive = SendMessageW(g_recursive, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (g_scanThread.joinable()) g_scanThread.join();
    g_scanThread = std::thread(ScanWorker, root, recursive, g_main);
}

void FinishScan(ScanResult* rawResult) {
    std::unique_ptr<ScanResult> result(rawResult);
    if (g_scanThread.joinable()) g_scanThread.join();
    KillTimer(g_main, TIMER_PROGRESS);
    g_scanning = false;
    g_currentRoot = result->root;
    g_rows = result->rows;
    PopulateList();

    if (!result->error.empty()) {
        SendMessageW(g_progress, PBM_SETPOS, 0, 0);
        SetStatus(result->error);
        UpdateButtons();
        return;
    }

    SendMessageW(g_progress, PBM_SETPOS, result->cancelled ? 0 : 1000, 0);
    std::set<DWORD> pids;
    for (const auto& row : g_rows) pids.insert(row.pid);

    std::wstring status;
    if (result->cancelled) {
        status = L"Analisi annullata. Controllati " + FormatNumber(result->scanned) +
                 L" file; blocchi trovati finora: " + FormatNumber(g_rows.size()) + L".";
    } else if (g_rows.empty()) {
        status = L"Nessun blocco trovato. Controllati " + FormatNumber(result->total) +
                 L" file e le cartelle di lavoro dei programmi: la cartella dovrebbe potersi rinominare o eliminare.";
    } else {
        status = L"Trovati " + FormatNumber(g_rows.size()) + L" blocchi da " +
                 FormatNumber(pids.size()) + L" processi. Seleziona una riga e premi “Termina selezionati”, oppure usa “Termina tutti”.";
    }
    if (result->inaccessible > 0) {
        status += L" Cartelle non leggibili: " + FormatNumber(result->inaccessible) + L".";
    }
    if (result->skipped > 0) {
        status += L" File non verificabili: " + FormatNumber(result->skipped) + L".";
    }
    std::wstring ownExe = OwnExePath();
    if (!ownExe.empty() && IsDirectoryPath(result->root) && IsInsideOrEqual(ownExe, result->root)) {
        status += L" Attenzione: Sblocca Cartella si trova dentro questa cartella; spostalo fuori prima di rinominarla o eliminarla.";
    }
    SetStatus(status);
    UpdateButtons();
}

void UpdateProgress() {
    if (!g_scanning) return;
    if (g_scanPhase.load() == 0) {
        SetStatus(L"Sto leggendo la cartella...");
        return;
    }
    if (g_scanPhase.load() == 2) {
        SendMessageW(g_progress, PBM_SETPOS, 1000, 0);
        SetStatus(L"Controllo anche i programmi che hanno questa cartella come cartella di lavoro... Blocchi trovati: " +
                  FormatNumber(g_scanFound.load()));
        return;
    }
    size_t total = g_scanTotal.load();
    size_t done = std::min(g_scanDone.load(), total);
    size_t found = g_scanFound.load();
    int pos = total == 0 ? 1000 : static_cast<int>((done * 1000) / total);
    SendMessageW(g_progress, PBM_SETPOS, pos, 0);
    SetStatus(L"Controllati " + FormatNumber(done) + L" di " + FormatNumber(total) +
              L" file • Blocchi trovati: " + FormatNumber(found));
}

std::vector<const LockRow*> SelectedRows(bool allRows) {
    std::vector<const LockRow*> selected;
    if (allRows) {
        for (const auto& row : g_rows) selected.push_back(&row);
        return selected;
    }
    int index = -1;
    while ((index = ListView_GetNextItem(g_list, index, LVNI_SELECTED)) >= 0) {
        LVITEMW item{};
        item.mask = LVIF_PARAM;
        item.iItem = index;
        if (ListView_GetItem(g_list, &item)) {
            size_t rowIndex = static_cast<size_t>(item.lParam);
            if (rowIndex < g_rows.size()) selected.push_back(&g_rows[rowIndex]);
        }
    }
    return selected;
}

bool IsCriticalProcess(const LockRow& row) {
    if (row.pid <= 4 || row.appType == RmCritical) return true;
    static const std::set<std::wstring> critical = {
        L"system", L"registry", L"smss.exe", L"csrss.exe", L"wininit.exe",
        L"winlogon.exe", L"services.exe", L"lsass.exe", L"fontdrvhost.exe",
        L"dwm.exe", L"svchost.exe"
    };
    return critical.count(ToLower(row.processName)) > 0;
}

struct CloseWindowsContext {
    std::set<DWORD> pids;
    int windowsClosed = 0;
};

BOOL CALLBACK CloseWindowCallback(HWND hwnd, LPARAM lParam) {
    auto* context = reinterpret_cast<CloseWindowsContext*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (context->pids.count(pid) && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == nullptr) {
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
        ++context->windowsClosed;
    }
    return TRUE;
}

void CloseSelectedNormally() {
    auto rows = SelectedRows(false);
    std::set<DWORD> pids;
    for (const LockRow* row : rows) {
        if (!IsCriticalProcess(*row) && row->appType != RmService) pids.insert(row->pid);
    }
    if (pids.empty()) {
        MessageBoxW(g_main,
                    L"Per i processi selezionati non c'è una finestra da chiudere normalmente, oppure si tratta di servizi/processi critici.\n\nPuoi usare “Termina selezionati” se vuoi forzare la chiusura.",
                    L"Sblocca Cartella", MB_OK | MB_ICONINFORMATION);
        return;
    }
    CloseWindowsContext context;
    context.pids = pids;
    EnumWindows(CloseWindowCallback, reinterpret_cast<LPARAM>(&context));
    if (context.windowsClosed == 0) {
        MessageBoxW(g_main,
                    L"Non ho trovato finestre visibili da chiudere. Il programma potrebbe essere in background: usa “Termina selezionati” per forzarlo.",
                    L"Sblocca Cartella", MB_OK | MB_ICONINFORMATION);
        return;
    }
    SetStatus(L"Ho chiesto la chiusura normale. Se un programma chiede di salvare, rispondi nella sua finestra; tra poco aggiorno l'analisi.");
    SetTimer(g_main, TIMER_RESCAN, 1800, nullptr);
}

bool StopWindowsService(const std::wstring& serviceName, std::wstring& error) {
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) {
        error = ErrorText(GetLastError());
        return false;
    }
    SC_HANDLE service = OpenServiceW(manager, serviceName.c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!service) {
        error = ErrorText(GetLastError());
        CloseServiceHandle(manager);
        return false;
    }
    SERVICE_STATUS status{};
    bool ok = ControlService(service, SERVICE_CONTROL_STOP, &status) != FALSE;
    if (!ok) {
        DWORD lastError = GetLastError();
        if (lastError == ERROR_SERVICE_NOT_ACTIVE) {
            ok = true;
        } else {
            error = ErrorText(lastError);
        }
    }
    if (ok) {
        for (int attempt = 0; attempt < 50; ++attempt) {
            if (!QueryServiceStatus(service, &status)) break;
            if (status.dwCurrentState == SERVICE_STOPPED) break;
            Sleep(100);
        }
        if (status.dwCurrentState != SERVICE_STOPPED) {
            ok = false;
            error = L"il servizio si sta ancora fermando; riprova tra qualche secondo.";
        }
    }
    CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return ok;
}

bool IsExplorerRunning() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (ToLower(entry.szExeFile) == L"explorer.exe") {
                found = true;
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return found;
}

void TerminateRows(bool allRows) {
    auto rows = SelectedRows(allRows);
    if (rows.empty()) return;

    std::map<DWORD, const LockRow*> unique;
    for (const LockRow* row : rows) unique.emplace(row->pid, row);

    std::vector<const LockRow*> allowed;
    std::vector<const LockRow*> services;
    std::vector<const LockRow*> blocked;
    for (const auto& [pid, row] : unique) {
        (void)pid;
        if (row->pid == GetCurrentProcessId() || row->pid <= 4 || row->appType == RmCritical) {
            blocked.push_back(row);
        } else if (row->appType == RmService && !row->serviceName.empty()) {
            // Un servizio può vivere dentro svchost.exe: in quel caso fermiamo
            // il servizio, senza terminare il processo di sistema che lo ospita.
            services.push_back(row);
        } else if (IsCriticalProcess(*row)) {
            blocked.push_back(row);
        } else {
            allowed.push_back(row);
        }
    }

    if (allowed.empty() && services.empty()) {
        std::wstring message = L"Non termino questi processi perché sono critici per Windows o servizi di sistema:\n";
        for (const LockRow* row : blocked) {
            message += L"\n• " + row->processName + L" (PID " + std::to_wstring(row->pid) + L")";
            if (!row->serviceName.empty()) message += L" — servizio " + row->serviceName;
        }
        message += L"\n\nChiudere un processo critico potrebbe bloccare o riavviare il PC. Se è un servizio, fermalo da Servizi di Windows oppure riapri Sblocca Cartella come amministratore.";
        MessageBoxW(g_main, message.c_str(), L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
        return;
    }

    std::wstring message = L"Vuoi forzare la chiusura di questi processi?\n";
    for (const LockRow* row : allowed) {
        message += L"\n• " + row->processName + L" (PID " + std::to_wstring(row->pid) + L")";
        if (ToLower(row->processName) == L"explorer.exe") {
            message += L" — desktop e barra delle applicazioni spariranno per qualche secondo";
        }
    }
    for (const LockRow* row : services) {
        message += L"\n• Servizio " + row->serviceName + L" (" + row->processName + L") — verrà fermato";
    }
    if (!blocked.empty()) {
        message += L"\n\nQuesti processi critici verranno lasciati in pace:";
        for (const LockRow* row : blocked) {
            message += L"\n• " + row->processName + L" (PID " + std::to_wstring(row->pid) + L")";
        }
    }
    message += L"\n\nAttenzione: il lavoro non salvato nei programmi chiusi andrà perso.";
    int answer = MessageBoxW(g_main, message.c_str(), L"Conferma chiusura",
                             MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    if (answer != IDYES) return;

    int succeeded = 0;
    std::vector<std::wstring> failures;

    for (const LockRow* row : services) {
        std::wstring error;
        if (StopWindowsService(row->serviceName, error)) {
            ++succeeded;
        } else {
            failures.push_back(L"Servizio " + row->serviceName + L": " + error);
        }
    }

    bool explorerTerminated = false;
    for (const LockRow* row : allowed) {
        HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE |
                                         PROCESS_QUERY_LIMITED_INFORMATION,
                                     FALSE, row->pid);
        if (!process) {
            failures.push_back(row->processName + L" (PID " + std::to_wstring(row->pid) + L"): " +
                               ErrorText(GetLastError()));
            continue;
        }
        // Se il PID è stato riusato da un altro programma dopo l'analisi,
        // non dobbiamo chiudere il programma sbagliato.
        FILETIME creation{}, exit{}, kernel{}, user{};
        if ((row->startTime.dwLowDateTime != 0 || row->startTime.dwHighDateTime != 0) &&
            GetProcessTimes(process, &creation, &exit, &kernel, &user) &&
            (creation.dwLowDateTime != row->startTime.dwLowDateTime ||
             creation.dwHighDateTime != row->startTime.dwHighDateTime)) {
            failures.push_back(row->processName + L" (PID " + std::to_wstring(row->pid) +
                               L"): era già chiuso; aggiorna l'analisi.");
            CloseHandle(process);
            continue;
        }
        if (!TerminateProcess(process, 1)) {
            failures.push_back(row->processName + L" (PID " + std::to_wstring(row->pid) + L"): " +
                               ErrorText(GetLastError()));
            CloseHandle(process);
            continue;
        }
        DWORD wait = WaitForSingleObject(process, 3000);
        CloseHandle(process);
        if (wait == WAIT_OBJECT_0) {
            ++succeeded;
            if (ToLower(row->processName) == L"explorer.exe") explorerTerminated = true;
        } else {
            failures.push_back(row->processName + L" (PID " + std::to_wstring(row->pid) +
                               L"): non si è chiuso entro 3 secondi.");
        }
    }

    if (explorerTerminated) {
        Sleep(700);
        if (!IsExplorerRunning()) {
            ShellExecuteW(g_main, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    std::wstring report;
    if (succeeded > 0) {
        report = L"Chiusi/fermati: " + std::to_wstring(succeeded) + L".";
    }
    if (!failures.empty()) {
        if (!report.empty()) report += L"\n\n";
        report += L"Non riusciti:\n";
        for (const auto& failure : failures) report += L"• " + failure + L"\n";
        if (!IsElevated()) {
            report += L"\nSe vedi “Accesso negato”, premi “Come amministratore” e riprova.";
        }
    }
    if (!report.empty()) {
        MessageBoxW(g_main, report.c_str(), L"Sblocca Cartella",
                    MB_OK | (failures.empty() ? MB_ICONINFORMATION : MB_ICONWARNING));
    }
    SetStatus(L"Aggiorno l'analisi per verificare se la cartella è libera...");
    SetTimer(g_main, TIMER_RESCAN, 900, nullptr);
}

std::wstring CurrentTargetPath() {
    return FullPath(WindowText(g_pathEdit));
}

bool IsProtectedTarget(const std::wstring& path, std::wstring& reason) {
    std::wstring p = NormalizeSlashes(path);
    if (p.size() <= 3) {
        reason = L"Non posso rinominare o eliminare la radice di un disco.";
        return true;
    }
    wchar_t windowsDir[MAX_PATH]{};
    if (GetWindowsDirectoryW(windowsDir, MAX_PATH)) {
        if (IsInsideOrEqual(p, windowsDir)) {
            reason = L"Questa è una cartella di Windows: non la rinomino né la elimino da qui.";
            return true;
        }
    }
    const wchar_t* variables[] = {L"ProgramFiles", L"ProgramFiles(x86)", L"USERPROFILE"};
    for (const wchar_t* variable : variables) {
        wchar_t buffer[32768]{};
        DWORD length = GetEnvironmentVariableW(variable, buffer, static_cast<DWORD>(std::size(buffer)));
        if (length > 0 && length < std::size(buffer)) {
            std::wstring protectedPath(buffer);
            bool exactOnly = std::wstring(variable) == L"USERPROFILE";
            if (exactOnly ? ToLower(NormalizeSlashes(p)) == ToLower(NormalizeSlashes(protectedPath))
                          : IsInsideOrEqual(p, protectedPath)) {
                reason = L"Questa è una cartella protetta di Windows o del tuo profilo: non la rinomino né la elimino da qui.";
                return true;
            }
        }
    }
    return false;
}

bool CheckTargetCanChange(const std::wstring& path) {
    if (path.empty() || !PathExists(path)) {
        MessageBoxW(g_main, L"Scegli prima una cartella esistente.", L"Sblocca Cartella",
                    MB_OK | MB_ICONINFORMATION);
        return false;
    }
    std::wstring reason;
    if (IsProtectedTarget(path, reason)) {
        MessageBoxW(g_main, reason.c_str(), L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
        return false;
    }
    std::wstring ownExe = OwnExePath();
    if (!ownExe.empty() && IsDirectoryPath(path) && IsInsideOrEqual(ownExe, path)) {
        MessageBoxW(g_main,
                    L"Sblocca Cartella si trova dentro la cartella scelta, quindi Windows non la lascerebbe rinominare o eliminare.\n\nSposta SbloccaCartella.exe sul Desktop o in un'altra cartella e riprova.",
                    L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
        return false;
    }
    if (!g_rows.empty() && ToLower(g_currentRoot) == ToLower(path)) {
        int answer = MessageBoxW(g_main,
                                 L"L'ultima analisi ha trovato processi che bloccano questa cartella.\n\nVuoi provare comunque?",
                                 L"Sblocca Cartella", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (answer != IDYES) return false;
    }
    return true;
}

struct RenameState {
    HWND parent = nullptr;
    HWND edit = nullptr;
    bool done = false;
    bool accepted = false;
};

LRESULT CALLBACK RenameWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<RenameState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
        case WM_CREATE: {
            auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            state = reinterpret_cast<RenameState*>(create->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
            return 0;
        }
        case WM_COMMAND:
            if (state && LOWORD(wParam) == IDC_RENAME_OK) {
                state->accepted = true;
                state->done = true;
                return 0;
            }
            if (state && (LOWORD(wParam) == IDC_RENAME_CANCEL || LOWORD(wParam) == IDCANCEL)) {
                state->accepted = false;
                state->done = true;
                return 0;
            }
            break;
        case WM_CLOSE:
            if (state) {
                state->accepted = false;
                state->done = true;
            }
            return 0;
        case WM_DESTROY:
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool AskNewName(const std::wstring& oldName, std::wstring& newName) {
    RenameState state;
    state.parent = g_main;
    int width = Scale(g_main, 460);
    int height = Scale(g_main, 180);
    RECT parentRect{};
    GetWindowRect(g_main, &parentRect);
    int x = parentRect.left + ((parentRect.right - parentRect.left) - width) / 2;
    int y = parentRect.top + ((parentRect.bottom - parentRect.top) - height) / 2;

    HWND dialog = CreateWindowExW(WS_EX_DLGMODALFRAME, kRenameClass, L"Rinomina",
                                  WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                  x, y, width, height, g_main, nullptr,
                                  GetModuleHandleW(nullptr), &state);
    if (!dialog) return false;

    auto create = [&](const wchar_t* className, const wchar_t* text, DWORD style, int id,
                      int cx, int cy, int cw, int ch) {
        HWND control = CreateWindowExW(0, className, text, WS_CHILD | WS_VISIBLE | style,
                                       Scale(g_main, cx), Scale(g_main, cy),
                                       Scale(g_main, cw), Scale(g_main, ch), dialog,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                       GetModuleHandleW(nullptr), nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        return control;
    };

    create(L"STATIC", L"Nuovo nome:", SS_LEFT, -1, 18, 18, 400, 24);
    state.edit = create(L"EDIT", oldName.c_str(), WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP,
                        IDC_RENAME_EDIT, 18, 48, 408, 32);
    create(L"BUTTON", L"Annulla", BS_PUSHBUTTON | WS_TABSTOP, IDC_RENAME_CANCEL, 226, 98, 94, 34);
    create(L"BUTTON", L"Rinomina", BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_RENAME_OK, 332, 98, 94, 34);

    EnableWindow(g_main, FALSE);
    ShowWindow(dialog, SW_SHOW);
    SetForegroundWindow(dialog);
    SetFocus(state.edit);
    SendMessageW(state.edit, EM_SETSEL, 0, -1);

    MSG msg{};
    while (!state.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dialog, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    newName = Trim(WindowText(state.edit));
    EnableWindow(g_main, TRUE);
    DestroyWindow(dialog);
    SetForegroundWindow(g_main);
    return state.accepted;
}

bool ValidNewName(const std::wstring& name, std::wstring& reason) {
    if (name.empty() || name == L"." || name == L"..") {
        reason = L"Scrivi un nome valido.";
        return false;
    }
    const std::wstring invalid = L"<>:\\\"/\\\\|?*";
    if (name.find_first_of(invalid) != std::wstring::npos) {
        reason = L"Il nome non può contenere questi caratteri: < > : \" / \\ | ? *";
        return false;
    }
    if (name.back() == L'.' || name.back() == L' ') {
        reason = L"Il nome non può finire con un punto o uno spazio.";
        return false;
    }
    return true;
}

void RenameTarget() {
    std::wstring path = CurrentTargetPath();
    if (!CheckTargetCanChange(path)) return;
    std::wstring oldName = BaseName(path);
    std::wstring newName;
    if (!AskNewName(oldName, newName)) return;
    std::wstring reason;
    if (!ValidNewName(newName, reason)) {
        MessageBoxW(g_main, reason.c_str(), L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
        return;
    }
    if (newName == oldName) return;
    std::wstring destination = JoinPath(ParentPath(path), newName);
    if (PathExists(destination)) {
        MessageBoxW(g_main, L"Esiste già una cartella o un file con quel nome.", L"Sblocca Cartella",
                    MB_OK | MB_ICONWARNING);
        return;
    }
    if (!MoveFileExW(path.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
        DWORD error = GetLastError();
        MessageBoxW(g_main,
                    (L"Non sono riuscito a rinominarla.\n\n" + ErrorText(error) +
                     L"\n\nPremi “Analizza” per vedere quale processo la sta ancora bloccando.").c_str(),
                    L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
        return;
    }
    SetWindowTextW(g_pathEdit, destination.c_str());
    g_currentRoot = destination;
    g_rows.clear();
    PopulateList();
    SetStatus(L"Cartella rinominata in: " + destination);
    UpdateButtons();
}

void RecycleTarget() {
    std::wstring path = CurrentTargetPath();
    if (!CheckTargetCanChange(path)) return;
    std::wstring message = L"Vuoi spostare nel Cestino questa cartella?\n\n" + path +
                           L"\n\nPotrai recuperarla dal Cestino finché non lo svuoti.";
    int answer = MessageBoxW(g_main, message.c_str(), L"Conferma",
                             MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    if (answer != IDYES) return;

    std::vector<wchar_t> from(path.begin(), path.end());
    from.push_back(L'\0');
    from.push_back(L'\0');
    SHFILEOPSTRUCTW operation{};
    operation.hwnd = g_main;
    operation.wFunc = FO_DELETE;
    operation.pFrom = from.data();
    operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI;
    int rc = SHFileOperationW(&operation);
    if (rc != 0 || operation.fAnyOperationsAborted) {
        MessageBoxW(g_main,
                    L"Non sono riuscito a spostarla nel Cestino. Probabilmente un processo la sta ancora usando: premi “Analizza” e controlla i blocchi.",
                    L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
        return;
    }
    SetWindowTextW(g_pathEdit, L"");
    g_currentRoot.clear();
    g_rows.clear();
    PopulateList();
    SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    SetStatus(L"Cartella spostata nel Cestino.");
    UpdateButtons();
}

void OpenTarget() {
    std::wstring path = CurrentTargetPath();
    if (path.empty() || !PathExists(path)) {
        MessageBoxW(g_main, L"Scegli prima una cartella esistente.", L"Sblocca Cartella",
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::wstring parameters;
    if (IsDirectoryPath(path)) {
        parameters = L"\"" + path + L"\"";
    } else {
        parameters = L"/select,\"" + path + L"\"";
    }
    ShellExecuteW(g_main, L"open", L"explorer.exe", parameters.c_str(), nullptr, SW_SHOWNORMAL);
}

bool SetRegistryString(HKEY root, const std::wstring& subKey, const wchar_t* valueName,
                       const std::wstring& value) {
    HKEY key = nullptr;
    LONG rc = RegCreateKeyExW(root, subKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS) return false;
    rc = RegSetValueExW(key, valueName, 0, REG_SZ,
                        reinterpret_cast<const BYTE*>(value.c_str()),
                        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return rc == ERROR_SUCCESS;
}

void ToggleContextMenu() {
    bool installed = ContextMenuInstalled();
    if (installed) {
        int answer = MessageBoxW(g_main,
                                 L"Vuoi rimuovere “Sblocca con Sblocca Cartella” dal menu del tasto destro sulle cartelle?",
                                 L"Sblocca Cartella", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (answer != IDYES) return;
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\shell\\SbloccaCartella");
        RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\Directory\\Background\\shell\\SbloccaCartella");
        UpdateContextMenuButton();
        SetStatus(L"Voce rimossa dal menu del tasto destro.");
        return;
    }

    std::wstring exe = OwnExePath();
    if (exe.empty()) return;
    std::wstring icon = L"\"" + exe + L"\",0";
    bool ok = true;
    ok = SetRegistryString(HKEY_CURRENT_USER,
                           L"Software\\Classes\\Directory\\shell\\SbloccaCartella",
                           nullptr, L"Sblocca con Sblocca Cartella") && ok;
    ok = SetRegistryString(HKEY_CURRENT_USER,
                           L"Software\\Classes\\Directory\\shell\\SbloccaCartella",
                           L"Icon", icon) && ok;
    ok = SetRegistryString(HKEY_CURRENT_USER,
                           L"Software\\Classes\\Directory\\shell\\SbloccaCartella\\command",
                           nullptr, L"\"" + exe + L"\" \"%1\"") && ok;
    ok = SetRegistryString(HKEY_CURRENT_USER,
                           L"Software\\Classes\\Directory\\Background\\shell\\SbloccaCartella",
                           nullptr, L"Analizza questa cartella con Sblocca Cartella") && ok;
    ok = SetRegistryString(HKEY_CURRENT_USER,
                           L"Software\\Classes\\Directory\\Background\\shell\\SbloccaCartella",
                           L"Icon", icon) && ok;
    ok = SetRegistryString(HKEY_CURRENT_USER,
                           L"Software\\Classes\\Directory\\Background\\shell\\SbloccaCartella\\command",
                           nullptr, L"\"" + exe + L"\" \"%V\"") && ok;
    UpdateContextMenuButton();
    if (ok) {
        SetStatus(L"Aggiunto al tasto destro: fai clic destro su una cartella e scegli “Sblocca con Sblocca Cartella”. Se sposti l'eseguibile, rimuovi e riaggiungi la voce.");
    } else {
        MessageBoxW(g_main, L"Non sono riuscito ad aggiungere la voce al menu del tasto destro.",
                    L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
    }
}

void RelaunchAsAdmin() {
    if (IsElevated()) return;
    std::wstring exe = OwnExePath();
    std::wstring path = CurrentTargetPath();
    std::wstring parameters;
    if (!path.empty()) parameters = L"\"" + path + L"\"";
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.hwnd = g_main;
    info.lpVerb = L"runas";
    info.lpFile = exe.c_str();
    info.lpParameters = parameters.empty() ? nullptr : parameters.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info)) {
        if (info.hProcess) CloseHandle(info.hProcess);
        PostMessageW(g_main, WM_CLOSE, 0, 0);
    } else {
        DWORD error = GetLastError();
        if (error != ERROR_CANCELLED) {
            MessageBoxW(g_main, (L"Non sono riuscito a riaprirlo come amministratore.\n\n" + ErrorText(error)).c_str(),
                        L"Sblocca Cartella", MB_OK | MB_ICONWARNING);
        }
    }
}

void BrowseForFolder() {
    std::wstring chosen;
    bool modernDialogShown = false;
    IFileOpenDialog* dialog = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dialog));
    if (SUCCEEDED(hr) && dialog) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dialog->SetTitle(L"Scegli la cartella da analizzare");
        std::wstring current = CurrentTargetPath();
        if (!current.empty() && IsDirectoryPath(current)) {
            IShellItem* folder = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_PPV_ARGS(&folder))) && folder) {
                dialog->SetFolder(folder);
                folder->Release();
            }
        }
        modernDialogShown = true;
        if (SUCCEEDED(dialog->Show(g_main))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                LPWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    chosen = path;
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dialog->Release();
    }

    if (chosen.empty() && !modernDialogShown) {
        wchar_t buffer[MAX_PATH]{};
        BROWSEINFOW browse{};
        browse.hwndOwner = g_main;
        browse.pszDisplayName = buffer;
        browse.lpszTitle = L"Scegli la cartella da analizzare";
        browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&browse);
        if (pidl) {
            wchar_t path[MAX_PATH]{};
            if (SHGetPathFromIDListW(pidl, path)) chosen = path;
            CoTaskMemFree(pidl);
        }
    }

    if (!chosen.empty()) {
        SetWindowTextW(g_pathEdit, chosen.c_str());
        UpdateButtons();
        StartScan();
    }
}

void LayoutControls(HWND hwnd) {
    RECT client{};
    GetClientRect(hwnd, &client);
    int width = client.right - client.left;
    int height = client.bottom - client.top;
    int margin = Scale(hwnd, 18);
    int gap = Scale(hwnd, 8);
    auto move = [](HWND control, int x, int y, int w, int h) {
        if (control) MoveWindow(control, x, y, std::max(0, w), std::max(0, h), TRUE);
    };

    move(g_title, margin, Scale(hwnd, 12), width - margin * 2, Scale(hwnd, 34));
    move(g_subtitle, margin, Scale(hwnd, 48), width - margin * 2, Scale(hwnd, 24));
    move(g_pathLabel, margin, Scale(hwnd, 82), width - margin * 2, Scale(hwnd, 22));

    int browseWidth = Scale(hwnd, 112);
    int analyzeWidth = Scale(hwnd, 132);
    int editWidth = width - margin * 2 - browseWidth - analyzeWidth - gap * 2;
    int pathY = Scale(hwnd, 106);
    int controlHeight = Scale(hwnd, 34);
    move(g_pathEdit, margin, pathY, editWidth, controlHeight);
    move(g_browse, margin + editWidth + gap, pathY, browseWidth, controlHeight);
    move(g_analyze, margin + editWidth + gap + browseWidth + gap, pathY, analyzeWidth, controlHeight);

    int optionsY = Scale(hwnd, 150);
    move(g_recursive, margin, optionsY, Scale(hwnd, 300), Scale(hwnd, 26));
    move(g_cancelScan, width - margin - Scale(hwnd, 150), optionsY - Scale(hwnd, 2),
         Scale(hwnd, 150), Scale(hwnd, 30));

    move(g_status, margin, Scale(hwnd, 184), width - margin * 2, Scale(hwnd, 42));
    move(g_progress, margin, Scale(hwnd, 228), width - margin * 2, Scale(hwnd, 14));

    int listY = Scale(hwnd, 252);
    int bottomArea = Scale(hwnd, 132);
    int listHeight = std::max(Scale(hwnd, 120), height - listY - bottomArea);
    move(g_list, margin, listY, width - margin * 2, listHeight);

    int row1Y = height - Scale(hwnd, 122);
    int row2Y = height - Scale(hwnd, 78);
    int buttonHeight = Scale(hwnd, 36);
    int available = width - margin * 2;
    int buttonWidth4 = (available - gap * 3) / 4;
    HWND row1[] = {g_closeNormal, g_terminateSelected, g_terminateAll, g_refresh};
    for (int i = 0; i < 4; ++i) {
        int x = margin + i * (buttonWidth4 + gap);
        int w = (i == 3) ? (margin + available - x) : buttonWidth4;
        move(row1[i], x, row1Y, w, buttonHeight);
    }
    int buttonWidth5 = (available - gap * 4) / 5;
    HWND row2[] = {g_rename, g_recycle, g_openFolder, g_contextMenu, g_admin};
    for (int i = 0; i < 5; ++i) {
        int x = margin + i * (buttonWidth5 + gap);
        int w = (i == 4) ? (margin + available - x) : buttonWidth5;
        move(row2[i], x, row2Y, w, buttonHeight);
    }
    move(g_footer, margin, height - Scale(hwnd, 32), width - margin * 2, Scale(hwnd, 24));

    if (g_list) {
        int listWidth = width - margin * 2;
        int processWidth = Scale(hwnd, 190);
        int pidWidth = Scale(hwnd, 72);
        int detailsWidth = std::max(Scale(hwnd, 220), listWidth / 3);
        int lockedWidth = std::max(Scale(hwnd, 180), listWidth - processWidth - pidWidth - detailsWidth - Scale(hwnd, 24));
        ListView_SetColumnWidth(g_list, 0, processWidth);
        ListView_SetColumnWidth(g_list, 1, pidWidth);
        ListView_SetColumnWidth(g_list, 2, lockedWidth);
        ListView_SetColumnWidth(g_list, 3, detailsWidth);
    }
}

void CreateControls(HWND hwnd) {
    g_title = CreateControl(L"STATIC", L"Sblocca Cartella", SS_LEFT, IDC_TITLE, hwnd);
    g_subtitle = CreateControl(L"STATIC",
                               L"Scopri quale programma sta usando una cartella e chiudilo per poterla rinominare o eliminare.",
                               SS_LEFT, IDC_SUBTITLE, hwnd);
    g_pathLabel = CreateControl(L"STATIC", L"Cartella da analizzare (puoi anche trascinarla qui sopra):",
                                SS_LEFT, IDC_PATH_LABEL, hwnd);
    g_pathEdit = CreateControl(L"EDIT", L"", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, IDC_PATH, hwnd, WS_EX_CLIENTEDGE);
    g_browse = CreateControl(L"BUTTON", L"Sfoglia...", BS_PUSHBUTTON | WS_TABSTOP, IDC_BROWSE, hwnd);
    g_analyze = CreateControl(L"BUTTON", L"Analizza", BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_ANALYZE, hwnd);
    g_recursive = CreateControl(L"BUTTON", L"Includi anche le sottocartelle",
                                BS_AUTOCHECKBOX | WS_TABSTOP, IDC_RECURSIVE, hwnd);
    SendMessageW(g_recursive, BM_SETCHECK, BST_CHECKED, 0);
    g_cancelScan = CreateControl(L"BUTTON", L"Annulla analisi", BS_PUSHBUTTON | WS_TABSTOP, IDC_CANCEL_SCAN, hwnd);
    g_status = CreateControl(L"STATIC", L"Scegli una cartella e premi Analizza.",
                             SS_LEFT, IDC_STATUS, hwnd);
    g_progress = CreateControl(PROGRESS_CLASSW, L"", PBS_SMOOTH, IDC_PROGRESS, hwnd);
    SendMessageW(g_progress, PBM_SETRANGE32, 0, 1000);

    g_list = CreateControl(WC_LISTVIEWW, L"",
                           LVS_REPORT | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP,
                           IDC_LIST, hwnd, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(g_list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    const wchar_t* columns[] = {L"Processo", L"PID", L"Elemento bloccato", L"Dettagli"};
    for (int i = 0; i < 4; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(columns[i]);
        column.cx = 160;
        column.iSubItem = i;
        ListView_InsertColumn(g_list, i, &column);
    }

    g_closeNormal = CreateControl(L"BUTTON", L"Chiudi normalmente", BS_PUSHBUTTON | WS_TABSTOP, IDC_CLOSE_NORMAL, hwnd);
    g_terminateSelected = CreateControl(L"BUTTON", L"Termina selezionati", BS_PUSHBUTTON | WS_TABSTOP, IDC_TERMINATE_SELECTED, hwnd);
    g_terminateAll = CreateControl(L"BUTTON", L"Termina tutti", BS_PUSHBUTTON | WS_TABSTOP, IDC_TERMINATE_ALL, hwnd);
    g_refresh = CreateControl(L"BUTTON", L"Aggiorna analisi", BS_PUSHBUTTON | WS_TABSTOP, IDC_REFRESH, hwnd);

    g_rename = CreateControl(L"BUTTON", L"Rinomina cartella", BS_PUSHBUTTON | WS_TABSTOP, IDC_RENAME, hwnd);
    g_recycle = CreateControl(L"BUTTON", L"Sposta nel Cestino", BS_PUSHBUTTON | WS_TABSTOP, IDC_RECYCLE, hwnd);
    g_openFolder = CreateControl(L"BUTTON", L"Apri cartella", BS_PUSHBUTTON | WS_TABSTOP, IDC_OPEN_FOLDER, hwnd);
    g_contextMenu = CreateControl(L"BUTTON", L"Tasto destro: aggiungi", BS_PUSHBUTTON | WS_TABSTOP, IDC_CONTEXT_MENU, hwnd);
    g_admin = CreateControl(L"BUTTON", L"Come amministratore", BS_PUSHBUTTON | WS_TABSTOP, IDC_ADMIN, hwnd);

    g_footer = CreateControl(L"STATIC",
                             L"La terminazione forzata può far perdere il lavoro non salvato. I processi critici di Windows non vengono chiusi.",
                             SS_LEFT, IDC_FOOTER, hwnd);

    g_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    AddTooltip(g_closeNormal, L"Chiede al programma di chiudersi normalmente, così può farti salvare il lavoro.");
    AddTooltip(g_terminateSelected, L"Forza la chiusura dei processi selezionati nella lista.");
    AddTooltip(g_terminateAll, L"Forza la chiusura di tutti i processi che bloccano la cartella, esclusi quelli critici.");
    AddTooltip(g_contextMenu, L"Aggiunge o rimuove la voce dal menu del tasto destro sulle cartelle.");
    AddTooltip(g_admin, L"Utile se un processo risponde “Accesso negato”.");
    AddTooltip(g_recycle, L"Sposta la cartella nel Cestino, non la elimina definitivamente.");

    CreateFonts(hwnd);
    ApplyFonts();
    UpdateContextMenuButton();
    UpdateButtons();
}

LRESULT CALLBACK MainWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            g_main = hwnd;
            CreateControls(hwnd);
            LayoutControls(hwnd);
            DragAcceptFiles(hwnd, TRUE);
            return 0;
        case WM_SIZE:
            LayoutControls(hwnd);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            info->ptMinTrackSize.x = Scale(hwnd, 900);
            info->ptMinTrackSize.y = Scale(hwnd, 620);
            return 0;
        }
        case WM_DPICHANGED: {
            const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            CreateFonts(hwnd);
            ApplyFonts();
            LayoutControls(hwnd);
            return 0;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int notification = HIWORD(wParam);
            if (id == IDC_PATH && notification == EN_CHANGE) {
                UpdateButtons();
                return 0;
            }
            switch (id) {
                case IDC_BROWSE: BrowseForFolder(); return 0;
                case IDC_ANALYZE:
                case IDC_REFRESH: StartScan(); return 0;
                case IDC_CANCEL_SCAN:
                    g_cancelRequested.store(true);
                    SetStatus(L"Sto annullando l'analisi...");
                    EnableWindow(g_cancelScan, FALSE);
                    return 0;
                case IDC_CLOSE_NORMAL: CloseSelectedNormally(); return 0;
                case IDC_TERMINATE_SELECTED: TerminateRows(false); return 0;
                case IDC_TERMINATE_ALL: TerminateRows(true); return 0;
                case IDC_RENAME: RenameTarget(); return 0;
                case IDC_RECYCLE: RecycleTarget(); return 0;
                case IDC_OPEN_FOLDER: OpenTarget(); return 0;
                case IDC_CONTEXT_MENU: ToggleContextMenu(); return 0;
                case IDC_ADMIN: RelaunchAsAdmin(); return 0;
                default: break;
            }
            break;
        }
        case WM_NOTIFY: {
            auto* header = reinterpret_cast<NMHDR*>(lParam);
            if (header->idFrom == IDC_LIST && header->code == LVN_ITEMCHANGED) {
                UpdateButtons();
                return 0;
            }
            if (header->idFrom == IDC_LIST && header->code == NM_DBLCLK) {
                auto rows = SelectedRows(false);
                if (!rows.empty()) {
                    std::wstring path = rows.front()->lockedPath;
                    if (PathExists(path)) {
                        std::wstring parameters = L"/select,\"" + path + L"\"";
                        ShellExecuteW(hwnd, L"open", L"explorer.exe", parameters.c_str(), nullptr, SW_SHOWNORMAL);
                    }
                }
                return 0;
            }
            break;
        }
        case WM_TIMER:
            if (wParam == TIMER_PROGRESS) {
                UpdateProgress();
                return 0;
            }
            if (wParam == TIMER_RESCAN) {
                KillTimer(hwnd, TIMER_RESCAN);
                if (!g_scanning && PathExists(CurrentTargetPath())) StartScan();
                return 0;
            }
            break;
        case WM_APP_SCAN_DONE:
            FinishScan(reinterpret_cast<ScanResult*>(lParam));
            return 0;
        case WM_APP_START_SCAN:
            StartScan();
            return 0;
        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wParam);
            wchar_t path[32768]{};
            if (DragQueryFileW(drop, 0, path, static_cast<UINT>(std::size(path))) > 0) {
                SetWindowTextW(g_pathEdit, path);
                UpdateButtons();
                if (!g_scanning) StartScan();
            }
            DragFinish(drop);
            return 0;
        }
        case WM_CLOSE:
            if (g_scanning) {
                int answer = MessageBoxW(hwnd, L"Un'analisi è in corso. Vuoi annullarla e chiudere il programma?",
                                         L"Sblocca Cartella", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
                if (answer != IDYES) return 0;
                g_cancelRequested.store(true);
                if (g_scanThread.joinable()) g_scanThread.join();
                g_scanning = false;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            DragAcceptFiles(hwnd, FALSE);
            DeleteFonts();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

void EnableDpiAwareness() {
    using SetContextFn = BOOL(WINAPI*)(HANDLE);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto setContext = reinterpret_cast<SetContextFn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (setContext) {
            // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4
            if (setContext(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) return;
        }
        auto setAware = reinterpret_cast<BOOL(WINAPI*)()>(GetProcAddress(user32, "SetProcessDPIAware"));
        if (setAware) setAware();
    }
}

std::wstring InitialPathFromCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring result;
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (!arg.empty() && arg[0] != L'-' && arg[0] != L'/') {
                result = arg;
                break;
            }
        }
        LocalFree(argv);
    }
    return result;
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int showCommand) {
    EnableDpiAwareness();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&controls);

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = MainWindowProc;
    windowClass.hInstance = instance;
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    if (!windowClass.hIcon) windowClass.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = kWindowClass;
    windowClass.hIconSm = windowClass.hIcon;
    if (!RegisterClassExW(&windowClass)) return 1;

    WNDCLASSEXW renameClass{};
    renameClass.cbSize = sizeof(renameClass);
    renameClass.lpfnWndProc = RenameWindowProc;
    renameClass.hInstance = instance;
    renameClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    renameClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    renameClass.lpszClassName = kRenameClass;
    RegisterClassExW(&renameClass);

    int width = 1040;
    int height = 700;
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = work.left + std::max(0L, ((work.right - work.left) - width) / 2);
    int y = work.top + std::max(0L, ((work.bottom - work.top) - height) / 2);

    HWND hwnd = CreateWindowExW(0, kWindowClass, L"Sblocca Cartella",
                                WS_OVERLAPPEDWINDOW,
                                x, y, width, height, nullptr, nullptr, instance, nullptr);
    if (!hwnd) {
        CoUninitialize();
        return 1;
    }

    int scaledWidth = Scale(hwnd, width);
    int scaledHeight = Scale(hwnd, height);
    if (scaledWidth != width || scaledHeight != height) {
        int scaledX = work.left + std::max(0L, ((work.right - work.left) - scaledWidth) / 2);
        int scaledY = work.top + std::max(0L, ((work.bottom - work.top) - scaledHeight) / 2);
        SetWindowPos(hwnd, nullptr, scaledX, scaledY, scaledWidth, scaledHeight,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    std::wstring initialPath = InitialPathFromCommandLine();
    if (!initialPath.empty()) {
        SetWindowTextW(g_pathEdit, FullPath(initialPath).c_str());
        UpdateButtons();
    }

    ShowWindow(hwnd, showCommand);
    UpdateWindow(hwnd);
    if (!initialPath.empty() && PathExists(FullPath(initialPath))) {
        PostMessageW(hwnd, WM_APP_START_SCAN, 0, 0);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    CoUninitialize();
    return static_cast<int>(msg.wParam);
}

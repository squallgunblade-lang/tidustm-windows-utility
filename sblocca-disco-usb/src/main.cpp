#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <restartmanager.h>
#include <tlhelp32.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <winioctl.h>
#include <algorithm>
#include <atomic>
#include <cwctype>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr wchar_t kWindowClass[] = L"SbloccaDiscoUSBWindow";
constexpr UINT WM_APP_SCAN_DONE = WM_APP + 1;
constexpr UINT_PTR TIMER_PROGRESS = 1;
constexpr UINT_PTR TIMER_RESCAN = 2;
constexpr UINT_PTR TIMER_REFRESH_DRIVES = 3;

enum ControlId {
    IDC_DRIVE = 1001,
    IDC_REFRESH_DRIVES,
    IDC_ANALYZE,
    IDC_CANCEL_SCAN,
    IDC_DRIVE_INFO,
    IDC_STATUS,
    IDC_PROGRESS,
    IDC_LIST,
    IDC_CLOSE_NORMAL,
    IDC_TERMINATE_SELECTED,
    IDC_TERMINATE_ALL,
    IDC_REFRESH_ANALYSIS,
    IDC_EJECT_SAFE,
    IDC_EJECT_FORCE,
    IDC_OPEN_DRIVE,
    IDC_ADMIN,
    IDC_TITLE,
    IDC_SUBTITLE,
    IDC_DRIVE_LABEL,
    IDC_FOOTER
};

struct DriveInfo {
    wchar_t letter = L'\0';
    std::wstring root;          // Drive root, for example E:
    std::wstring volumePath;    // Volume device path
    std::wstring label;
    std::wstring fileSystem;
    std::wstring deviceName;
    ULONGLONG totalBytes = 0;
    ULONGLONG freeBytes = 0;
    DWORD driveType = DRIVE_UNKNOWN;
    DWORD diskNumber = MAXDWORD;
    bool removable = false;
    bool usbBus = false;
    DEVINST devInst = 0;
};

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
    DriveInfo drive;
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
};

HWND g_main = nullptr;
HWND g_title = nullptr;
HWND g_subtitle = nullptr;
HWND g_driveLabel = nullptr;
HWND g_driveCombo = nullptr;
HWND g_refreshDrives = nullptr;
HWND g_analyze = nullptr;
HWND g_cancelScan = nullptr;
HWND g_driveInfo = nullptr;
HWND g_status = nullptr;
HWND g_progress = nullptr;
HWND g_list = nullptr;
HWND g_closeNormal = nullptr;
HWND g_terminateSelected = nullptr;
HWND g_terminateAll = nullptr;
HWND g_refreshAnalysis = nullptr;
HWND g_ejectSafe = nullptr;
HWND g_ejectForce = nullptr;
HWND g_openDrive = nullptr;
HWND g_admin = nullptr;
HWND g_footer = nullptr;
HWND g_tooltip = nullptr;

HFONT g_font = nullptr;
HFONT g_titleFont = nullptr;
HFONT g_smallFont = nullptr;

std::vector<DriveInfo> g_drives;
std::vector<LockRow> g_rows;
DriveInfo g_currentDrive;
bool g_hasCurrentDrive = false;
bool g_scanning = false;
std::thread g_scanThread;
std::atomic<bool> g_cancelRequested{false};
std::atomic<size_t> g_scanTotal{0};
std::atomic<size_t> g_scanDone{0};
std::atomic<size_t> g_scanFound{0};
std::atomic<int> g_scanPhase{0}; // 0 lettura, 1 file, 2 processi

std::wstring Trim(const std::wstring& value) {
    size_t begin = 0;
    while (begin < value.size() && std::iswspace(value[begin])) ++begin;
    size_t end = value.size();
    while (end > begin && std::iswspace(value[end - 1])) --end;
    return value.substr(begin, end - begin);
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

bool IsInsideOrEqual(const std::wstring& child, const std::wstring& parent) {
    std::wstring c = ToLower(NormalizeSlashes(child));
    std::wstring p = ToLower(NormalizeSlashes(parent));
    if (c == p) return true;
    if (p.size() == 3 && p[1] == L':' && p[2] == L'\\') {
        return c.rfind(p, 0) == 0;
    }
    return c.rfind(p + L"\\", 0) == 0;
}

std::wstring RelativeDisplayPath(const std::wstring& root, const std::wstring& path) {
    if (ToLower(NormalizeSlashes(root)) == ToLower(NormalizeSlashes(path))) {
        return L"(radice del disco)";
    }
    if (IsInsideOrEqual(path, root)) {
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

std::wstring FormatBytes(ULONGLONG bytes) {
    const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(units)) {
        value /= 1024.0;
        ++unit;
    }
    wchar_t buffer[64]{};
    if (unit == 0) {
        swprintf_s(buffer, L"%llu %s", bytes, units[unit]);
    } else if (value >= 100.0) {
        swprintf_s(buffer, L"%.0f %s", value, units[unit]);
    } else if (value >= 10.0) {
        swprintf_s(buffer, L"%.1f %s", value, units[unit]);
    } else {
        swprintf_s(buffer, L"%.2f %s", value, units[unit]);
    }
    std::wstring result(buffer);
    std::replace(result.begin(), result.end(), L'.', L',');
    return result;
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
    HWND controls[] = {g_subtitle, g_driveLabel, g_driveCombo, g_refreshDrives, g_analyze,
                       g_cancelScan, g_driveInfo, g_status, g_list, g_closeNormal,
                       g_terminateSelected, g_terminateAll, g_refreshAnalysis,
                       g_ejectSafe, g_ejectForce, g_openDrive, g_admin};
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

wchar_t SystemDriveLetter() {
    wchar_t windowsDir[MAX_PATH]{};
    if (GetWindowsDirectoryW(windowsDir, MAX_PATH) && windowsDir[1] == L':') {
        return static_cast<wchar_t>(std::towupper(windowsDir[0]));
    }
    return L'C';
}

std::wstring DescriptorString(const std::vector<BYTE>& buffer, DWORD offset) {
    if (offset == 0 || offset >= buffer.size()) return L"";
    const char* text = reinterpret_cast<const char*>(buffer.data() + offset);
    size_t maxLength = buffer.size() - offset;
    size_t length = 0;
    while (length < maxLength && text[length] != '\0') ++length;
    if (length == 0) return L"";
    int needed = MultiByteToWideChar(CP_ACP, 0, text, static_cast<int>(length), nullptr, 0);
    if (needed <= 0) return L"";
    std::wstring result(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text, static_cast<int>(length), result.data(), needed);
    return Trim(result);
}

bool QueryDriveDevice(DriveInfo& drive) {
    HANDLE handle = CreateFileW(drive.volumePath.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;

    STORAGE_DEVICE_NUMBER number{};
    DWORD returned = 0;
    if (DeviceIoControl(handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                        &number, sizeof(number), &returned, nullptr)) {
        drive.diskNumber = number.DeviceNumber;
    }

    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;
    std::vector<BYTE> buffer(4096);
    if (DeviceIoControl(handle, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query),
                        buffer.data(), static_cast<DWORD>(buffer.size()), &returned, nullptr) &&
        returned >= sizeof(STORAGE_DEVICE_DESCRIPTOR)) {
        const auto* descriptor = reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buffer.data());
        drive.removable = drive.removable || descriptor->RemovableMedia != FALSE;
        drive.usbBus = descriptor->BusType == BusTypeUsb;
        std::wstring vendor = DescriptorString(buffer, descriptor->VendorIdOffset);
        std::wstring product = DescriptorString(buffer, descriptor->ProductIdOffset);
        drive.deviceName = Trim(vendor + L" " + product);
    }

    CloseHandle(handle);
    return true;
}

DEVINST FindDiskDevInst(DWORD diskNumber) {
    if (diskNumber == MAXDWORD) return 0;
    HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVINTERFACE_DISK, nullptr, nullptr,
                                            DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE) return 0;

    DEVINST found = 0;
    SP_DEVICE_INTERFACE_DATA interfaceData{};
    interfaceData.cbSize = sizeof(interfaceData);
    for (DWORD index = 0;
         SetupDiEnumDeviceInterfaces(devices, nullptr, &GUID_DEVINTERFACE_DISK, index, &interfaceData);
         ++index) {
        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, nullptr, 0, &required, nullptr);
        if (required == 0) continue;
        std::vector<BYTE> detailBuffer(required);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(detailBuffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA deviceInfo{};
        deviceInfo.cbSize = sizeof(deviceInfo);
        if (!SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, detail, required,
                                              nullptr, &deviceInfo)) {
            continue;
        }
        HANDLE handle = CreateFileW(detail->DevicePath, GENERIC_READ,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) continue;
        STORAGE_DEVICE_NUMBER number{};
        DWORD returned = 0;
        bool match = DeviceIoControl(handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                                     &number, sizeof(number), &returned, nullptr) &&
                     number.DeviceNumber == diskNumber;
        CloseHandle(handle);
        if (match) {
            found = deviceInfo.DevInst;
            break;
        }
    }
    SetupDiDestroyDeviceInfoList(devices);
    return found;
}

std::vector<DriveInfo> EnumerateUsbDrives() {
    std::vector<DriveInfo> drives;
    DWORD mask = GetLogicalDrives();
    wchar_t systemLetter = SystemDriveLetter();

    for (int i = 0; i < 26; ++i) {
        if ((mask & (1u << i)) == 0) continue;
        wchar_t letter = static_cast<wchar_t>(L'A' + i);
        if (letter == systemLetter) continue;

        DriveInfo drive;
        drive.letter = letter;
        drive.root = std::wstring(1, letter) + L":\\";
        drive.volumePath = L"\\\\.\\" + std::wstring(1, letter) + L":";
        drive.driveType = GetDriveTypeW(drive.root.c_str());
        if (drive.driveType == DRIVE_CDROM || drive.driveType == DRIVE_REMOTE ||
            drive.driveType == DRIVE_RAMDISK || drive.driveType == DRIVE_NO_ROOT_DIR) {
            continue;
        }
        drive.removable = drive.driveType == DRIVE_REMOVABLE;

        wchar_t label[MAX_PATH + 1]{};
        wchar_t fileSystem[MAX_PATH + 1]{};
        DWORD serial = 0;
        DWORD maxComponent = 0;
        DWORD flags = 0;
        if (GetVolumeInformationW(drive.root.c_str(), label, MAX_PATH + 1, &serial,
                                  &maxComponent, &flags, fileSystem, MAX_PATH + 1)) {
            drive.label = label;
            drive.fileSystem = fileSystem;
        }

        ULARGE_INTEGER freeAvailable{};
        ULARGE_INTEGER total{};
        ULARGE_INTEGER free{};
        if (GetDiskFreeSpaceExW(drive.root.c_str(), &freeAvailable, &total, &free)) {
            drive.totalBytes = total.QuadPart;
            drive.freeBytes = free.QuadPart;
        }

        QueryDriveDevice(drive);
        if (!drive.removable && !drive.usbBus) continue;
        drive.devInst = FindDiskDevInst(drive.diskNumber);
        drives.push_back(std::move(drive));
    }
    return drives;
}

std::wstring DriveDisplayName(const DriveInfo& drive) {
    std::wstring name = std::wstring(1, drive.letter) + L":";
    if (!drive.label.empty()) name += L"  " + drive.label;
    if (!drive.deviceName.empty()) name += L"  —  " + drive.deviceName;
    if (drive.usbBus) name += L"  [USB]";
    else if (drive.removable) name += L"  [Rimovibile]";
    return name;
}

std::wstring DriveDetailsText(const DriveInfo& drive) {
    std::wstring text = L"Disco " + std::wstring(1, drive.letter) + L":";
    if (!drive.label.empty()) text += L" • " + drive.label;
    if (!drive.fileSystem.empty()) text += L" • " + drive.fileSystem;
    if (drive.totalBytes > 0) {
        text += L" • " + FormatBytes(drive.freeBytes) + L" liberi su " +
                FormatBytes(drive.totalBytes);
    }
    if (!drive.deviceName.empty()) text += L" • " + drive.deviceName;
    text += drive.usbBus ? L" • Collegamento USB" : L" • Unità rimovibile";
    return text;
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
// una cartella del disco come cartella di lavoro, per esempio un terminale.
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

bool ShouldSkipFolder(const std::wstring& root, const std::wstring& folder) {
    std::wstring relative = ToLower(RelativeDisplayPath(root, folder));
    return relative == L"system volume information" || relative == L"$recycle.bin" ||
           relative == L"recycler";
}

void ScanWorker(DriveInfo drive, HWND hwnd) {
    auto result = std::make_unique<ScanResult>();
    result->drive = drive;
    g_scanPhase.store(0);
    g_scanTotal.store(0);
    g_scanDone.store(0);
    g_scanFound.store(0);

    if (GetDriveTypeW(drive.root.c_str()) == DRIVE_NO_ROOT_DIR) {
        result->error = L"Il disco " + std::wstring(1, drive.letter) +
                        L": non è più collegato oppure non è accessibile.";
        PostMessageW(hwnd, WM_APP_SCAN_DONE, 0, reinterpret_cast<LPARAM>(result.release()));
        return;
    }

    // Restart Manager accetta percorsi di file, non l'intero volume:
    // elenchiamo i file e li controlliamo in gruppi, isolando quelli bloccati.
    std::vector<std::wstring> resources;
    resources.reserve(8192);
    std::vector<std::wstring> stack;
    stack.push_back(drive.root);
    while (!stack.empty() && !g_cancelRequested.load()) {
        std::wstring folder = stack.back();
        stack.pop_back();
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW(JoinPath(folder, L"*").c_str(), &data);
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
                std::wstring lowerName = ToLower(name);
                if (lowerName != L"pagefile.sys" && lowerName != L"hiberfil.sys" &&
                    lowerName != L"swapfile.sys") {
                    resources.push_back(full);
                }
            } else if (!isReparse && !ShouldSkipFolder(drive.root, full)) {
                stack.push_back(full);
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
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
        for (const auto& process : processes) {
            if (process.pid == GetCurrentProcessId()) continue;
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

    if (!g_cancelRequested.load()) {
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

                    std::wstring exe = ProcessImagePath(pid);
                    std::wstring cwd = ProcessCurrentDirectory(pid);
                    bool runningFromDrive = !exe.empty() && IsInsideOrEqual(exe, drive.root);
                    bool cwdOnDrive = !cwd.empty() && IsInsideOrEqual(cwd, drive.root);
                    if (!runningFromDrive && !cwdOnDrive) continue;

                    LockRow row;
                    row.pid = pid;
                    row.startTime = ProcessStartTime(pid);
                    row.lockedPath = cwdOnDrive ? cwd : exe;
                    row.exePath = exe;
                    row.processName = exe.empty() ? std::wstring(entry.szExeFile) : BaseName(exe);
                    if (row.processName.empty()) {
                        row.processName = L"Processo " + std::to_wstring(pid);
                    }
                    row.appType = ToLower(row.processName) == L"explorer.exe" ? RmExplorer
                                                                               : RmUnknownApp;
                    if (runningFromDrive && cwdOnDrive) {
                        row.details = L"Programma avviato dal disco e cartella di lavoro sul disco";
                    } else if (runningFromDrive) {
                        row.details = L"Programma avviato dal disco";
                    } else {
                        row.details = L"Cartella di lavoro sul disco";
                    }
                    if (!exe.empty()) row.details += L" • " + exe;
                    result->rows.push_back(std::move(row));
                    g_scanFound.store(result->rows.size());
                } while (Process32NextW(snapshot, &entry));
            }
            CloseHandle(snapshot);
        }
    }

    result->cancelled = g_cancelRequested.load();
    result->scanned = result->cancelled ? g_scanDone.load() : resources.size();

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

void UpdateAdminButton() {
    if (!g_admin) return;
    bool elevated = IsElevated();
    SetWindowTextW(g_admin, elevated ? L"Amministratore attivo" : L"Come amministratore");
    EnableWindow(g_admin, !elevated && !g_scanning);
}

const DriveInfo* SelectedDrive() {
    if (!g_driveCombo) return nullptr;
    LRESULT index = SendMessageW(g_driveCombo, CB_GETCURSEL, 0, 0);
    if (index == CB_ERR || index < 0 || static_cast<size_t>(index) >= g_drives.size()) return nullptr;
    return &g_drives[static_cast<size_t>(index)];
}

void UpdateButtons() {
    int selected = g_list ? ListView_GetSelectedCount(g_list) : 0;
    bool hasDrive = SelectedDrive() != nullptr;
    bool hasRows = !g_rows.empty();
    EnableWindow(g_driveCombo, !g_scanning);
    EnableWindow(g_refreshDrives, !g_scanning);
    EnableWindow(g_analyze, !g_scanning && hasDrive);
    EnableWindow(g_cancelScan, g_scanning);
    EnableWindow(g_closeNormal, !g_scanning && selected > 0);
    EnableWindow(g_terminateSelected, !g_scanning && selected > 0);
    EnableWindow(g_terminateAll, !g_scanning && hasRows);
    EnableWindow(g_refreshAnalysis, !g_scanning && hasDrive);
    EnableWindow(g_ejectSafe, !g_scanning && hasDrive);
    EnableWindow(g_ejectForce, !g_scanning && hasDrive);
    EnableWindow(g_openDrive, !g_scanning && hasDrive);
    UpdateAdminButton();
}

void PopulateList() {
    ListView_DeleteAllItems(g_list);
    std::wstring root = g_hasCurrentDrive ? g_currentDrive.root : L"";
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
        std::wstring locked = root.empty() ? row.lockedPath
                                           : RelativeDisplayPath(root, row.lockedPath);
        ListView_SetItemText(g_list, index, 1, const_cast<LPWSTR>(pid.c_str()));
        ListView_SetItemText(g_list, index, 2, const_cast<LPWSTR>(locked.c_str()));
        ListView_SetItemText(g_list, index, 3, const_cast<LPWSTR>(row.details.c_str()));
    }
    UpdateButtons();
}

void RefreshDrives(wchar_t preferredLetter = L'\0', bool announce = true) {
    if (g_scanning) return;
    if (preferredLetter == L'\0') {
        const DriveInfo* current = SelectedDrive();
        if (current) preferredLetter = current->letter;
    }
    g_drives = EnumerateUsbDrives();
    SendMessageW(g_driveCombo, CB_RESETCONTENT, 0, 0);
    int selectIndex = -1;
    for (size_t i = 0; i < g_drives.size(); ++i) {
        std::wstring name = DriveDisplayName(g_drives[i]);
        SendMessageW(g_driveCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        if (preferredLetter != L'\0' && g_drives[i].letter == preferredLetter) {
            selectIndex = static_cast<int>(i);
        }
    }
    if (selectIndex < 0 && !g_drives.empty()) selectIndex = 0;
    if (selectIndex >= 0) SendMessageW(g_driveCombo, CB_SETCURSEL, selectIndex, 0);

    const DriveInfo* selected = SelectedDrive();
    if (selected) {
        SetWindowTextW(g_driveInfo, DriveDetailsText(*selected).c_str());
        if (announce) {
            SetStatus(L"Seleziona il disco e premi “Analizza blocchi”, oppure prova subito “Espelli in sicurezza”.");
        }
    } else {
        SetWindowTextW(g_driveInfo, L"Nessun disco USB o rimovibile trovato. Collega il disco e premi “Aggiorna dischi”.");
        if (announce) SetStatus(L"Nessun disco USB trovato.");
    }
    UpdateButtons();
}

void OnDriveSelectionChanged() {
    const DriveInfo* selected = SelectedDrive();
    if (selected) SetWindowTextW(g_driveInfo, DriveDetailsText(*selected).c_str());
    if (!g_scanning) {
        g_rows.clear();
        g_hasCurrentDrive = false;
        PopulateList();
        SendMessageW(g_progress, PBM_SETPOS, 0, 0);
        SetStatus(L"Premi “Analizza blocchi” per scoprire chi sta usando il disco.");
    }
    UpdateButtons();
}

void StartScan() {
    if (g_scanning) return;
    const DriveInfo* selected = SelectedDrive();
    if (!selected) {
        MessageBoxW(g_main, L"Collega e seleziona prima un disco USB.", L"Sblocca Disco USB",
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    DriveInfo drive = *selected;
    g_currentDrive = drive;
    g_hasCurrentDrive = true;
    g_rows.clear();
    PopulateList();
    g_scanning = true;
    g_cancelRequested.store(false);
    g_scanTotal.store(0);
    g_scanDone.store(0);
    g_scanFound.store(0);
    g_scanPhase.store(0);
    SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    SetStatus(L"Sto leggendo il contenuto del disco " + std::wstring(1, drive.letter) + L": ...");
    UpdateButtons();
    SetTimer(g_main, TIMER_PROGRESS, 180, nullptr);
    if (g_scanThread.joinable()) g_scanThread.join();
    g_scanThread = std::thread(ScanWorker, drive, g_main);
}

void FinishScan(ScanResult* rawResult) {
    std::unique_ptr<ScanResult> result(rawResult);
    if (g_scanThread.joinable()) g_scanThread.join();
    KillTimer(g_main, TIMER_PROGRESS);
    g_scanning = false;
    g_currentDrive = result->drive;
    g_hasCurrentDrive = true;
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
                 L" file e i programmi aperti: premi “Espelli in sicurezza”.";
    } else {
        status = L"Trovati " + FormatNumber(g_rows.size()) + L" blocchi da " +
                 FormatNumber(pids.size()) +
                 L" processi. Chiudili normalmente se possibile, poi espelli il disco.";
    }
    if (result->inaccessible > 0) {
        status += L" Cartelle non leggibili: " + FormatNumber(result->inaccessible) + L".";
    }
    if (result->skipped > 0) {
        status += L" File non verificabili: " + FormatNumber(result->skipped) + L".";
    }
    std::wstring ownExe = OwnExePath();
    if (!ownExe.empty() && IsInsideOrEqual(ownExe, result->drive.root)) {
        status += L" Attenzione: Sblocca Disco USB si trova su questo disco; copialo sul PC e riavvialo da lì prima di espellerlo.";
    }
    SetStatus(status);
    UpdateButtons();
}

void UpdateProgress() {
    if (!g_scanning) return;
    if (g_scanPhase.load() == 0) {
        SetStatus(L"Sto leggendo il contenuto del disco...");
        return;
    }
    if (g_scanPhase.load() == 2) {
        SendMessageW(g_progress, PBM_SETPOS, 1000, 0);
        SetStatus(L"Controllo programmi avviati dal disco e cartelle di lavoro... Blocchi trovati: " +
                  FormatNumber(g_scanFound.load()));
        return;
    }
    size_t total = g_scanTotal.load();
    size_t done = std::min(g_scanDone.load(), total);
    int pos = total == 0 ? 1000 : static_cast<int>((done * 1000) / total);
    SendMessageW(g_progress, PBM_SETPOS, pos, 0);
    SetStatus(L"Controllati " + FormatNumber(done) + L" di " + FormatNumber(total) +
              L" file • Blocchi trovati: " + FormatNumber(g_scanFound.load()));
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
                    L"Sblocca Disco USB", MB_OK | MB_ICONINFORMATION);
        return;
    }
    CloseWindowsContext context;
    context.pids = pids;
    EnumWindows(CloseWindowCallback, reinterpret_cast<LPARAM>(&context));
    if (context.windowsClosed == 0) {
        MessageBoxW(g_main,
                    L"Non ho trovato finestre visibili da chiudere. Il programma potrebbe essere in background: usa “Termina selezionati” per forzarlo.",
                    L"Sblocca Disco USB", MB_OK | MB_ICONINFORMATION);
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
        if (lastError == ERROR_SERVICE_NOT_ACTIVE) ok = true;
        else error = ErrorText(lastError);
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
        message += L"\n\nChiudere un processo critico potrebbe bloccare o riavviare il PC.";
        MessageBoxW(g_main, message.c_str(), L"Sblocca Disco USB", MB_OK | MB_ICONWARNING);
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
    if (MessageBoxW(g_main, message.c_str(), L"Conferma chiusura",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }

    int succeeded = 0;
    std::vector<std::wstring> failures;
    for (const LockRow* row : services) {
        std::wstring error;
        if (StopWindowsService(row->serviceName, error)) ++succeeded;
        else failures.push_back(L"Servizio " + row->serviceName + L": " + error);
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
    if (succeeded > 0) report = L"Chiusi/fermati: " + std::to_wstring(succeeded) + L".";
    if (!failures.empty()) {
        if (!report.empty()) report += L"\n\n";
        report += L"Non riusciti:\n";
        for (const auto& failure : failures) report += L"• " + failure + L"\n";
        if (!IsElevated()) report += L"\nSe vedi “Accesso negato”, premi “Come amministratore” e riprova.";
    }
    if (!report.empty()) {
        MessageBoxW(g_main, report.c_str(), L"Sblocca Disco USB",
                    MB_OK | (failures.empty() ? MB_ICONINFORMATION : MB_ICONWARNING));
    }
    SetStatus(L"Aggiorno l'analisi per verificare se il disco è libero...");
    SetTimer(g_main, TIMER_RESCAN, 900, nullptr);
}

struct EjectOutcome {
    bool success = false;
    bool dismounted = false;
    std::wstring message;
};

std::vector<DriveInfo> VolumesOnSameDisk(const DriveInfo& selected) {
    std::vector<DriveInfo> volumes;
    if (selected.diskNumber == MAXDWORD) {
        volumes.push_back(selected);
        return volumes;
    }
    for (const auto& drive : g_drives) {
        if (drive.diskNumber == selected.diskNumber) volumes.push_back(drive);
    }
    if (volumes.empty()) volumes.push_back(selected);
    return volumes;
}

EjectOutcome TryEject(const DriveInfo& selected, bool force) {
    EjectOutcome outcome;
    std::vector<DriveInfo> volumes = VolumesOnSameDisk(selected);
    std::vector<HANDLE> handles;
    std::vector<std::wstring> failures;

    for (const auto& volume : volumes) {
        HANDLE handle = CreateFileW(volume.volumePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();
            // Senza privilegi elevati alcuni volumi possono rifiutare l'apertura
            // in scrittura. Proviamo comunque la rimozione PnP più sotto.
            failures.push_back(std::wstring(1, volume.letter) + L": apertura volume: " + ErrorText(error));
            continue;
        }
        handles.push_back(handle);

        FlushFileBuffers(handle);

        DWORD returned = 0;
        bool locked = false;
        for (int attempt = 0; attempt < (force ? 3 : 10); ++attempt) {
            if (DeviceIoControl(handle, FSCTL_LOCK_VOLUME, nullptr, 0,
                                nullptr, 0, &returned, nullptr)) {
                locked = true;
                break;
            }
            Sleep(250);
        }
        if (!locked && !force) {
            failures.push_back(std::wstring(1, volume.letter) +
                               L": Windows non concede il blocco del volume; qualche programma lo sta ancora usando.");
            continue;
        }

        if (DeviceIoControl(handle, FSCTL_DISMOUNT_VOLUME, nullptr, 0,
                            nullptr, 0, &returned, nullptr)) {
            outcome.dismounted = true;
        } else if (!force) {
            failures.push_back(std::wstring(1, volume.letter) + L": smontaggio volume: " +
                               ErrorText(GetLastError()));
            continue;
        }

        PREVENT_MEDIA_REMOVAL prevent{};
        prevent.PreventMediaRemoval = FALSE;
        DeviceIoControl(handle, IOCTL_STORAGE_MEDIA_REMOVAL, &prevent, sizeof(prevent),
                        nullptr, 0, &returned, nullptr);
        DeviceIoControl(handle, IOCTL_STORAGE_EJECT_MEDIA, nullptr, 0,
                        nullptr, 0, &returned, nullptr);
    }

    // La rimozione PnP è il passaggio decisivo per dischi e chiavette USB:
    // chiede a Windows di rimuovere l'intero dispositivo, non solo una partizione.
    DEVINST devInst = selected.devInst;
    if (devInst == 0) devInst = FindDiskDevInst(selected.diskNumber);
    bool pnpRemoved = false;
    std::wstring vetoMessage;
    if (devInst != 0) {
        PNP_VETO_TYPE vetoType = PNP_VetoTypeUnknown;
        wchar_t vetoName[MAX_PATH]{};
        CONFIGRET rc = CM_Request_Device_EjectW(devInst, &vetoType, vetoName, MAX_PATH, 0);
        if (rc == CR_SUCCESS) {
            pnpRemoved = true;
        } else {
            vetoMessage = L"Windows ha rifiutato la rimozione del dispositivo";
            if (vetoName[0] != L'\0') vetoMessage += L" (" + std::wstring(vetoName) + L")";
            vetoMessage += L".";
        }
    }

    for (HANDLE handle : handles) CloseHandle(handle);

    // Diamo a Windows un momento per aggiornare lettere e dispositivi.
    for (int attempt = 0; attempt < 12; ++attempt) {
        if (GetDriveTypeW(selected.root.c_str()) == DRIVE_NO_ROOT_DIR) {
            outcome.success = true;
            break;
        }
        Sleep(250);
    }
    if (pnpRemoved) outcome.success = true;

    if (outcome.success) {
        outcome.message = force
            ? L"Disco scollegato forzatamente. Ora puoi rimuovere fisicamente il cavo o la chiavetta."
            : L"Espulsione sicura completata. Ora puoi rimuovere fisicamente il cavo o la chiavetta.";
        return outcome;
    }

    outcome.message = L"Non sono riuscito a scollegare il disco.";
    if (!vetoMessage.empty()) outcome.message += L"\n\n" + vetoMessage;
    if (!failures.empty()) {
        outcome.message += L"\n\nDettagli:";
        for (const auto& failure : failures) outcome.message += L"\n• " + failure;
    }
    outcome.message += L"\n\nPremi “Analizza blocchi”, chiudi i programmi trovati e riprova.";
    if (!IsElevated()) {
        outcome.message += L" Se il problema continua, riapri il programma come amministratore.";
    }
    return outcome;
}

void EjectSelected(bool force) {
    const DriveInfo* selectedPtr = SelectedDrive();
    if (!selectedPtr) return;
    DriveInfo selected = *selectedPtr;

    std::wstring ownExe = OwnExePath();
    if (!ownExe.empty() && IsInsideOrEqual(ownExe, selected.root)) {
        MessageBoxW(g_main,
                    L"Sblocca Disco USB si trova sul disco che vuoi espellere, quindi Windows non può scollegarlo mentre il programma è aperto.\n\nCopia SbloccaDiscoUSB.exe sul Desktop o in una cartella del PC, chiudi questa copia e riavvialo da lì.",
                    L"Sblocca Disco USB", MB_OK | MB_ICONWARNING);
        return;
    }

    if (!force && g_hasCurrentDrive && g_currentDrive.letter == selected.letter && !g_rows.empty()) {
        int answer = MessageBoxW(g_main,
                                 L"L'ultima analisi ha trovato programmi che stanno usando questo disco.\n\nVuoi provare comunque l'espulsione sicura?",
                                 L"Espulsione sicura", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
        if (answer != IDYES) return;
    }

    if (force) {
        std::wstring first =
            L"ATTENZIONE: lo scollegamento forzato può interrompere scritture in corso e causare perdita o danneggiamento dei dati.\n\n"
            L"Usalo solo se hai già salvato e chiuso i programmi e Windows continua a rifiutare la rimozione sicura.\n\n"
            L"Vuoi continuare?";
        if (MessageBoxW(g_main, first.c_str(), L"Forza scollegamento",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
            return;
        }
        std::wstring second =
            L"Conferma definitiva: forzo lo scollegamento del disco " +
            std::wstring(1, selected.letter) + L": ?";
        if (MessageBoxW(g_main, second.c_str(), L"Conferma definitiva",
                        MB_YESNO | MB_ICONERROR | MB_DEFBUTTON2) != IDYES) {
            return;
        }
    }

    SetStatus(force ? L"Scollegamento forzato in corso..."
                    : L"Sincronizzo i dati e chiedo a Windows l'espulsione sicura...");
    UpdateWindow(g_main);
    EjectOutcome outcome = TryEject(selected, force);
    MessageBoxW(g_main, outcome.message.c_str(), L"Sblocca Disco USB",
                MB_OK | (outcome.success ? MB_ICONINFORMATION : MB_ICONWARNING));
    if (outcome.success) {
        g_rows.clear();
        g_hasCurrentDrive = false;
        PopulateList();
        SendMessageW(g_progress, PBM_SETPOS, 0, 0);
        SetTimer(g_main, TIMER_REFRESH_DRIVES, 700, nullptr);
    } else {
        SetStatus(L"Disco ancora collegato. Analizza i blocchi e chiudi i programmi trovati.");
        RefreshDrives(selected.letter, false);
    }
    UpdateButtons();
}

void OpenSelectedDrive() {
    const DriveInfo* selected = SelectedDrive();
    if (!selected) return;
    ShellExecuteW(g_main, L"open", selected->root.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void RelaunchAsAdmin() {
    if (IsElevated()) return;
    std::wstring exe = OwnExePath();
    std::wstring parameters;
    const DriveInfo* selected = SelectedDrive();
    if (selected) parameters = std::wstring(1, selected->letter) + L":";
    HINSTANCE result = ShellExecuteW(g_main, L"runas", exe.c_str(),
                                     parameters.empty() ? nullptr : parameters.c_str(),
                                     nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) > 32) {
        DestroyWindow(g_main);
    } else {
        MessageBoxW(g_main,
                    L"Non sono riuscito a riaprire il programma come amministratore. Puoi farlo con tasto destro sull'eseguibile → “Esegui come amministratore”.",
                    L"Sblocca Disco USB", MB_OK | MB_ICONWARNING);
    }
}

void LayoutControls(HWND hwnd) {
    RECT rect{};
    GetClientRect(hwnd, &rect);
    int width = rect.right - rect.left;
    int height = rect.bottom - rect.top;
    int margin = Scale(hwnd, 18);
    int gap = Scale(hwnd, 10);
    int contentWidth = std::max(Scale(hwnd, 320), width - margin * 2);

    int y = margin;
    MoveWindow(g_title, margin, y, contentWidth, Scale(hwnd, 34), TRUE);
    y += Scale(hwnd, 36);
    MoveWindow(g_subtitle, margin, y, contentWidth, Scale(hwnd, 42), TRUE);
    y += Scale(hwnd, 48);

    MoveWindow(g_driveLabel, margin, y + Scale(hwnd, 5), Scale(hwnd, 92), Scale(hwnd, 24), TRUE);
    int refreshWidth = Scale(hwnd, 132);
    int analyzeWidth = Scale(hwnd, 150);
    int cancelWidth = Scale(hwnd, 132);
    int comboWidth = std::max(Scale(hwnd, 220),
                              contentWidth - Scale(hwnd, 92) - refreshWidth - analyzeWidth -
                                  cancelWidth - gap * 3);
    int x = margin + Scale(hwnd, 92);
    MoveWindow(g_driveCombo, x, y, comboWidth, Scale(hwnd, 360), TRUE);
    x += comboWidth + gap;
    MoveWindow(g_refreshDrives, x, y, refreshWidth, Scale(hwnd, 32), TRUE);
    x += refreshWidth + gap;
    MoveWindow(g_analyze, x, y, analyzeWidth, Scale(hwnd, 32), TRUE);
    x += analyzeWidth + gap;
    MoveWindow(g_cancelScan, x, y, cancelWidth, Scale(hwnd, 32), TRUE);
    y += Scale(hwnd, 40);

    MoveWindow(g_driveInfo, margin, y, contentWidth, Scale(hwnd, 24), TRUE);
    y += Scale(hwnd, 28);
    MoveWindow(g_status, margin, y, contentWidth, Scale(hwnd, 42), TRUE);
    y += Scale(hwnd, 46);
    MoveWindow(g_progress, margin, y, contentWidth, Scale(hwnd, 18), TRUE);
    y += Scale(hwnd, 28);

    int footerHeight = Scale(hwnd, 34);
    int buttonRowsHeight = Scale(hwnd, 84);
    int listHeight = std::max(Scale(hwnd, 150),
                              height - y - buttonRowsHeight - footerHeight - margin - gap * 2);
    MoveWindow(g_list, margin, y, contentWidth, listHeight, TRUE);

    int columnWidths[] = {Scale(hwnd, 190), Scale(hwnd, 76),
                          std::max(Scale(hwnd, 260), contentWidth - Scale(hwnd, 650)),
                          Scale(hwnd, 360)};
    for (int i = 0; i < 4; ++i) {
        ListView_SetColumnWidth(g_list, i, columnWidths[i]);
    }
    y += listHeight + gap;

    int firstRowButtons = 4;
    int buttonWidth = (contentWidth - gap * (firstRowButtons - 1)) / firstRowButtons;
    HWND firstRow[] = {g_closeNormal, g_terminateSelected, g_terminateAll, g_refreshAnalysis};
    x = margin;
    for (HWND button : firstRow) {
        MoveWindow(button, x, y, buttonWidth, Scale(hwnd, 34), TRUE);
        x += buttonWidth + gap;
    }
    y += Scale(hwnd, 42);

    int secondRowButtons = 4;
    buttonWidth = (contentWidth - gap * (secondRowButtons - 1)) / secondRowButtons;
    HWND secondRow[] = {g_ejectSafe, g_ejectForce, g_openDrive, g_admin};
    x = margin;
    for (HWND button : secondRow) {
        MoveWindow(button, x, y, buttonWidth, Scale(hwnd, 34), TRUE);
        x += buttonWidth + gap;
    }
    y += Scale(hwnd, 42);
    MoveWindow(g_footer, margin, y, contentWidth, footerHeight, TRUE);
}

void CreateControls(HWND hwnd) {
    g_title = CreateControl(L"STATIC", L"Sblocca Disco USB", SS_LEFT, IDC_TITLE, hwnd);
    g_subtitle = CreateControl(
        L"STATIC",
        L"Scopri quale programma impedisce la rimozione sicura di un disco esterno USB, chiudilo in modo controllato ed espelli il disco.",
        SS_LEFT | SS_NOPREFIX, IDC_SUBTITLE, hwnd);
    g_driveLabel = CreateControl(L"STATIC", L"Disco USB:", SS_LEFT, IDC_DRIVE_LABEL, hwnd);
    g_driveCombo = CreateControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL,
                                 IDC_DRIVE, hwnd);
    g_refreshDrives = CreateControl(L"BUTTON", L"Aggiorna dischi", BS_PUSHBUTTON | WS_TABSTOP,
                                    IDC_REFRESH_DRIVES, hwnd);
    g_analyze = CreateControl(L"BUTTON", L"Analizza blocchi", BS_DEFPUSHBUTTON | WS_TABSTOP,
                              IDC_ANALYZE, hwnd);
    g_cancelScan = CreateControl(L"BUTTON", L"Annulla analisi", BS_PUSHBUTTON | WS_TABSTOP,
                                 IDC_CANCEL_SCAN, hwnd);
    g_driveInfo = CreateControl(L"STATIC", L"", SS_LEFT | SS_NOPREFIX | SS_ENDELLIPSIS,
                                IDC_DRIVE_INFO, hwnd);
    g_status = CreateControl(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, IDC_STATUS, hwnd);
    g_progress = CreateControl(PROGRESS_CLASSW, L"", PBS_SMOOTH, IDC_PROGRESS, hwnd);
    SendMessageW(g_progress, PBM_SETRANGE32, 0, 1000);

    g_list = CreateControl(WC_LISTVIEWW, L"",
                           LVS_REPORT | LVS_SHOWSELALWAYS | WS_TABSTOP | WS_BORDER,
                           IDC_LIST, hwnd, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(g_list,
                                      LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    const wchar_t* columns[] = {L"Processo", L"PID", L"Elemento bloccato sul disco", L"Dettagli"};
    for (int i = 0; i < 4; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        column.pszText = const_cast<LPWSTR>(columns[i]);
        column.cx = 180;
        column.iSubItem = i;
        ListView_InsertColumn(g_list, i, &column);
    }

    g_closeNormal = CreateControl(L"BUTTON", L"Chiudi normalmente", BS_PUSHBUTTON | WS_TABSTOP,
                                  IDC_CLOSE_NORMAL, hwnd);
    g_terminateSelected = CreateControl(L"BUTTON", L"Termina selezionati",
                                        BS_PUSHBUTTON | WS_TABSTOP, IDC_TERMINATE_SELECTED, hwnd);
    g_terminateAll = CreateControl(L"BUTTON", L"Termina tutti", BS_PUSHBUTTON | WS_TABSTOP,
                                   IDC_TERMINATE_ALL, hwnd);
    g_refreshAnalysis = CreateControl(L"BUTTON", L"Aggiorna analisi", BS_PUSHBUTTON | WS_TABSTOP,
                                      IDC_REFRESH_ANALYSIS, hwnd);
    g_ejectSafe = CreateControl(L"BUTTON", L"Espelli in sicurezza", BS_DEFPUSHBUTTON | WS_TABSTOP,
                                IDC_EJECT_SAFE, hwnd);
    g_ejectForce = CreateControl(L"BUTTON", L"Forza scollegamento", BS_PUSHBUTTON | WS_TABSTOP,
                                 IDC_EJECT_FORCE, hwnd);
    g_openDrive = CreateControl(L"BUTTON", L"Apri disco", BS_PUSHBUTTON | WS_TABSTOP,
                                IDC_OPEN_DRIVE, hwnd);
    g_admin = CreateControl(L"BUTTON", L"Come amministratore", BS_PUSHBUTTON | WS_TABSTOP,
                            IDC_ADMIN, hwnd);
    g_footer = CreateControl(
        L"STATIC",
        L"Prima prova sempre l'espulsione sicura. Lo scollegamento forzato è l'ultima possibilità e può danneggiare dati in scrittura.",
        SS_LEFT | SS_NOPREFIX, IDC_FOOTER, hwnd);

    g_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (g_tooltip) {
        SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, Scale(hwnd, 420));
        AddTooltip(g_analyze, L"Cerca file aperti, programmi avviati dal disco e cartelle di lavoro sul disco.");
        AddTooltip(g_closeNormal, L"Chiede ai programmi selezionati di chiudersi normalmente, così puoi salvare il lavoro.");
        AddTooltip(g_terminateSelected, L"Forza la chiusura dei processi selezionati dopo una conferma.");
        AddTooltip(g_ejectSafe, L"Sincronizza i dati e chiede a Windows la rimozione sicura del dispositivo USB.");
        AddTooltip(g_ejectForce, L"Ultima possibilità: può interrompere scritture e danneggiare dati. Richiede doppia conferma.");
        AddTooltip(g_admin, L"Riapre il programma con privilegi elevati se Windows nega l'accesso.");
    }
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            CreateFonts(hwnd);
            CreateControls(hwnd);
            ApplyFonts();
            LayoutControls(hwnd);
            RefreshDrives();
            return 0;
        case WM_SIZE:
            LayoutControls(hwnd);
            return 0;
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
        case WM_DEVICECHANGE:
            if (!g_scanning) SetTimer(hwnd, TIMER_REFRESH_DRIVES, 900, nullptr);
            return TRUE;
        case WM_TIMER:
            if (wParam == TIMER_PROGRESS) {
                UpdateProgress();
            } else if (wParam == TIMER_RESCAN) {
                KillTimer(hwnd, TIMER_RESCAN);
                if (!g_scanning && SelectedDrive()) StartScan();
            } else if (wParam == TIMER_REFRESH_DRIVES) {
                KillTimer(hwnd, TIMER_REFRESH_DRIVES);
                if (!g_scanning) RefreshDrives();
            }
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDC_DRIVE:
                    if (HIWORD(wParam) == CBN_SELCHANGE) OnDriveSelectionChanged();
                    return 0;
                case IDC_REFRESH_DRIVES: RefreshDrives(); return 0;
                case IDC_ANALYZE:
                case IDC_REFRESH_ANALYSIS: StartScan(); return 0;
                case IDC_CANCEL_SCAN:
                    g_cancelRequested.store(true);
                    SetStatus(L"Annullamento analisi in corso...");
                    return 0;
                case IDC_CLOSE_NORMAL: CloseSelectedNormally(); return 0;
                case IDC_TERMINATE_SELECTED: TerminateRows(false); return 0;
                case IDC_TERMINATE_ALL: TerminateRows(true); return 0;
                case IDC_EJECT_SAFE: EjectSelected(false); return 0;
                case IDC_EJECT_FORCE: EjectSelected(true); return 0;
                case IDC_OPEN_DRIVE: OpenSelectedDrive(); return 0;
                case IDC_ADMIN: RelaunchAsAdmin(); return 0;
            }
            break;
        case WM_NOTIFY: {
            const NMHDR* header = reinterpret_cast<const NMHDR*>(lParam);
            if (header && header->idFrom == IDC_LIST) {
                if (header->code == LVN_ITEMCHANGED) {
                    UpdateButtons();
                } else if (header->code == NM_DBLCLK) {
                    const auto* activate = reinterpret_cast<const NMITEMACTIVATE*>(lParam);
                    if (activate->iItem >= 0 &&
                        static_cast<size_t>(activate->iItem) < g_rows.size()) {
                        const LockRow& row = g_rows[static_cast<size_t>(activate->iItem)];
                        std::wstring parameters = L"/select,\"" + row.lockedPath + L"\"";
                        ShellExecuteW(hwnd, L"open", L"explorer.exe", parameters.c_str(),
                                      nullptr, SW_SHOWNORMAL);
                    }
                }
            }
            return 0;
        }
        case WM_APP_SCAN_DONE:
            FinishScan(reinterpret_cast<ScanResult*>(lParam));
            return 0;
        case WM_CLOSE:
            if (g_scanning) {
                int answer = MessageBoxW(hwnd,
                                         L"Un'analisi è in corso. Vuoi annullarla e chiudere il programma?",
                                         L"Sblocca Disco USB",
                                         MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2);
                if (answer != IDYES) return 0;
                g_cancelRequested.store(true);
                if (g_scanThread.joinable()) g_scanThread.join();
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (g_scanThread.joinable()) g_scanThread.join();
            DeleteFonts();
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int showCommand) {
    INITCOMMONCONTROLSEX controls{};
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_LISTVIEW_CLASSES | ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&controls);

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.style = CS_HREDRAW | CS_VREDRAW;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    windowClass.lpszClassName = kWindowClass;
    windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    windowClass.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(1));
    if (!RegisterClassExW(&windowClass)) return 1;

    g_main = CreateWindowExW(0, kWindowClass, L"Sblocca Disco USB 1.0",
                             WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                             1120, 760, nullptr, nullptr, instance, nullptr);
    if (!g_main) return 1;

    if (commandLine && commandLine[0] != L'\0') {
        std::wstring argument = Trim(commandLine);
        if (argument.size() >= 2 && std::iswalpha(argument[0]) && argument[1] == L':') {
            RefreshDrives(static_cast<wchar_t>(std::towupper(argument[0])), false);
        }
    }

    ShowWindow(g_main, showCommand);
    UpdateWindow(g_main);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(g_main, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return static_cast<int>(message.wParam);
}

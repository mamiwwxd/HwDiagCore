#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <cstdio>
#include <string>
#include "Ioctl.h"

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

namespace {

enum ControlId : int {
    IDC_STATUS_LABEL  = 1001,
    IDC_BTN_AUTOSPOOF = 1002,
    IDC_BTN_REFRESH   = 1003,
    IDC_BTN_ENABLE    = 1004,
    IDC_BTN_DISABLE   = 1005,
    IDC_BTN_VERIFY    = 1006,
    IDC_BTN_RAND      = 1007,
    IDC_BTN_CLEAN     = 1008,
    IDC_BTN_DUMP      = 1009,
    IDC_BTN_INSTALL   = 1010,
    IDC_BTN_REVERT    = 1011,
    IDC_LOG_EDIT      = 1012
};

HWND g_hStatusLabel = nullptr;
HWND g_hLogEdit = nullptr;
HFONT g_hFont = nullptr;

void AppendLog(const std::wstring& line) {
    if (!g_hLogEdit) return;
    int len = GetWindowTextLengthW(g_hLogEdit);
    SendMessageW(g_hLogEdit, EM_SETSEL, static_cast<WPARAM>(len), static_cast<LPARAM>(len));
    std::wstring text = line + L"\r\n";
    SendMessageW(g_hLogEdit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
}

std::wstring FormatWin32Error(DWORD err) {
    wchar_t* msg = nullptr;
    FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        err,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&msg),
        0,
        nullptr
    );
    std::wstring result = msg ? msg : L"Unknown error";
    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n')) {
        result.pop_back();
    }
    if (msg) LocalFree(msg);
    return result;
}

std::wstring GetExeDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring path(buf, len);
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : path.substr(0, pos);
}

bool QueryDriverServiceState(DWORD* outState, std::wstring* outError) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        *outError = L"OpenSCManagerW failed (Run as Administrator): " + FormatWin32Error(GetLastError());
        return false;
    }

    SC_HANDLE svc = OpenServiceW(scm, HWDIAG_SERVICE_NAME, SERVICE_QUERY_STATUS);
    if (!svc) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        if (err == ERROR_SERVICE_DOES_NOT_EXIST) {
            *outError = L"Service 'hwdiagcore' is not installed.";
        } else {
            *outError = L"OpenServiceW failed: " + FormatWin32Error(err);
        }
        return false;
    }

    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    BOOL ok = QueryServiceStatusEx(
        svc,
        SC_STATUS_PROCESS_INFO,
        reinterpret_cast<LPBYTE>(&ssp),
        sizeof(ssp),
        &needed
    );
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);

    if (!ok) {
        *outError = L"QueryServiceStatusEx failed: " + FormatWin32Error(err);
        return false;
    }

    *outState = ssp.dwCurrentState;
    return true;
}

bool RefreshStatus() {
    HANDLE h = CreateFileW(
        HWDIAG_USER_PATH,
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );

    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        DWORD svcState = 0;
        std::wstring svcErr;
        std::wstring statusText = L"Driver: NOT CONNECTED\r\n";

        if (QueryDriverServiceState(&svcState, &svcErr)) {
            statusText += L"Service state: " + std::to_wstring(svcState) +
                          (svcState == SERVICE_RUNNING ? L" (Running)" : L" (Stopped / Blocked)") + L"\r\n";
        } else {
            statusText += svcErr + L"\r\n";
        }
        statusText += L"Tip: Place signed hwdiagcore.sys next to SpooferUI.exe & click Install.";
        SetWindowTextW(g_hStatusLabel, statusText.c_str());
        AppendLog(L"[Status] Driver not connected (" + FormatWin32Error(err) + L")");
        return false;
    }

    HWDIAG_STATUS_RESPONSE resp{};
    DWORD returned = 0;
    BOOL ok = DeviceIoControl(
        h,
        IOCTL_HWDIAG_GET_STATUS,
        nullptr,
        0,
        &resp,
        sizeof(resp),
        &returned,
        nullptr
    );
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);

    if (!ok || returned < sizeof(resp) || resp.Magic != HWDIAG_PROTOCOL_MAGIC || resp.Version != HWDIAG_PROTOCOL_VERSION) {
        std::wstring msg = ok ? L"Protocol mismatch." : FormatWin32Error(err);
        SetWindowTextW(g_hStatusLabel, (L"Driver: ERROR\r\n" + msg).c_str());
        AppendLog(L"[Status] IOCTL_HWDIAG_GET_STATUS failed: " + msg);
        return false;
    }

    wchar_t buf[512]{};
    std::swprintf(
        buf,
        512,
        L"Driver: CONNECTED (v%u)   |   Spoofing: %ls   |   Mode: %u\r\n"
        L"Seed: %016llX%016llX\r\n"
        L"Storage: %u  |  SMBIOS: %u  |  Registry: %u  |  NDIS: %u  |  TPM: %u  |  GPU: %u",
        resp.Version,
        resp.Enabled ? L"ENABLED" : L"DISABLED",
        resp.Mode,
        resp.ActiveSeedHi,
        resp.ActiveSeedLo,
        resp.StorageAttachedCount,
        resp.SmbiosPatched,
        resp.RegistryCallbackActive,
        resp.NdisFilterActive,
        resp.TpmAttachedCount,
        resp.GpuAttachedCount
    );
    SetWindowTextW(g_hStatusLabel, buf);
    AppendLog(std::wstring(L"[Status] Connected. Spoofing=") + (resp.Enabled ? L"ENABLED" : L"DISABLED"));
    return true;
}

bool SetSpoofEnabled(bool enable) {
    HANDLE h = CreateFileW(
        HWDIAG_USER_PATH,
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (h == INVALID_HANDLE_VALUE) {
        AppendLog(L"[Error] Cannot open driver: " + FormatWin32Error(GetLastError()));
        RefreshStatus();
        return false;
    }

    HWDIAG_ENABLE_REQUEST req{};
    req.Magic = HWDIAG_PROTOCOL_MAGIC;
    req.Version = HWDIAG_PROTOCOL_VERSION;
    req.Enable = enable ? 1 : 0;

    DWORD returned = 0;
    BOOL ok = DeviceIoControl(
        h,
        IOCTL_HWDIAG_SET_ENABLED,
        &req,
        sizeof(req),
        nullptr,
        0,
        &returned,
        nullptr
    );
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);

    if (!ok) {
        AppendLog(L"[Error] IOCTL_HWDIAG_SET_ENABLED failed: " + FormatWin32Error(err));
    } else {
        AppendLog(std::wstring(L"[OK] Spoofing ") + (enable ? L"enabled." : L"disabled."));
    }
    RefreshStatus();
    return ok != FALSE;
}

bool RunSiblingTool(const wchar_t* exeWithArgs) {
    std::wstring exeAndArgs = exeWithArgs;
    size_t sp = exeAndArgs.find(L' ');
    std::wstring exeName = (sp == std::wstring::npos) ? exeAndArgs : exeAndArgs.substr(0, sp);
    std::wstring args = (sp == std::wstring::npos) ? L"" : exeAndArgs.substr(sp);
    std::wstring exePath = GetExeDir() + L"\\" + exeName;
    if (GetFileAttributesW(exePath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        AppendLog(L"[Error] Missing tool next to UI: " + exePath);
        return false;
    }

    SECURITY_ATTRIBUTES sa{ sizeof(sa), nullptr, TRUE };
    HANDLE hRead = nullptr, hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
        AppendLog(L"[Error] CreatePipe failed.");
        return false;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = hWrite;

    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exePath + L"\"" + args;
    BOOL ok = CreateProcessW(
        nullptr,
        cmd.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW,
        nullptr,
        GetExeDir().c_str(),
        &si,
        &pi
    );
    CloseHandle(hWrite);

    if (!ok) {
        CloseHandle(hRead);
        AppendLog(L"[Error] Failed to launch " + exeName + L": " + FormatWin32Error(GetLastError()));
        return false;
    }

    std::string raw;
    char buf[1024];
    DWORD bytesRead = 0;
    while (ReadFile(hRead, buf, sizeof(buf), &bytesRead, nullptr) && bytesRead > 0) {
        raw.append(buf, bytesRead);
    }
    WaitForSingleObject(pi.hProcess, 5000);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(hRead);

    if (!raw.empty()) {
        int wlen = MultiByteToWideChar(CP_UTF8, 0, raw.c_str(), static_cast<int>(raw.size()), nullptr, 0);
        if (wlen > 0) {
            std::wstring wout(static_cast<size_t>(wlen), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, raw.c_str(), static_cast<int>(raw.size()), wout.data(), wlen);
            AppendLog(wout);
        }
    }
    return exitCode == 0;
}

void RunDriverBatch(const wchar_t* scriptName) {
    std::wstring dir = GetExeDir();
    std::wstring scriptPath = dir + L"\\" + scriptName;
    if (GetFileAttributesW(scriptPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        scriptPath = dir + L"\\..\\..\\..\\scripts\\" + scriptName;
    }
    if (GetFileAttributesW(scriptPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        AppendLog(std::wstring(L"[Error] Script not found: ") + scriptName);
        return;
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = L"cmd.exe";
    std::wstring params = L"/c \"" + scriptPath + L"\"";
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOW;

    if (!ShellExecuteExW(&sei)) {
        AppendLog(L"[Error] Elevation / execution failed: " + FormatWin32Error(GetLastError()));
        return;
    }
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 15000);
        CloseHandle(sei.hProcess);
    }
    RefreshStatus();
}

void RunOneClickAutoSpoof() {
    AppendLog(L"=== One-Click Setup & Spoof ===");
    if (!RefreshStatus()) {
        AppendLog(L"[Auto] Trying to install/start driver...");
        if (!RunSiblingTool(L"SpooferCtl.exe install")) {
            AppendLog(L"[Auto] Driver not running. Make sure signed hwdiagcore.sys is next to SpooferUI.exe and run as Admin.");
            return;
        }
    }
    RunSiblingTool(L"SpooferCtl.exe randomize");
    SetSpoofEnabled(true);
    RunSiblingTool(L"SpooferCtl.exe clean");
    RunSiblingTool(L"SpooferVerify.exe");
    AppendLog(L"=== Auto Spoof Complete ===");
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
    {
        g_hFont = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

        HWND hGroup = CreateWindowW(
            L"BUTTON", L"Driver && Subsystem Status",
            WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
            12, 10, 600, 96, hwnd, nullptr, nullptr, nullptr
        );
        SendMessageW(hGroup, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFont), TRUE);

        g_hStatusLabel = CreateWindowW(
            L"STATIC", L"Checking driver...",
            WS_CHILD | WS_VISIBLE,
            24, 28, 576, 68, hwnd, reinterpret_cast<HMENU>(IDC_STATUS_LABEL), nullptr, nullptr
        );
        SendMessageW(g_hStatusLabel, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFont), TRUE);

        struct BtnSpec { int id; const wchar_t* text; int x; int y; int w; };
        const BtnSpec buttons[] = {
            { IDC_BTN_AUTOSPOOF, L"One-Click: Setup && Spoof (Auto)", 12,  114, 294 },
            { IDC_BTN_CLEAN,     L"Clean EAC Traces",                316, 114, 144 },
            { IDC_BTN_VERIFY,    L"Run Verify",                      470, 114, 142 },
            { IDC_BTN_REFRESH,   L"Refresh Status",                  12,  150, 144 },
            { IDC_BTN_ENABLE,    L"Enable Spoof",                    164, 150, 142 },
            { IDC_BTN_DISABLE,   L"Disable Spoof",                   316, 150, 144 },
            { IDC_BTN_RAND,      L"Randomize Seed",                  470, 150, 142 },
            { IDC_BTN_DUMP,      L"Dump JSON",                       12,  186, 144 },
            { IDC_BTN_INSTALL,   L"Install / Start Driver",          164, 186, 220 },
            { IDC_BTN_REVERT,    L"Revert / Remove Driver",          394, 186, 218 }
        };

        for (const auto& b : buttons) {
            HWND hBtn = CreateWindowW(
                L"BUTTON", b.text,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                b.x, b.y, b.w, 28,
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(b.id)), nullptr, nullptr
            );
            SendMessageW(hBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFont), TRUE);
        }

        g_hLogEdit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
            12, 224, 600, 200,
            hwnd, reinterpret_cast<HMENU>(IDC_LOG_EDIT), nullptr, nullptr
        );
        SendMessageW(g_hLogEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g_hFont), TRUE);

        AppendLog(L"HwDiagCore Control UI ready.");
        RefreshStatus();
        return 0;
    }

    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case IDC_BTN_AUTOSPOOF: RunOneClickAutoSpoof(); break;
        case IDC_BTN_REFRESH:   RefreshStatus(); break;
        case IDC_BTN_ENABLE:    SetSpoofEnabled(true); break;
        case IDC_BTN_DISABLE:   SetSpoofEnabled(false); break;
        case IDC_BTN_VERIFY:    RunSiblingTool(L"SpooferVerify.exe"); break;
        case IDC_BTN_RAND:      RunSiblingTool(L"SpooferCtl.exe randomize"); RefreshStatus(); break;
        case IDC_BTN_CLEAN:     RunSiblingTool(L"SpooferCtl.exe clean"); break;
        case IDC_BTN_DUMP:      RunSiblingTool(L"SpooferCtl.exe dump"); break;
        case IDC_BTN_INSTALL:   RunDriverBatch(L"install.cmd"); break;
        case IDC_BTN_REVERT:    RunDriverBatch(L"revert.cmd"); break;
        default: break;
        }
        return 0;

    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    const wchar_t* kClassName = L"HwDiagCoreUiClass";
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kClassName;

    if (!RegisterClassExW(&wc)) {
        return 1;
    }

    HWND hwnd = CreateWindowExW(
        0,
        kClassName,
        L"HwDiagCore Control Panel",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 640, 475,
        nullptr, nullptr, hInstance, nullptr
    );
    if (!hwnd) {
        return 1;
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

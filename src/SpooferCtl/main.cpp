#include <windows.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include "Ioctl.h"
#include "Identity.h"
#include "StateStore.h"

namespace {

void PrintWin32Error(const wchar_t* context, DWORD err) {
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
    std::fwprintf(stderr, L"[ERROR] %ls (code %lu): %ls\n", context, err, msg ? msg : L"Unknown error");
    if (msg) {
        LocalFree(msg);
    }
}

void PrintUsage() {
    std::wprintf(
        L"SpooferCtl - Hardware Diagnostics Control CLI\n"
        L"Usage:\n"
        L"  SpooferCtl.exe install\n"
        L"  SpooferCtl.exe uninstall | revert\n"
        L"  SpooferCtl.exe enable | disable\n"
        L"  SpooferCtl.exe status\n"
        L"  SpooferCtl.exe randomize\n"
        L"  SpooferCtl.exe seed set <32-hex-chars>\n"
        L"  SpooferCtl.exe mode <persistent|perboot|pergame>\n"
        L"  SpooferCtl.exe dump\n"
        L"  SpooferCtl.exe clean\n"
        L"  SpooferCtl.exe backup | restore\n"
    );
}

std::wstring GetExeDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring path(buf, len);
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : path.substr(0, pos);
}

int QueryServiceState(DWORD* outState) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        PrintWin32Error(L"OpenSCManagerW failed (run as Administrator)", GetLastError());
        return 1;
    }

    SC_HANDLE svc = OpenServiceW(scm, HWDIAG_SERVICE_NAME, SERVICE_QUERY_STATUS);
    if (!svc) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        if (err == ERROR_SERVICE_DOES_NOT_EXIST) {
            std::fwprintf(stderr, L"[ERROR] Driver service '%ls' is not installed.\n", HWDIAG_SERVICE_NAME);
        } else {
            PrintWin32Error(L"OpenServiceW failed", err);
        }
        return 1;
    }

    SERVICE_STATUS_PROCESS ssp{};
    DWORD bytesNeeded = 0;
    BOOL ok = QueryServiceStatusEx(
        svc,
        SC_STATUS_PROCESS_INFO,
        reinterpret_cast<LPBYTE>(&ssp),
        sizeof(ssp),
        &bytesNeeded
    );
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);

    if (!ok) {
        PrintWin32Error(L"QueryServiceStatusEx failed", err);
        return 1;
    }

    *outState = ssp.dwCurrentState;
    return 0;
}

HANDLE OpenDriverDevice(bool quiet = false) {
    HANDLE h = CreateFileW(
        HWDIAG_USER_PATH,
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (h == INVALID_HANDLE_VALUE && !quiet) {
        DWORD err = GetLastError();
        PrintWin32Error(L"Failed to open driver device \\\\.\\HwDiagCore", err);
        DWORD svcState = 0;
        if (QueryServiceState(&svcState) == 0 && svcState != SERVICE_RUNNING) {
            std::fwprintf(stderr, L"[INFO] Service '%ls' exists but is not running (state=%lu). Check driver signature / test signing.\n",
                          HWDIAG_SERVICE_NAME, svcState);
        }
    }
    return h;
}

bool PushConfigToDriver(const hwdiag::PersistedState& st, bool quiet = false) {
    HANDLE h = OpenDriverDevice(quiet);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }

    HWDIAG_CONFIG_REQUEST req{};
    req.Magic = HWDIAG_PROTOCOL_MAGIC;
    req.Version = HWDIAG_PROTOCOL_VERSION;
    req.Mode = st.Mode;
    req.SeedLo = st.SeedLo;
    req.SeedHi = st.SeedHi;

    DWORD returned = 0;
    BOOL ok = DeviceIoControl(
        h,
        IOCTL_HWDIAG_SET_CONFIG,
        &req,
        sizeof(req),
        nullptr,
        0,
        &returned,
        nullptr
    );
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);

    if (!ok && !quiet) {
        PrintWin32Error(L"IOCTL_HWDIAG_SET_CONFIG failed", err);
    }
    return ok != FALSE;
}

int CmdInstall() {
    std::wstring srcSys = GetExeDir() + L"\\hwdiagcore.sys";
    if (GetFileAttributesW(srcSys.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::fwprintf(stderr, L"[ERROR] Missing driver binary next to SpooferCtl.exe: %ls\n", srcSys.c_str());
        return 1;
    }

    wchar_t winDir[MAX_PATH]{};
    GetWindowsDirectoryW(winDir, MAX_PATH);
    std::wstring dstSys = std::wstring(winDir) + L"\\System32\\drivers\\hwdiagcore.sys";

    if (!CopyFileW(srcSys.c_str(), dstSys.c_str(), FALSE)) {
        PrintWin32Error(L"Failed to copy hwdiagcore.sys to System32\\drivers", GetLastError());
        return 1;
    }

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!scm) {
        PrintWin32Error(L"OpenSCManagerW failed (run as Administrator)", GetLastError());
        return 1;
    }

    SC_HANDLE svc = OpenServiceW(scm, HWDIAG_SERVICE_NAME, SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) {
        svc = CreateServiceW(
            scm,
            HWDIAG_SERVICE_NAME,
            L"Hardware Diagnostics Core Driver",
            SERVICE_ALL_ACCESS,
            SERVICE_KERNEL_DRIVER,
            SERVICE_BOOT_START,
            SERVICE_ERROR_NORMAL,
            L"\\SystemRoot\\System32\\drivers\\hwdiagcore.sys",
            L"Filter",
            nullptr,
            nullptr,
            nullptr,
            nullptr
        );
        if (!svc) {
            PrintWin32Error(L"CreateServiceW failed", GetLastError());
            CloseServiceHandle(scm);
            return 1;
        }
    }

    if (!StartServiceW(svc, 0, nullptr)) {
        DWORD err = GetLastError();
        if (err != ERROR_SERVICE_ALREADY_RUNNING) {
            PrintWin32Error(L"StartServiceW failed (verify test signing or EV signature)", err);
            CloseServiceHandle(svc);
            CloseServiceHandle(scm);
            return 1;
        }
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);

    auto st = hwdiag::LoadOrCreateState();
    PushConfigToDriver(st, true);
    std::wprintf(L"[OK] Driver installed and running.\n");
    return 0;
}

int CmdUninstall() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        PrintWin32Error(L"OpenSCManagerW failed (run as Administrator)", GetLastError());
        return 1;
    }

    SC_HANDLE svc = OpenServiceW(scm, HWDIAG_SERVICE_NAME, SERVICE_STOP | DELETE | SERVICE_QUERY_STATUS);
    if (svc) {
        SERVICE_STATUS ss{};
        ControlService(svc, SERVICE_CONTROL_STOP, &ss);
        if (!DeleteService(svc)) {
            PrintWin32Error(L"DeleteService failed", GetLastError());
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);

    wchar_t winDir[MAX_PATH]{};
    GetWindowsDirectoryW(winDir, MAX_PATH);
    std::wstring dstSys = std::wstring(winDir) + L"\\System32\\drivers\\hwdiagcore.sys";
    if (GetFileAttributesW(dstSys.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (!DeleteFileW(dstSys.c_str())) {
            PrintWin32Error(L"Failed to delete System32\\drivers\\hwdiagcore.sys", GetLastError());
            return 1;
        }
    }

    std::wprintf(L"[OK] Driver uninstalled and removed.\n");
    return 0;
}

int CmdStatus() {
    HANDLE h = OpenDriverDevice();
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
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

    if (!ok) {
        PrintWin32Error(L"IOCTL_HWDIAG_GET_STATUS failed", err);
        return 1;
    }

    if (returned < sizeof(resp) || resp.Magic != HWDIAG_PROTOCOL_MAGIC || resp.Version != HWDIAG_PROTOCOL_VERSION) {
        std::fwprintf(stderr, L"[ERROR] Driver protocol mismatch or truncated response.\n");
        return 1;
    }

    const wchar_t* modeStr = L"persistent";
    if (resp.Mode == HwDiagModePerBoot) modeStr = L"perboot";
    else if (resp.Mode == HwDiagModePerGame) modeStr = L"pergame";

    std::wprintf(L"Driver status:\n");
    std::wprintf(L"  Enabled:          %ls\n", resp.Enabled ? L"yes" : L"no");
    std::wprintf(L"  Mode:             %ls (%u)\n", modeStr, resp.Mode);
    std::wprintf(L"  Seed:             %016llx%016llx\n", resp.ActiveSeedHi, resp.ActiveSeedLo);
    std::wprintf(L"  Storage attached: %u\n", resp.StorageAttachedCount);
    std::wprintf(L"  SMBIOS patched:   %u\n", resp.SmbiosPatched);
    std::wprintf(L"  Registry hook:    %u\n", resp.RegistryCallbackActive);
    std::wprintf(L"  NDIS filter:      %u\n", resp.NdisFilterActive);
    std::wprintf(L"  TPM attached:     %u\n", resp.TpmAttachedCount);
    std::wprintf(L"  GPU attached:     %u\n", resp.GpuAttachedCount);
    return 0;
}

int CmdSetEnabled(bool enable) {
    HANDLE h = OpenDriverDevice();
    if (h == INVALID_HANDLE_VALUE) {
        return 1;
    }

    if (enable) {
        auto st = hwdiag::LoadOrCreateState();
        PushConfigToDriver(st, true);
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
        PrintWin32Error(L"IOCTL_HWDIAG_SET_ENABLED failed", err);
        return 1;
    }

    std::wprintf(L"Driver spoofing %ls.\n", enable ? L"enabled" : L"disabled");
    return 0;
}

int CmdRandomize() {
    auto st = hwdiag::LoadOrCreateState();
    HWDIAG_SEED newSeed{};
    if (!hwdiag::GenerateRandomSeed(&newSeed)) {
        std::fwprintf(stderr, L"[ERROR] BCryptGenRandom failed.\n");
        return 1;
    }
    st.SeedLo = newSeed.Lo;
    st.SeedHi = newSeed.Hi;
    if (!hwdiag::SaveState(st)) {
        std::fwprintf(stderr, L"[ERROR] Failed to save state.bin.\n");
        return 1;
    }
    PushConfigToDriver(st, true);
    std::wprintf(L"[OK] New seed: %016llx%016llx\n", st.SeedHi, st.SeedLo);
    return 0;
}

int CmdSeedSet(const std::wstring& hex) {
    HWDIAG_SEED seed{};
    if (!hwdiag::ParseHexSeed128(hex, &seed)) {
        std::fwprintf(stderr, L"[ERROR] Seed must be exactly 32 hexadecimal characters.\n");
        return 1;
    }
    auto st = hwdiag::LoadOrCreateState();
    st.SeedLo = seed.Lo;
    st.SeedHi = seed.Hi;
    if (!hwdiag::SaveState(st)) {
        std::fwprintf(stderr, L"[ERROR] Failed to save state.bin.\n");
        return 1;
    }
    PushConfigToDriver(st, true);
    std::wprintf(L"[OK] Seed updated: %016llx%016llx\n", st.SeedHi, st.SeedLo);
    return 0;
}

int CmdMode(const std::wstring& modeStr) {
    UINT32 mode = 0;
    if (modeStr == L"persistent") mode = HwDiagModePersistent;
    else if (modeStr == L"perboot") mode = HwDiagModePerBoot;
    else if (modeStr == L"pergame") mode = HwDiagModePerGame;
    else {
        std::fwprintf(stderr, L"[ERROR] Invalid mode '%ls'. Use persistent|perboot|pergame.\n", modeStr.c_str());
        return 1;
    }

    auto st = hwdiag::LoadOrCreateState();
    st.Mode = mode;
    if (!hwdiag::SaveState(st)) {
        std::fwprintf(stderr, L"[ERROR] Failed to save state.bin.\n");
        return 1;
    }
    PushConfigToDriver(st, true);
    std::wprintf(L"[OK] Mode set to %ls.\n", modeStr.c_str());
    return 0;
}

int CmdDump() {
    auto st = hwdiag::LoadOrCreateState();
    HWDIAG_SEED seed{ st.SeedLo, st.SeedHi };

    char disk0[32]{};
    char disk1[32]{};
    HwDiagFormatDiskSerial(seed, 1, HwVendorNvmeGeneric, disk0, sizeof(disk0));
    HwDiagFormatDiskSerial(seed, 2, HwVendorSamsung, disk1, sizeof(disk1));

    UINT32 vol0 = HwDiagDeriveVolumeSerial(seed, 1);
    UINT8 dummyOui[6] = { 0x00, 0x1A, 0x2B, 0x00, 0x00, 0x00 };
    UINT8 mac0[6]{};
    HwDiagDeriveMac(seed, 1, dummyOui, mac0);

    std::printf(
        "{\n"
        "  \"seed\": \"%016llx%016llx\",\n"
        "  \"mode\": %u,\n"
        "  \"derived\": {\n"
        "    \"disk_nvme_0\": \"%s\",\n"
        "    \"disk_samsung_1\": \"%s\",\n"
        "    \"volume_serial_1\": \"%08X\",\n"
        "    \"mac_0\": \"%02X:%02X:%02X:%02X:%02X:%02X\"\n"
        "  }\n"
        "}\n",
        st.SeedHi, st.SeedLo, st.Mode,
        disk0, disk1, vol0,
        mac0[0], mac0[1], mac0[2], mac0[3], mac0[4], mac0[5]
    );
    return 0;
}

int CmdBackup() {
    auto st = hwdiag::LoadOrCreateState();
    if (!hwdiag::SaveState(st, hwdiag::GetBackupFilePath())) {
        std::fwprintf(stderr, L"[ERROR] Backup failed.\n");
        return 1;
    }
    std::wprintf(L"[OK] State backed up to %ls\n", hwdiag::GetBackupFilePath().c_str());
    return 0;
}

int CmdRestore() {
    hwdiag::PersistedState st{};
    if (!hwdiag::LoadState(&st, hwdiag::GetBackupFilePath())) {
        std::fwprintf(stderr, L"[ERROR] No valid backup found at %ls\n", hwdiag::GetBackupFilePath().c_str());
        return 1;
    }
    if (!hwdiag::SaveState(st)) {
        std::fwprintf(stderr, L"[ERROR] Failed to restore state.bin.\n");
        return 1;
    }
    PushConfigToDriver(st, true);
    std::wprintf(L"[OK] State restored (seed=%016llx%016llx).\n", st.SeedHi, st.SeedLo);
    return 0;
}

bool DeleteDirectoryRecursive(const std::wstring& dir) {
    DWORD attrs = GetFileAttributesW(dir.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return false;
    if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return DeleteFileW(dir.c_str()) != FALSE;
    }

    WIN32_FIND_DATAW fd{};
    std::wstring pattern = dir + L"\\*";
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring sub = dir + L"\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                DeleteDirectoryRecursive(sub);
            } else {
                SetFileAttributesW(sub.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(sub.c_str());
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    return RemoveDirectoryW(dir.c_str()) != FALSE;
}

std::wstring GetEnvStr(const wchar_t* name) {
    wchar_t buf[MAX_PATH]{};
    DWORD len = GetEnvironmentVariableW(name, buf, MAX_PATH);
    return (len > 0 && len < MAX_PATH) ? std::wstring(buf, len) : L"";
}

int CmdCleanTraces() {
    const std::wstring appData = GetEnvStr(L"APPDATA");
    const std::wstring localAppData = GetEnvStr(L"LOCALAPPDATA");
    const std::wstring programData = GetEnvStr(L"ProgramData");

    std::wstring targets[6];
    int count = 0;
    if (!appData.empty()) targets[count++] = appData + L"\\EasyAntiCheat";
    if (!localAppData.empty()) targets[count++] = localAppData + L"\\EasyAntiCheat";
    if (!programData.empty()) targets[count++] = programData + L"\\EasyAntiCheat";
    if (!localAppData.empty()) targets[count++] = localAppData + L"\\EpicGamesLauncher\\Saved\\Logs";

    int removed = 0;
    for (int i = 0; i < count; ++i) {
        if (GetFileAttributesW(targets[i].c_str()) != INVALID_FILE_ATTRIBUTES) {
            if (DeleteDirectoryRecursive(targets[i])) {
                std::wprintf(L"[CLEANED] %ls\n", targets[i].c_str());
                ++removed;
            } else {
                std::fwprintf(stderr, L"[WARN] Could not fully remove %ls (in use or access denied).\n", targets[i].c_str());
            }
        }
    }
    std::wprintf(L"[OK] Trace cleanup complete (%d directories removed).\n", removed);
    return 0;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    if (argc < 2) {
        PrintUsage();
        return 1;
    }

    std::wstring cmd = argv[1];
    if (cmd == L"install") return CmdInstall();
    if (cmd == L"uninstall" || cmd == L"revert") return CmdUninstall();
    if (cmd == L"status") return CmdStatus();
    if (cmd == L"enable") return CmdSetEnabled(true);
    if (cmd == L"disable") return CmdSetEnabled(false);
    if (cmd == L"randomize") return CmdRandomize();
    if (cmd == L"seed" && argc >= 4 && std::wstring(argv[2]) == L"set") return CmdSeedSet(argv[3]);
    if (cmd == L"mode" && argc >= 3) return CmdMode(argv[2]);
    if (cmd == L"dump") return CmdDump();
    if (cmd == L"clean") return CmdCleanTraces();
    if (cmd == L"backup") return CmdBackup();
    if (cmd == L"restore") return CmdRestore();

    PrintUsage();
    return 1;
}

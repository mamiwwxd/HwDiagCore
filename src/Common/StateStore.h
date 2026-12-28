#pragma once

#include <windows.h>
#include <bcrypt.h>
#include <cstdio>
#include <string>
#include <vector>
#include "Ioctl.h"
#include "Identity.h"

namespace hwdiag {

#pragma pack(push, 8)
struct PersistedState {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Mode;
    UINT32 Reserved;
    UINT64 SeedLo;
    UINT64 SeedHi;
};
#pragma pack(pop)

inline std::wstring GetStateDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD len = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
    std::wstring base = (len > 0 && len < MAX_PATH) ? std::wstring(buf, len) : L"C:\\ProgramData";
    return base + L"\\Spoofer";
}

inline std::wstring GetStateFilePath() {
    return GetStateDir() + L"\\state.bin";
}

inline std::wstring GetBackupFilePath() {
    return GetStateDir() + L"\\state.bak";
}

inline bool GenerateRandomSeed(HWDIAG_SEED* outSeed) {
    NTSTATUS st = BCryptGenRandom(
        nullptr,
        reinterpret_cast<PUCHAR>(outSeed),
        sizeof(HWDIAG_SEED),
        BCRYPT_USE_SYSTEM_PREFERRED_RNG
    );
    return st == 0;
}

inline bool SaveState(const PersistedState& st, const std::wstring& path = GetStateFilePath()) {
    CreateDirectoryW(GetStateDir().c_str(), nullptr);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(h, &st, sizeof(st), &written, nullptr);
    CloseHandle(h);
    return ok && written == sizeof(st);
}

inline bool LoadState(PersistedState* outSt, const std::wstring& path = GetStateFilePath()) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    PersistedState st{};
    DWORD readBytes = 0;
    BOOL ok = ReadFile(h, &st, sizeof(st), &readBytes, nullptr);
    CloseHandle(h);
    if (!ok || readBytes != sizeof(st) || st.Magic != HWDIAG_PROTOCOL_MAGIC || st.Version != HWDIAG_PROTOCOL_VERSION) {
        return false;
    }
    *outSt = st;
    return true;
}

inline PersistedState LoadOrCreateState() {
    PersistedState st{};
    if (LoadState(&st)) {
        return st;
    }
    st.Magic = HWDIAG_PROTOCOL_MAGIC;
    st.Version = HWDIAG_PROTOCOL_VERSION;
    st.Mode = HwDiagModePersistent;
    HWDIAG_SEED seed{};
    GenerateRandomSeed(&seed);
    st.SeedLo = seed.Lo;
    st.SeedHi = seed.Hi;
    SaveState(st);
    return st;
}

inline bool ParseHexSeed128(const std::wstring& hex, HWDIAG_SEED* outSeed) {
    if (hex.size() != 32) return false;
    auto hexVal = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
        if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
        return -1;
    };
    UINT64 hi = 0, lo = 0;
    for (size_t i = 0; i < 16; ++i) {
        int v = hexVal(hex[i]);
        if (v < 0) return false;
        hi = (hi << 4) | static_cast<UINT64>(v);
    }
    for (size_t i = 16; i < 32; ++i) {
        int v = hexVal(hex[i]);
        if (v < 0) return false;
        lo = (lo << 4) | static_cast<UINT64>(v);
    }
    outSeed->Hi = hi;
    outSeed->Lo = lo;
    return true;
}

} // namespace hwdiag

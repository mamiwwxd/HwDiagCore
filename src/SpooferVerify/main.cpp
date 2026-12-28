#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <winioctl.h>
#include <ntddscsi.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

namespace {

std::string TrimCopy(const char* s, size_t maxLen) {
    if (!s) return {};
    size_t len = strnlen(s, maxLen);
    std::string out(s, len);
    while (!out.empty() && (out.back() == ' ' || out.back() == '\0')) out.pop_back();
    size_t start = 0;
    while (start < out.size() && out[start] == ' ') ++start;
    return out.substr(start);
}

std::wstring ReadRegString(HKEY root, const wchar_t* subkey, const wchar_t* valueName) {
    wchar_t buf[512]{};
    DWORD size = sizeof(buf);
    DWORD type = 0;
    if (RegGetValueW(root, subkey, valueName, RRF_RT_REG_SZ, &type, buf, &size) == ERROR_SUCCESS) {
        return std::wstring(buf);
    }
    return L"<unavailable>";
}

std::string QueryStorageSerialProperty(HANDLE hDrive) {
    STORAGE_PROPERTY_QUERY q{};
    q.PropertyId = StorageDeviceProperty;
    q.QueryType = PropertyStandardQuery;

    std::vector<BYTE> buf(1024, 0);
    DWORD returned = 0;
    if (!DeviceIoControl(hDrive, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q),
                         buf.data(), static_cast<DWORD>(buf.size()), &returned, nullptr)) {
        return "<ioctl_failed>";
    }

    auto* desc = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(buf.data());
    if (desc->SerialNumberOffset != 0 && desc->SerialNumberOffset < returned) {
        return TrimCopy(reinterpret_cast<const char*>(buf.data() + desc->SerialNumberOffset),
                        returned - desc->SerialNumberOffset);
    }
    return "<none>";
}

std::string QueryAtaIdentifySerial(HANDLE hDrive) {
    std::vector<BYTE> buf(sizeof(ATA_PASS_THROUGH_EX) + 512, 0);
    auto* apt = reinterpret_cast<ATA_PASS_THROUGH_EX*>(buf.data());
    apt->Length = sizeof(ATA_PASS_THROUGH_EX);
    apt->AtaFlags = ATA_FLAGS_DATA_IN;
    apt->DataTransferLength = 512;
    apt->TimeOutValue = 3;
    apt->DataBufferOffset = sizeof(ATA_PASS_THROUGH_EX);
    apt->CurrentTaskFile[6] = 0xEC; // IDENTIFY DEVICE

    DWORD returned = 0;
    if (!DeviceIoControl(hDrive, IOCTL_ATA_PASS_THROUGH, buf.data(), static_cast<DWORD>(buf.size()),
                         buf.data(), static_cast<DWORD>(buf.size()), &returned, nullptr)) {
        return "<not_supported_or_no_admin>";
    }

    const BYTE* sector = buf.data() + sizeof(ATA_PASS_THROUGH_EX);
    char serial[21]{};
    for (int i = 0; i < 20; i += 2) {
        serial[i] = static_cast<char>(sector[20 + i + 1]);
        serial[i + 1] = static_cast<char>(sector[20 + i]);
    }
    return TrimCopy(serial, 20);
}

void CheckStoragePaths(int* mismatches) {
    std::wprintf(L"\n=== Storage Devices (Cross-Path Check) ===\n");
    for (int i = 0; i < 8; ++i) {
        wchar_t path[64]{};
        std::swprintf(path, 64, L"\\\\.\\PhysicalDrive%d", i);
        HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        }
        if (h == INVALID_HANDLE_VALUE) continue;

        std::string propSer = QueryStorageSerialProperty(h);
        std::string ataSer = QueryAtaIdentifySerial(h);
        CloseHandle(h);

        bool hasAta = (ataSer != "<not_supported_or_no_admin>");
        bool match = (!hasAta || propSer == ataSer);
        if (!match) ++(*mismatches);

        std::printf("  PhysicalDrive%d:\n    STORAGE_QUERY_PROPERTY: %s\n    ATA_PASS_THROUGH (0xEC): %s\n    Consistency: %s\n",
                    i, propSer.c_str(), ataSer.c_str(), match ? "OK" : "MISMATCH!");
    }

    std::wprintf(L"\n=== Volumes ===\n");
    wchar_t drives[512]{};
    if (GetLogicalDriveStringsW(512, drives) > 0) {
        for (const wchar_t* p = drives; *p != L'\0'; p += wcslen(p) + 1) {
            DWORD serial = 0;
            if (GetVolumeInformationW(p, nullptr, 0, &serial, nullptr, nullptr, nullptr, 0)) {
                std::wprintf(L"  %ls -> VolumeSerial: %08X\n", p, serial);
            }
        }
    }
}

void CheckSmbiosAndRegistry(int* mismatches) {
    std::wprintf(L"\n=== Registry & SMBIOS ===\n");
    std::wstring machineGuid = ReadRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid");
    std::wstring productId = ReadRegString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductId");
    std::wstring regSysSer = ReadRegString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"SystemSerialNumber");
    std::wstring regBoardSer = ReadRegString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\BIOS", L"BaseBoardSerialNumber");
    std::wstring compName = ReadRegString(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\ComputerName\\ActiveComputerName", L"ComputerName");

    std::wprintf(L"  MachineGuid:          %ls\n", machineGuid.c_str());
    std::wprintf(L"  ProductId:            %ls\n", productId.c_str());
    std::wprintf(L"  ComputerName:         %ls\n", compName.c_str());
    std::wprintf(L"  Reg SystemSerial:     %ls\n", regSysSer.c_str());
    std::wprintf(L"  Reg BaseBoardSerial:  %ls\n", regBoardSer.c_str());

    const DWORD kRsmb = 0x52534D42u; // 'RSMB'
    DWORD sz = GetSystemFirmwareTable(kRsmb, 0, nullptr, 0);
    if (sz > 8) {
        std::vector<BYTE> buf(sz, 0);
        if (GetSystemFirmwareTable(kRsmb, 0, buf.data(), sz) == sz) {
            std::wprintf(L"  SMBIOS RSMB size:     %lu bytes (accessible)\n", sz);
        }
    } else {
        std::wprintf(L"  SMBIOS RSMB:          <unavailable>\n");
    }
    (void)mismatches;
}

void CheckNetworkMacs() {
    std::wprintf(L"\n=== Network Adapters (MAC) ===\n");
    ULONG outBufLen = 16384;
    std::vector<BYTE> buf(outBufLen, 0);
    ULONG ret = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr,
                                     reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &outBufLen);
    if (ret == ERROR_BUFFER_OVERFLOW) {
        buf.resize(outBufLen);
        ret = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_INCLUDE_PREFIX, nullptr,
                                   reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()), &outBufLen);
    }
    if (ret != NO_ERROR) {
        std::wprintf(L"  GetAdaptersAddresses failed (%lu)\n", ret);
        return;
    }

    for (auto* aa = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data()); aa != nullptr; aa = aa->Next) {
        if (aa->PhysicalAddressLength == 6) {
            std::wprintf(L"  %ls -> %02X:%02X:%02X:%02X:%02X:%02X\n",
                         aa->FriendlyName ? aa->FriendlyName : L"Adapter",
                         aa->PhysicalAddress[0], aa->PhysicalAddress[1], aa->PhysicalAddress[2],
                         aa->PhysicalAddress[3], aa->PhysicalAddress[4], aa->PhysicalAddress[5]);
        }
    }
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    (void)argc;
    (void)argv;

    std::wprintf(L"SpooferVerify - Read-Only Hardware Identity & Cross-Path Consistency Check\n");
    int mismatches = 0;
    CheckStoragePaths(&mismatches);
    CheckSmbiosAndRegistry(&mismatches);
    CheckNetworkMacs();

    std::wprintf(L"\nCross-path mismatches detected: %d\n", mismatches);
    return mismatches > 0 ? 2 : 0;
}

#include "Registry.h"
#include "StorageFilter.h"
#include "Smbios.h"
#include <ntstrsafe.h>

static LARGE_INTEGER g_RegCookie = { 0 };
static LONG g_RegActive = 0;

static BOOLEAN HwDiagUnicodeContainsInsensitive(
    _In_ PCUNICODE_STRING Haystack,
    _In_z_ const wchar_t* Needle
)
{
    UNICODE_STRING needleStr;
    USHORT i;
    USHORT maxStart;

    RtlInitUnicodeString(&needleStr, Needle);
    if (needleStr.Length == 0 || Haystack->Length < needleStr.Length) {
        return FALSE;
    }

    maxStart = (USHORT)((Haystack->Length - needleStr.Length) / sizeof(wchar_t));
    for (i = 0; i <= maxStart; ++i) {
        UNICODE_STRING slice;
        slice.Buffer = Haystack->Buffer + i;
        slice.Length = needleStr.Length;
        slice.MaximumLength = needleStr.Length;
        if (RtlEqualUnicodeString(&slice, &needleStr, TRUE)) {
            return TRUE;
        }
    }
    return FALSE;
}

static BOOLEAN HwDiagUnicodeEqualsInsensitive(
    _In_ PCUNICODE_STRING Str,
    _In_z_ const wchar_t* Target
)
{
    UNICODE_STRING targetStr;
    RtlInitUnicodeString(&targetStr, Target);
    return RtlEqualUnicodeString(Str, &targetStr, TRUE);
}

// Overwrite a wide-char string in-place preserving length and formatting separators ('-', '{', '}')
static VOID HwDiagSpoofWideStringInPlace(
    _Inout_updates_(CharCount) wchar_t* Buf,
    _In_ ULONG CharCount,
    _In_ HWDIAG_SEED Seed,
    _In_ ULONG DomainTag
)
{
    static const wchar_t kHex[] = L"0123456789abcdef";
    UINT64 state = HwDiagDeriveU64(Seed, DomainTag, 0);

    for (ULONG i = 0; i < CharCount && Buf[i] != L'\0'; ++i) {
        wchar_t c = Buf[i];
        if (c == L'-' || c == L'{' || c == L'}' || c == L' ') {
            continue;
        }
        state = HwDiagMix64(state + i);
        if (c >= L'A' && c <= L'F') {
            Buf[i] = (wchar_t)(L'A' + (state % 6));
        } else if (c >= L'a' && c <= L'f') {
            Buf[i] = kHex[state % 16];
        } else if (c >= L'0' && c <= L'9') {
            Buf[i] = (wchar_t)(L'0' + (state % 10));
        } else if (c >= L'G' && c <= L'Z') {
            Buf[i] = (wchar_t)(L'A' + (state % 26));
        } else if (c >= L'g' && c <= L'z') {
            Buf[i] = (wchar_t)(L'a' + (state % 26));
        }
    }
}

// Patch VESA 128-byte EDID blob (serial bytes 12..15, 0xFF descriptor, checksum byte 127)
static VOID HwDiagPatchEdidBlob(
    _Inout_updates_bytes_(Len) PUCHAR Edid,
    _In_ ULONG Len,
    _In_ HWDIAG_SEED Seed
)
{
    UINT64 r;
    UCHAR sum = 0;

    if (Len < 128) return;
    // Verify EDID 1.x header: 00 FF FF FF FF FF FF 00
    if (Edid[0] != 0x00 || Edid[1] != 0xFF || Edid[7] != 0x00) {
        return;
    }

    r = HwDiagDeriveU64(Seed, 0x45444944u /* 'EDID' */, 0);
    RtlCopyMemory(Edid + 12, &r, 4);

    // Check 4 18-byte descriptor blocks starting at offset 54 for 0xFF (Monitor Serial Number)
    for (ULONG blk = 0; blk < 4; ++blk) {
        ULONG off = 54 + blk * 18;
        if (Edid[off] == 0x00 && Edid[off + 1] == 0x00 && Edid[off + 2] == 0x00 && Edid[off + 3] == 0xFF) {
            for (ULONG k = 5; k < 18; ++k) {
                if (Edid[off + k] == '\n' || Edid[off + k] == '\0') break;
                r = HwDiagMix64(r + k);
                Edid[off + k] = (UCHAR)('0' + (r % 10));
            }
        }
    }

    for (ULONG i = 0; i < 127; ++i) {
        sum = (UCHAR)(sum + Edid[i]);
    }
    Edid[127] = (UCHAR)(0 - sum);
}

static VOID HwDiagApplyRegistrySpoof(
    _In_ PCUNICODE_STRING KeyPath,
    _In_ PCUNICODE_STRING ValueName,
    _In_ ULONG Type,
    _Inout_updates_bytes_(DataLen) PUCHAR Data,
    _In_ ULONG DataLen,
    _In_ HWDIAG_SEED Seed
)
{
    if (Data == NULL || DataLen == 0) return;

    // 1. MachineGuid
    if (HwDiagUnicodeEqualsInsensitive(ValueName, L"MachineGuid") &&
        HwDiagUnicodeContainsInsensitive(KeyPath, L"\\MICROSOFT\\CRYPTOGRAPHY") &&
        Type == REG_SZ && DataLen >= sizeof(wchar_t)) {
        HwDiagSpoofWideStringInPlace((wchar_t*)Data, DataLen / sizeof(wchar_t), Seed, 0x4D475549u);
        return;
    }

    // 2. Windows ProductId
    if (HwDiagUnicodeEqualsInsensitive(ValueName, L"ProductId") &&
        HwDiagUnicodeContainsInsensitive(KeyPath, L"\\WINDOWS NT\\CURRENTVERSION") &&
        Type == REG_SZ && DataLen >= sizeof(wchar_t)) {
        HwDiagSpoofWideStringInPlace((wchar_t*)Data, DataLen / sizeof(wchar_t), Seed, 0x50524F44u);
        return;
    }

    // 3. Raw SMBIOS table in registry (mssmbios\Data\SMBiosData)
    if (HwDiagUnicodeEqualsInsensitive(ValueName, L"SMBiosData") &&
        HwDiagUnicodeContainsInsensitive(KeyPath, L"\\SERVICES\\MSSMBIOS\\DATA") &&
        Type == REG_BINARY && DataLen > 8) {
        // First 8 bytes are RAW_SMBIOS_DATA header; table data starts at +8
        HwDiagPatchSmbiosTable(Data + 8, DataLen - 8, Seed);
        return;
    }

    // 4. BIOS / SystemInformation serials
    if ((HwDiagUnicodeContainsInsensitive(KeyPath, L"\\DESCRIPTION\\SYSTEM\\BIOS") ||
         HwDiagUnicodeContainsInsensitive(KeyPath, L"\\CONTROL\\SYSTEMINFORMATION")) &&
        Type == REG_SZ && DataLen >= sizeof(wchar_t)) {
        if (HwDiagUnicodeEqualsInsensitive(ValueName, L"SystemSerialNumber") ||
            HwDiagUnicodeEqualsInsensitive(ValueName, L"BaseBoardSerialNumber") ||
            HwDiagUnicodeEqualsInsensitive(ValueName, L"BIOSVersion")) {
            HwDiagSpoofWideStringInPlace((wchar_t*)Data, DataLen / sizeof(wchar_t), Seed, 0x42494F53u);
            return;
        }
    }

    // 5. Monitor EDID
    if (HwDiagUnicodeEqualsInsensitive(ValueName, L"EDID") &&
        HwDiagUnicodeContainsInsensitive(KeyPath, L"\\ENUM\\DISPLAY\\") &&
        Type == REG_BINARY && DataLen >= 128) {
        HwDiagPatchEdidBlob(Data, DataLen, Seed);
        return;
    }

    // 6. Enum device node instance/serial strings (PCI, SCSI, IDE, STORAGE, USBSTOR)
    if ((HwDiagUnicodeContainsInsensitive(KeyPath, L"\\ENUM\\PCI\\") ||
         HwDiagUnicodeContainsInsensitive(KeyPath, L"\\ENUM\\SCSI\\") ||
         HwDiagUnicodeContainsInsensitive(KeyPath, L"\\ENUM\\IDE\\") ||
         HwDiagUnicodeContainsInsensitive(KeyPath, L"\\ENUM\\STORAGE\\") ||
         HwDiagUnicodeContainsInsensitive(KeyPath, L"\\ENUM\\USBSTOR\\")) &&
        (Type == REG_SZ || Type == REG_MULTI_SZ) && DataLen >= sizeof(wchar_t)) {
        if (HwDiagUnicodeEqualsInsensitive(ValueName, L"SerialNumber")) {
            HwDiagSpoofWideStringInPlace((wchar_t*)Data, DataLen / sizeof(wchar_t), Seed, 0x454E554Du);
        }
        return;
    }

    // 7. ComputerName / Hostname
    if (HwDiagUnicodeEqualsInsensitive(ValueName, L"ComputerName") &&
        HwDiagUnicodeContainsInsensitive(KeyPath, L"\\CONTROL\\COMPUTERNAME\\") &&
        Type == REG_SZ && DataLen >= sizeof(wchar_t)) {
        HwDiagSpoofWideStringInPlace((wchar_t*)Data, DataLen / sizeof(wchar_t), Seed, 0x434E414Du);
        return;
    }

    if (HwDiagUnicodeEqualsInsensitive(ValueName, L"Hostname") &&
        HwDiagUnicodeContainsInsensitive(KeyPath, L"\\TCPIP\\PARAMETERS") &&
        Type == REG_SZ && DataLen >= sizeof(wchar_t)) {
        HwDiagSpoofWideStringInPlace((wchar_t*)Data, DataLen / sizeof(wchar_t), Seed, 0x434E414Du);
    }
}

static NTSTATUS HwDiagRegistryCallback(
    _In_opt_ PVOID CallbackContext,
    _In_opt_ PVOID Argument1,
    _In_opt_ PVOID Argument2
)
{
    REG_NOTIFY_CLASS notifyClass = (REG_NOTIFY_CLASS)(ULONG_PTR)Argument1;
    HWDIAG_SEED seed = { 0, 0 };
    UNREFERENCED_PARAMETER(CallbackContext);

    if (notifyClass != RegNtPostQueryValueKey || Argument2 == NULL) {
        return STATUS_SUCCESS;
    }

    if (!HwDiagIsSpoofEnabled(&seed)) {
        return STATUS_SUCCESS;
    }

    PREG_POST_OPERATION_INFORMATION postInfo = (PREG_POST_OPERATION_INFORMATION)Argument2;
    if (!NT_SUCCESS(postInfo->Status) || postInfo->Object == NULL || postInfo->PreInformation == NULL) {
        return STATUS_SUCCESS;
    }

    PREG_QUERY_VALUE_KEY_INFORMATION preInfo = (PREG_QUERY_VALUE_KEY_INFORMATION)postInfo->PreInformation;
    if (preInfo->ValueName == NULL || preInfo->KeyValueInformation == NULL || preInfo->ResultLength == NULL) {
        return STATUS_SUCCESS;
    }

    ULONG bufSize = 1024;
    POBJECT_NAME_INFORMATION nameInfo = (POBJECT_NAME_INFORMATION)ExAllocatePool2(POOL_FLAG_PAGED, bufSize, 'gRwH');
    if (nameInfo == NULL) {
        return STATUS_SUCCESS;
    }

    ULONG retLen = 0;
    NTSTATUS status = ObQueryNameString(postInfo->Object, nameInfo, bufSize, &retLen);
    if (NT_SUCCESS(status) && nameInfo->Name.Buffer != NULL) {
        ULONG actualLen = *preInfo->ResultLength;
        switch (preInfo->KeyValueInformationClass) {
        case KeyValuePartialInformation:
        {
            PKEY_VALUE_PARTIAL_INFORMATION kv = (PKEY_VALUE_PARTIAL_INFORMATION)preInfo->KeyValueInformation;
            if (actualLen >= FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) &&
                kv->DataLength <= actualLen - FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data)) {
                HwDiagApplyRegistrySpoof(&nameInfo->Name, preInfo->ValueName, kv->Type, kv->Data, kv->DataLength, seed);
            }
            break;
        }
        case KeyValuePartialInformationAlign64:
        {
            PKEY_VALUE_PARTIAL_INFORMATION_ALIGN64 kv64 = (PKEY_VALUE_PARTIAL_INFORMATION_ALIGN64)preInfo->KeyValueInformation;
            if (actualLen >= FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION_ALIGN64, Data) &&
                kv64->DataLength <= actualLen - FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION_ALIGN64, Data)) {
                HwDiagApplyRegistrySpoof(&nameInfo->Name, preInfo->ValueName, kv64->Type, kv64->Data, kv64->DataLength, seed);
            }
            break;
        }
        case KeyValueFullInformation:
        {
            PKEY_VALUE_FULL_INFORMATION kvf = (PKEY_VALUE_FULL_INFORMATION)preInfo->KeyValueInformation;
            if (kvf->DataOffset < actualLen && kvf->DataLength <= actualLen - kvf->DataOffset) {
                HwDiagApplyRegistrySpoof(&nameInfo->Name, preInfo->ValueName, kvf->Type,
                                         (PUCHAR)kvf + kvf->DataOffset, kvf->DataLength, seed);
            }
            break;
        }
        default:
            break;
        }
    }

    ExFreePoolWithTag(nameInfo, 'gRwH');
    return STATUS_SUCCESS;
}

NTSTATUS HwDiagRegistryInit(
    _In_ PDRIVER_OBJECT DriverObject
)
{
    UNICODE_STRING altitude;
    NTSTATUS status;

    RtlInitUnicodeString(&altitude, L"385200");
    status = CmRegisterCallbackEx(
        HwDiagRegistryCallback,
        &altitude,
        DriverObject,
        NULL,
        &g_RegCookie,
        NULL
    );
    if (NT_SUCCESS(status)) {
        InterlockedExchange(&g_RegActive, 1);
    }
    return status;
}

VOID HwDiagRegistryShutdown(VOID)
{
    if (InterlockedExchange(&g_RegActive, 0) != 0) {
        CmUnRegisterCallback(g_RegCookie);
        g_RegCookie.QuadPart = 0;
    }
}

LONG HwDiagGetRegistryCallbackActive(VOID)
{
    return InterlockedCompareExchange(&g_RegActive, 0, 0);
}

#include "Smbios.h"

#pragma pack(push, 1)
typedef struct _SMBIOS_HEADER {
    UCHAR Type;
    UCHAR Length;
    USHORT Handle;
} SMBIOS_HEADER, *PSMBIOS_HEADER;

typedef struct _RAW_SMBIOS_DATA {
    UCHAR Used20CallingMethod;
    UCHAR SMBIOSMajorVersion;
    UCHAR SMBIOSMinorVersion;
    UCHAR DmiRevision;
    ULONG Length;
    UCHAR SMBIOSTableData[1];
} RAW_SMBIOS_DATA, *PRAW_SMBIOS_DATA;

typedef struct _SMBIOS_EPS_2X {
    UCHAR Anchor[4]; // "_SM_"
    UCHAR Checksum;
    UCHAR Length;
    UCHAR MajorVersion;
    UCHAR MinorVersion;
    USHORT MaxStructureSize;
    UCHAR EntryPointRevision;
    UCHAR FormattedArea[5];
    UCHAR IntermediateAnchor[5]; // "_DMI_"
    UCHAR IntermediateChecksum;
    USHORT TableLength;
    ULONG TableAddress;
    USHORT NumberOfStructures;
    UCHAR BCDRevision;
} SMBIOS_EPS_2X, *PSMBIOS_EPS_2X;
#pragma pack(pop)

static LONG g_SmbiosPatched = 0;

// Locate 1-based string index inside the SMBIOS structure's unformatted string table.
static char* HwDiagGetSmbiosString(
    _In_reads_bytes_(TableEnd - (PUCHAR)Hdr) PSMBIOS_HEADER Hdr,
    _In_ PUCHAR TableEnd,
    _In_ UCHAR StringIndex,
    _Out_ PUCHAR* NextStructOut
)
{
    PUCHAR ptr = (PUCHAR)Hdr + Hdr->Length;
    UCHAR idx = 1;
    char* found = NULL;

    if (ptr >= TableEnd) {
        *NextStructOut = TableEnd;
        return NULL;
    }

    // Empty string table is encoded as double NUL (\0\0)
    if (ptr[0] == 0 && (ptr + 1) < TableEnd && ptr[1] == 0) {
        *NextStructOut = ptr + 2;
        return NULL;
    }

    while (ptr < TableEnd) {
        if (*ptr == 0) {
            ++ptr;
            break;
        }
        if (idx == StringIndex && found == NULL) {
            found = (char*)ptr;
        }
        while (ptr < TableEnd && *ptr != 0) {
            ++ptr;
        }
        if (ptr < TableEnd) {
            ++ptr; // skip NUL terminator
        }
        ++idx;
        if (ptr < TableEnd && *ptr == 0) {
            ++ptr; // double-NUL end of structure
            break;
        }
    }

    *NextStructOut = ptr;
    return found;
}

// Overwrite SMBIOS string in place preserving its exact byte length so structure offsets never shift.
static VOID HwDiagOverwriteSmbiosString(
    _Inout_opt_ char* Str,
    _In_ HWDIAG_SEED Seed,
    _In_ ULONG DomainTag,
    _In_ ULONG Index
)
{
    static const char kAlnum[] = "0123456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    size_t len = 0;
    UINT64 state;

    if (Str == NULL) return;
    while (Str[len] != '\0') {
        ++len;
    }
    if (len == 0) return;

    state = HwDiagDeriveU64(Seed, DomainTag, Index);
    for (size_t i = 0; i < len; ++i) {
        if (Str[i] == '-' || Str[i] == ' ' || Str[i] == '/') {
            continue; // keep formatting separators plausible
        }
        state = HwDiagMix64(state + i);
        Str[i] = kAlnum[state % (sizeof(kAlnum) - 1)];
    }
}

NTSTATUS HwDiagPatchSmbiosTable(
    _Inout_updates_bytes_(TableLen) PUCHAR TableBuf,
    _In_ ULONG TableLen,
    _In_ HWDIAG_SEED Seed
)
{
    PUCHAR cur = TableBuf;
    PUCHAR end = TableBuf + TableLen;
    ULONG dimmIndex = 0;

    if (TableBuf == NULL || TableLen < sizeof(SMBIOS_HEADER)) {
        return STATUS_INVALID_PARAMETER;
    }

    while (cur + sizeof(SMBIOS_HEADER) <= end) {
        PSMBIOS_HEADER hdr = (PSMBIOS_HEADER)cur;
        PUCHAR next = NULL;

        if (hdr->Length < sizeof(SMBIOS_HEADER) || cur + hdr->Length > end) {
            break;
        }

        if (hdr->Type == 127) {
            break; // End-of-table structure
        }

        // Walk string table to find next structure boundary
        HwDiagGetSmbiosString(hdr, end, 0, &next);

        if (hdr->Type == 0 && hdr->Length >= 0x12) {
            // Type 0: BIOS Information (offset 0x05 = BIOS Version, 0x08 = Release Date)
            PUCHAR dummy = NULL;
            UCHAR verIdx = cur[0x05];
            if (verIdx > 0) {
                char* s = HwDiagGetSmbiosString(hdr, end, verIdx, &dummy);
                HwDiagOverwriteSmbiosString(s, Seed, 0x534D4230u, 1);
            }
        } else if (hdr->Type == 1 && hdr->Length >= 0x19) {
            // Type 1: System Information (offset 0x07 = Serial Number, 0x08..0x17 = UUID)
            PUCHAR dummy = NULL;
            UCHAR serIdx = cur[0x07];
            if (serIdx > 0) {
                char* s = HwDiagGetSmbiosString(hdr, end, serIdx, &dummy);
                HwDiagOverwriteSmbiosString(s, Seed, 0x534D4231u, 1);
            }
            // Patch 16-byte UUID (RFC 4122 v4 bits)
            UINT64 u0 = HwDiagDeriveU64(Seed, 0x55554944u, 0);
            UINT64 u1 = HwDiagDeriveU64(Seed, 0x55554944u, 1);
            RtlCopyMemory(cur + 0x08, &u0, 8);
            RtlCopyMemory(cur + 0x10, &u1, 8);
            cur[0x08 + 6] = (UCHAR)((cur[0x08 + 6] & 0x0Fu) | 0x40u);
            cur[0x08 + 8] = (UCHAR)((cur[0x08 + 8] & 0x3Fu) | 0x80u);
        } else if (hdr->Type == 2 && hdr->Length >= 0x08) {
            // Type 2: Baseboard Information (offset 0x07 = Serial Number)
            PUCHAR dummy = NULL;
            UCHAR serIdx = cur[0x07];
            if (serIdx > 0) {
                char* s = HwDiagGetSmbiosString(hdr, end, serIdx, &dummy);
                HwDiagOverwriteSmbiosString(s, Seed, 0x534D4232u, 1);
            }
        } else if (hdr->Type == 3 && hdr->Length >= 0x09) {
            // Type 3: System Enclosure / Chassis (offset 0x07 = Serial Number)
            PUCHAR dummy = NULL;
            UCHAR serIdx = cur[0x07];
            if (serIdx > 0) {
                char* s = HwDiagGetSmbiosString(hdr, end, serIdx, &dummy);
                HwDiagOverwriteSmbiosString(s, Seed, 0x534D4233u, 1);
            }
        } else if (hdr->Type == 17 && hdr->Length >= 0x19) {
            // Type 17: Memory Device (offset 0x18 = Serial Number)
            PUCHAR dummy = NULL;
            UCHAR serIdx = cur[0x18];
            if (serIdx > 0) {
                char* s = HwDiagGetSmbiosString(hdr, end, serIdx, &dummy);
                HwDiagOverwriteSmbiosString(s, Seed, 0x534D4217u, dimmIndex++);
            }
        }

        if (next <= cur) break;
        cur = next;
    }

    return STATUS_SUCCESS;
}

static UCHAR HwDiagByteChecksum(_In_reads_bytes_(Len) const UCHAR* Buf, _In_ ULONG Len)
{
    UCHAR sum = 0;
    for (ULONG i = 0; i < Len; ++i) {
        sum = (UCHAR)(sum + Buf[i]);
    }
    return (UCHAR)(0 - sum);
}

NTSTATUS HwDiagSmbiosInit(_In_ HWDIAG_SEED Seed)
{
    // Scan legacy BIOS ROM area (0xF0000 - 0xFFFFF) for _SM_ entry point if present
    PHYSICAL_ADDRESS physAddr;
    PUCHAR mapped;
    ULONG offset;

    physAddr.QuadPart = 0xF0000LL;
    mapped = (PUCHAR)MmMapIoSpace(physAddr, 0x10000, MmCached);
    if (mapped == NULL) {
        return STATUS_SUCCESS; // UEFI systems without legacy 0xF0000 mapping rely on mssmbios registry layer
    }

    for (offset = 0; offset + sizeof(SMBIOS_EPS_2X) <= 0x10000; offset += 16) {
        PSMBIOS_EPS_2X eps = (PSMBIOS_EPS_2X)(mapped + offset);
        if (eps->Anchor[0] == '_' && eps->Anchor[1] == 'S' &&
            eps->Anchor[2] == 'M' && eps->Anchor[3] == '_' &&
            eps->Length >= sizeof(SMBIOS_EPS_2X) && eps->Length <= 0x20) {

            PHYSICAL_ADDRESS tblPhys;
            tblPhys.QuadPart = (LONGLONG)eps->TableAddress;
            PUCHAR tblMapped = (PUCHAR)MmMapIoSpace(tblPhys, eps->TableLength, MmCached);
            if (tblMapped != NULL) {
                HwDiagPatchSmbiosTable(tblMapped, eps->TableLength, Seed);
                MmUnmapIoSpace(tblMapped, eps->TableLength);

                // Recalculate intermediate and entry-point checksums
                eps->IntermediateChecksum = 0;
                eps->IntermediateChecksum = HwDiagByteChecksum(&eps->IntermediateAnchor[0], 15);
                eps->Checksum = 0;
                eps->Checksum = HwDiagByteChecksum((PUCHAR)eps, eps->Length);

                InterlockedExchange(&g_SmbiosPatched, 1);
            }
            break;
        }
    }

    MmUnmapIoSpace(mapped, 0x10000);
    return STATUS_SUCCESS;
}

LONG HwDiagGetSmbiosPatchedFlag(VOID)
{
    return InterlockedCompareExchange(&g_SmbiosPatched, 0, 0);
}

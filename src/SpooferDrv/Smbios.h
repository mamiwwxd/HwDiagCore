#pragma once

#include <ntddk.h>
#include "Identity.h"

// Patch an in-memory SMBIOS raw table (either RSMB/mssmbios blob or physical SMBIOS table).
// Updates Type 0 (BIOS), Type 1 (System UUID + Serial), Type 2 (Baseboard Serial),
// Type 3 (Chassis Serial), Type 17 (DIMM Serial) in-place, preserving all string lengths.
NTSTATUS HwDiagPatchSmbiosTable(
    _Inout_updates_bytes_(TableLen) PUCHAR TableBuf,
    _In_ ULONG TableLen,
    _In_ HWDIAG_SEED Seed
);

// Attempt to locate and patch legacy physical _SM_ / _SM3_ SMBIOS structures at boot.
NTSTATUS HwDiagSmbiosInit(
    _In_ HWDIAG_SEED Seed
);

LONG HwDiagGetSmbiosPatchedFlag(
    VOID
);

#pragma once

#include <ntddk.h>
#include <ntddstor.h>
#include <ntdddisk.h>
#include <ntddscsi.h>
#include "Identity.h"

#define HWDIAG_DEV_MAGIC_CONTROL 0x4354524Cu /* 'CTRL' */
#define HWDIAG_DEV_MAGIC_FILTER  0x46494C54u /* 'FILT' */

typedef struct _HWDIAG_COMMON_DEV_EXT {
    ULONG Magic;
} HWDIAG_COMMON_DEV_EXT, *PHWDIAG_COMMON_DEV_EXT;

typedef struct _HWDIAG_STORAGE_FILTER_EXT {
    ULONG Magic; // HWDIAG_DEV_MAGIC_FILTER
    PDEVICE_OBJECT SelfDevice;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT TargetDevice;
    ULONG DeviceIndex;
    BOOLEAN IsVolume;
    IO_REMOVE_LOCK RemoveLock;
    LIST_ENTRY ListEntry;
} HWDIAG_STORAGE_FILTER_EXT, *PHWDIAG_STORAGE_FILTER_EXT;

NTSTATUS HwDiagStorageInit(
    _In_ PDRIVER_OBJECT DriverObject
);

VOID HwDiagStorageShutdown(
    VOID
);

NTSTATUS HwDiagStorageDispatchPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

NTSTATUS HwDiagStorageDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

NTSTATUS HwDiagStorageDispatchQueryVolume(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

NTSTATUS HwDiagStorageDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

// Query global spoof state & active seed from Driver.c
BOOLEAN HwDiagIsSpoofEnabled(
    _Out_ HWDIAG_SEED* OutSeed
);

LONG HwDiagGetStorageAttachedCount(
    VOID
);

#pragma once

#include <ntddk.h>
#include "Identity.h"

#define HWDIAG_DEV_MAGIC_TPM 0x54504D46u /* 'TPMF' */

NTSTATUS HwDiagTpmInit(
    _In_ PDRIVER_OBJECT DriverObject
);

VOID HwDiagTpmShutdown(
    VOID
);

LONG HwDiagGetTpmAttachedCount(
    VOID
);

NTSTATUS HwDiagTpmDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

NTSTATUS HwDiagTpmDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

NTSTATUS HwDiagTpmDispatchPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

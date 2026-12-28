#pragma once

#include <ntddk.h>
#include "Identity.h"

#define HWDIAG_DEV_MAGIC_GPU 0x47505546u /* 'GPUF' */

NTSTATUS HwDiagGpuInit(
    _In_ PDRIVER_OBJECT DriverObject
);

VOID HwDiagGpuShutdown(
    VOID
);

LONG HwDiagGetGpuAttachedCount(
    VOID
);

NTSTATUS HwDiagGpuDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

NTSTATUS HwDiagGpuDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

NTSTATUS HwDiagGpuDispatchPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
);

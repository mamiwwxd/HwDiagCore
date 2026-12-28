#pragma once

#include <ntddk.h>
#include <wdmsec.h>
#include <bcrypt.h>
#include "Ioctl.h"
#include "StorageFilter.h"
#include "Smbios.h"
#include "Registry.h"
#include "NdisFilter.h"
#include "TpmFilter.h"
#include "GpuFilter.h"

#define HWDIAG_POOL_TAG 'gDwH'

typedef struct _HWDIAG_DEVICE_EXTENSION {
    ULONG Magic; // HWDIAG_DEV_MAGIC_CONTROL
    LONG Enabled;
    HWDIAG_SPOOF_MODE Mode;
    KSPIN_LOCK SeedLock;
    UINT64 SeedLo;
    UINT64 SeedHi;
} HWDIAG_DEVICE_EXTENSION, *PHWDIAG_DEVICE_EXTENSION;

DRIVER_INITIALIZE DriverEntry;
DRIVER_UNLOAD HwDiagUnload;

_Dispatch_type_(IRP_MJ_CREATE)
_Dispatch_type_(IRP_MJ_CLOSE)
DRIVER_DISPATCH HwDiagDispatchCreateClose;

_Dispatch_type_(IRP_MJ_DEVICE_CONTROL)
DRIVER_DISPATCH HwDiagDispatchDeviceControl;

_Dispatch_type_(IRP_MJ_QUERY_VOLUME_INFORMATION)
DRIVER_DISPATCH HwDiagDispatchQueryVolume;

_Dispatch_type_(IRP_MJ_PNP)
DRIVER_DISPATCH HwDiagDispatchPnp;

DRIVER_DISPATCH HwDiagDispatchPassThrough;

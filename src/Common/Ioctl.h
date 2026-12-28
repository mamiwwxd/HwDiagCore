#pragma once

#ifdef _KERNEL_MODE
#include <ntddk.h>
#else
#include <windows.h>
#include <winioctl.h>
#include <stdint.h>
#endif

// Neutral, non-obvious device and service identifiers
#define HWDIAG_SERVICE_NAME     L"hwdiagcore"
#define HWDIAG_DEVICE_NAME      L"\\Device\\HwDiagCore"
#define HWDIAG_SYMLINK_NAME     L"\\DosDevices\\HwDiagCore"
#define HWDIAG_USER_PATH        L"\\\\.\\HwDiagCore"

#define HWDIAG_PROTOCOL_MAGIC   0x48574447u /* 'HWDG' */
#define HWDIAG_PROTOCOL_VERSION 2u

#define FILE_DEVICE_HWDIAG      0x8000u

#define IOCTL_HWDIAG_GET_STATUS \
    CTL_CODE(FILE_DEVICE_HWDIAG, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

#define IOCTL_HWDIAG_SET_ENABLED \
    CTL_CODE(FILE_DEVICE_HWDIAG, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)

#define IOCTL_HWDIAG_SET_CONFIG \
    CTL_CODE(FILE_DEVICE_HWDIAG, 0x802, METHOD_BUFFERED, FILE_WRITE_ACCESS)

typedef enum _HWDIAG_SPOOF_MODE {
    HwDiagModePersistent = 0,
    HwDiagModePerBoot    = 1,
    HwDiagModePerGame    = 2
} HWDIAG_SPOOF_MODE;

#pragma pack(push, 8)
typedef struct _HWDIAG_STATUS_RESPONSE {
    UINT32 Magic;
    UINT32 Version;
    UINT32 StructSize;
    UINT8  Enabled;
    UINT8  Reserved[3];
    UINT32 Mode;
    UINT64 ActiveSeedLo;
    UINT64 ActiveSeedHi;
    UINT32 StorageAttachedCount;
    UINT32 SmbiosPatched;
    UINT32 RegistryCallbackActive;
    UINT32 NdisFilterActive;
    UINT32 TpmAttachedCount;
    UINT32 GpuAttachedCount;
} HWDIAG_STATUS_RESPONSE, *PHWDIAG_STATUS_RESPONSE;

typedef struct _HWDIAG_ENABLE_REQUEST {
    UINT32 Magic;
    UINT32 Version;
    UINT8  Enable;
    UINT8  Reserved[3];
} HWDIAG_ENABLE_REQUEST, *PHWDIAG_ENABLE_REQUEST;

typedef struct _HWDIAG_CONFIG_REQUEST {
    UINT32 Magic;
    UINT32 Version;
    UINT32 Mode;
    UINT32 Reserved;
    UINT64 SeedLo;
    UINT64 SeedHi;
} HWDIAG_CONFIG_REQUEST, *PHWDIAG_CONFIG_REQUEST;
#pragma pack(pop)

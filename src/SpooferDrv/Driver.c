#include "Driver.h"

static PDEVICE_OBJECT g_ControlDevice = NULL;
static BOOLEAN g_SymlinkCreated = FALSE;

// {8E7D2C10-5A4B-4F3E-9C21-1234567890AB}
static const GUID HWDIAG_DEVICE_CLASS_GUID = {
    0x8e7d2c10, 0x5a4b, 0x4f3e, { 0x9c, 0x21, 0x12, 0x34, 0x56, 0x78, 0x90, 0xab }
};

static ULONG HwDiagGetDeviceMagic(_In_ PDEVICE_OBJECT DeviceObject)
{
    if (DeviceObject == NULL || DeviceObject->DeviceExtension == NULL) {
        return 0;
    }
    return ((PHWDIAG_COMMON_DEV_EXT)DeviceObject->DeviceExtension)->Magic;
}

static BOOLEAN HwDiagIsControlDevice(_In_ PDEVICE_OBJECT DeviceObject)
{
    return HwDiagGetDeviceMagic(DeviceObject) == HWDIAG_DEV_MAGIC_CONTROL;
}

BOOLEAN HwDiagIsSpoofEnabled(_Out_ HWDIAG_SEED* OutSeed)
{
    PHWDIAG_DEVICE_EXTENSION ext;
    KIRQL oldIrql;

    if (g_ControlDevice == NULL) {
        OutSeed->Lo = 0;
        OutSeed->Hi = 0;
        return FALSE;
    }

    ext = (PHWDIAG_DEVICE_EXTENSION)g_ControlDevice->DeviceExtension;
    if (InterlockedCompareExchange(&ext->Enabled, 0, 0) == 0) {
        OutSeed->Lo = 0;
        OutSeed->Hi = 0;
        return FALSE;
    }

    KeAcquireSpinLock(&ext->SeedLock, &oldIrql);
    OutSeed->Lo = ext->SeedLo;
    OutSeed->Hi = ext->SeedHi;
    KeReleaseSpinLock(&ext->SeedLock, oldIrql);
    return TRUE;
}

static VOID HwDiagCleanup(_In_ PDRIVER_OBJECT DriverObject)
{
    UNICODE_STRING symlinkName;
    UNREFERENCED_PARAMETER(DriverObject);

    HwDiagNdisShutdown();
    HwDiagRegistryShutdown();
    HwDiagGpuShutdown();
    HwDiagTpmShutdown();
    HwDiagStorageShutdown();

    if (g_SymlinkCreated) {
        RtlInitUnicodeString(&symlinkName, HWDIAG_SYMLINK_NAME);
        IoDeleteSymbolicLink(&symlinkName);
        g_SymlinkCreated = FALSE;
    }

    if (g_ControlDevice != NULL) {
        IoDeleteDevice(g_ControlDevice);
        g_ControlDevice = NULL;
    }
}

VOID HwDiagUnload(_In_ PDRIVER_OBJECT DriverObject)
{
    HwDiagCleanup(DriverObject);
}

NTSTATUS HwDiagDispatchPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    switch (HwDiagGetDeviceMagic(DeviceObject)) {
    case HWDIAG_DEV_MAGIC_FILTER: return HwDiagStorageDispatchPassThrough(DeviceObject, Irp);
    case HWDIAG_DEV_MAGIC_TPM:    return HwDiagTpmDispatchPassThrough(DeviceObject, Irp);
    case HWDIAG_DEV_MAGIC_GPU:    return HwDiagGpuDispatchPassThrough(DeviceObject, Irp);
    default:
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
}

NTSTATUS HwDiagDispatchCreateClose(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    if (!HwDiagIsControlDevice(DeviceObject)) {
        return HwDiagDispatchPassThrough(DeviceObject, Irp);
    }

    Irp->IoStatus.Status = STATUS_SUCCESS;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

NTSTATUS HwDiagDispatchQueryVolume(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    if (HwDiagGetDeviceMagic(DeviceObject) == HWDIAG_DEV_MAGIC_FILTER) {
        return HwDiagStorageDispatchQueryVolume(DeviceObject, Irp);
    }
    return HwDiagDispatchPassThrough(DeviceObject, Irp);
}

NTSTATUS HwDiagDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    switch (HwDiagGetDeviceMagic(DeviceObject)) {
    case HWDIAG_DEV_MAGIC_FILTER: return HwDiagStorageDispatchPnp(DeviceObject, Irp);
    case HWDIAG_DEV_MAGIC_TPM:    return HwDiagTpmDispatchPnp(DeviceObject, Irp);
    case HWDIAG_DEV_MAGIC_GPU:    return HwDiagGpuDispatchPnp(DeviceObject, Irp);
    default:
        Irp->IoStatus.Status = STATUS_INVALID_DEVICE_REQUEST;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return STATUS_INVALID_DEVICE_REQUEST;
    }
}

NTSTATUS HwDiagDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PIO_STACK_LOCATION stack;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR information = 0;
    PHWDIAG_DEVICE_EXTENSION ext;
    ULONG inputLen;
    ULONG outputLen;
    KIRQL oldIrql;

    switch (HwDiagGetDeviceMagic(DeviceObject)) {
    case HWDIAG_DEV_MAGIC_CONTROL: break;
    case HWDIAG_DEV_MAGIC_FILTER:  return HwDiagStorageDispatchDeviceControl(DeviceObject, Irp);
    case HWDIAG_DEV_MAGIC_TPM:     return HwDiagTpmDispatchDeviceControl(DeviceObject, Irp);
    case HWDIAG_DEV_MAGIC_GPU:     return HwDiagGpuDispatchDeviceControl(DeviceObject, Irp);
    default:                       return HwDiagDispatchPassThrough(DeviceObject, Irp);
    }

    ext = (PHWDIAG_DEVICE_EXTENSION)DeviceObject->DeviceExtension;
    stack = IoGetCurrentIrpStackLocation(Irp);
    inputLen = stack->Parameters.DeviceIoControl.InputBufferLength;
    outputLen = stack->Parameters.DeviceIoControl.OutputBufferLength;

    switch (stack->Parameters.DeviceIoControl.IoControlCode) {
    case IOCTL_HWDIAG_GET_STATUS:
    {
        if (outputLen < sizeof(HWDIAG_STATUS_RESPONSE)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        PHWDIAG_STATUS_RESPONSE resp = (PHWDIAG_STATUS_RESPONSE)Irp->AssociatedIrp.SystemBuffer;
        RtlZeroMemory(resp, sizeof(HWDIAG_STATUS_RESPONSE));
        resp->Magic = HWDIAG_PROTOCOL_MAGIC;
        resp->Version = HWDIAG_PROTOCOL_VERSION;
        resp->StructSize = sizeof(HWDIAG_STATUS_RESPONSE);
        resp->Enabled = (UINT8)(InterlockedCompareExchange(&ext->Enabled, 0, 0) != 0 ? 1 : 0);
        resp->Mode = (UINT32)ext->Mode;

        KeAcquireSpinLock(&ext->SeedLock, &oldIrql);
        resp->ActiveSeedLo = ext->SeedLo;
        resp->ActiveSeedHi = ext->SeedHi;
        KeReleaseSpinLock(&ext->SeedLock, oldIrql);

        resp->StorageAttachedCount = (UINT32)HwDiagGetStorageAttachedCount();
        resp->SmbiosPatched = (UINT32)HwDiagGetSmbiosPatchedFlag();
        resp->RegistryCallbackActive = (UINT32)HwDiagGetRegistryCallbackActive();
        resp->NdisFilterActive = (UINT32)HwDiagGetNdisFilterActive();
        resp->TpmAttachedCount = (UINT32)HwDiagGetTpmAttachedCount();
        resp->GpuAttachedCount = (UINT32)HwDiagGetGpuAttachedCount();

        status = STATUS_SUCCESS;
        information = sizeof(HWDIAG_STATUS_RESPONSE);
        break;
    }

    case IOCTL_HWDIAG_SET_ENABLED:
    {
        if (inputLen < sizeof(HWDIAG_ENABLE_REQUEST)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        PHWDIAG_ENABLE_REQUEST req = (PHWDIAG_ENABLE_REQUEST)Irp->AssociatedIrp.SystemBuffer;
        if (req->Magic != HWDIAG_PROTOCOL_MAGIC || req->Version != HWDIAG_PROTOCOL_VERSION) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        InterlockedExchange(&ext->Enabled, req->Enable ? 1 : 0);
        status = STATUS_SUCCESS;
        information = 0;
        break;
    }

    case IOCTL_HWDIAG_SET_CONFIG:
    {
        if (inputLen < sizeof(HWDIAG_CONFIG_REQUEST)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }

        PHWDIAG_CONFIG_REQUEST req = (PHWDIAG_CONFIG_REQUEST)Irp->AssociatedIrp.SystemBuffer;
        if (req->Magic != HWDIAG_PROTOCOL_MAGIC || req->Version != HWDIAG_PROTOCOL_VERSION ||
            req->Mode > HwDiagModePerGame) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }

        KeAcquireSpinLock(&ext->SeedLock, &oldIrql);
        ext->Mode = (HWDIAG_SPOOF_MODE)req->Mode;
        ext->SeedLo = req->SeedLo;
        ext->SeedHi = req->SeedHi;
        KeReleaseSpinLock(&ext->SeedLock, oldIrql);

        status = STATUS_SUCCESS;
        information = 0;
        break;
    }

    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    Irp->IoStatus.Status = status;
    Irp->IoStatus.Information = information;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return status;
}

NTSTATUS DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
)
{
    NTSTATUS status;
    UNICODE_STRING deviceName;
    UNICODE_STRING symlinkName;
    PHWDIAG_DEVICE_EXTENSION ext;
    HWDIAG_SEED initialSeed = { 0, 0 };
    ULONG i;

    ExInitializeDriverRuntime(DrvRtPoolNxOptIn);

    RtlInitUnicodeString(&deviceName, HWDIAG_DEVICE_NAME);
    RtlInitUnicodeString(&symlinkName, HWDIAG_SYMLINK_NAME);

    status = IoCreateDeviceSecure(
        DriverObject,
        sizeof(HWDIAG_DEVICE_EXTENSION),
        &deviceName,
        FILE_DEVICE_HWDIAG,
        FILE_DEVICE_SECURE_OPEN,
        FALSE,
        &SDDL_DEVOBJ_SYS_ALL_ADM_ALL,
        &HWDIAG_DEVICE_CLASS_GUID,
        &g_ControlDevice
    );
    if (!NT_SUCCESS(status)) {
        return status;
    }

    ext = (PHWDIAG_DEVICE_EXTENSION)g_ControlDevice->DeviceExtension;
    RtlZeroMemory(ext, sizeof(HWDIAG_DEVICE_EXTENSION));
    ext->Magic = HWDIAG_DEV_MAGIC_CONTROL;
    ext->Enabled = 0;
    ext->Mode = HwDiagModePersistent;
    KeInitializeSpinLock(&ext->SeedLock);

    // Generate initial 128-bit cryptographic seed via CNG
    if (!NT_SUCCESS(BCryptGenRandom(NULL, (PUCHAR)&initialSeed, sizeof(initialSeed), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        LARGE_INTEGER ticks;
        KeQueryTickCount(&ticks);
        initialSeed.Lo = (UINT64)ticks.QuadPart ^ 0x5A17C93E8B42D105ULL;
        initialSeed.Hi = HwDiagMix64(initialSeed.Lo);
    }
    ext->SeedLo = initialSeed.Lo;
    ext->SeedHi = initialSeed.Hi;

    status = IoCreateSymbolicLink(&symlinkName, &deviceName);
    if (!NT_SUCCESS(status)) {
        HwDiagCleanup(DriverObject);
        return status;
    }
    g_SymlinkCreated = TRUE;

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; ++i) {
        DriverObject->MajorFunction[i] = HwDiagDispatchPassThrough;
    }
    DriverObject->DriverUnload = HwDiagUnload;
    DriverObject->MajorFunction[IRP_MJ_CREATE] = HwDiagDispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_CLOSE] = HwDiagDispatchCreateClose;
    DriverObject->MajorFunction[IRP_MJ_DEVICE_CONTROL] = HwDiagDispatchDeviceControl;
    DriverObject->MajorFunction[IRP_MJ_QUERY_VOLUME_INFORMATION] = HwDiagDispatchQueryVolume;
    DriverObject->MajorFunction[IRP_MJ_PNP] = HwDiagDispatchPnp;

    g_ControlDevice->Flags |= DO_BUFFERED_IO;
    g_ControlDevice->Flags &= ~DO_DEVICE_INITIALIZING;

    // Initialize subsystems; non-fatal subsystem init failures leave control device up for diagnostics
    HwDiagSmbiosInit(initialSeed);
    HwDiagStorageInit(DriverObject);
    HwDiagTpmInit(DriverObject);
    HwDiagGpuInit(DriverObject);
    HwDiagRegistryInit(DriverObject);
    HwDiagNdisInit(DriverObject, RegistryPath);

    return STATUS_SUCCESS;
}

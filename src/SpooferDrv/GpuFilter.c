#include "GpuFilter.h"
#include "StorageFilter.h"
#include <ntstrsafe.h>

typedef struct _HWDIAG_GPU_FILTER_EXT {
    ULONG Magic; // HWDIAG_DEV_MAGIC_GPU
    PDEVICE_OBJECT SelfDevice;
    PDEVICE_OBJECT LowerDevice;
    PDEVICE_OBJECT TargetDevice;
    ULONG GpuIndex;
    IO_REMOVE_LOCK RemoveLock;
    LIST_ENTRY ListEntry;
} HWDIAG_GPU_FILTER_EXT, *PHWDIAG_GPU_FILTER_EXT;

static PDRIVER_OBJECT g_GpuDriverObject = NULL;
static FAST_MUTEX g_GpuListLock;
static LIST_ENTRY g_GpuListHead;
static LONG g_GpuAttachedCount = 0;

// Scan buffer for ASCII "GPU-" UUID strings (40 chars: GPU-xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx)
// and rewrite hex digits deterministically without altering structure offsets.
static VOID HwDiagMaskGpuUuidStrings(
    _Inout_updates_bytes_(Len) PUCHAR Buf,
    _In_ ULONG Len,
    _In_ HWDIAG_SEED Seed,
    _In_ ULONG GpuIndex
)
{
    static const char kHex[] = "0123456789abcdef";
    if (Buf == NULL || Len < 40) return;

    for (ULONG i = 0; i + 40 <= Len; ++i) {
        if (Buf[i] == 'G' && Buf[i + 1] == 'P' && Buf[i + 2] == 'U' && Buf[i + 3] == '-' &&
            Buf[i + 12] == '-' && Buf[i + 17] == '-' && Buf[i + 22] == '-' && Buf[i + 27] == '-') {
            UINT64 state = HwDiagDeriveU64(Seed, 0x47505555ULL /* 'GPUU' */, GpuIndex + i);
            for (ULONG j = 4; j < 40; ++j) {
                if (Buf[i + j] == '-') continue;
                state = HwDiagMix64(state + j);
                Buf[i + j] = (UCHAR)kHex[state % 16];
            }
            i += 39;
        }
    }
}

static NTSTATUS HwDiagGpuDeviceControlCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context
)
{
    PHWDIAG_GPU_FILTER_EXT ext = (PHWDIAG_GPU_FILTER_EXT)DeviceObject->DeviceExtension;
    HWDIAG_SEED seed = { 0, 0 };
    UNREFERENCED_PARAMETER(Context);

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }

    if (NT_SUCCESS(Irp->IoStatus.Status) &&
        Irp->AssociatedIrp.SystemBuffer != NULL &&
        Irp->IoStatus.Information >= 40 &&
        Irp->IoStatus.Information <= 65536 &&
        HwDiagIsSpoofEnabled(&seed)) {
        HwDiagMaskGpuUuidStrings(
            (PUCHAR)Irp->AssociatedIrp.SystemBuffer,
            (ULONG)Irp->IoStatus.Information,
            seed,
            ext->GpuIndex
        );
    }

    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return STATUS_SUCCESS;
}

NTSTATUS HwDiagGpuDispatchPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_GPU_FILTER_EXT ext = (PHWDIAG_GPU_FILTER_EXT)DeviceObject->DeviceExtension;
    NTSTATUS status = IoAcquireRemoveLock(&ext->RemoveLock, Irp);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return status;
}

NTSTATUS HwDiagGpuDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_GPU_FILTER_EXT ext = (PHWDIAG_GPU_FILTER_EXT)DeviceObject->DeviceExtension;
    NTSTATUS status = IoAcquireRemoveLock(&ext->RemoveLock, Irp);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    IoCopyCurrentIrpStackLocationToNext(Irp);
    IoSetCompletionRoutine(Irp, HwDiagGpuDeviceControlCompletion, NULL, TRUE, TRUE, TRUE);
    return IoCallDriver(ext->LowerDevice, Irp);
}

NTSTATUS HwDiagGpuDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_GPU_FILTER_EXT ext = (PHWDIAG_GPU_FILTER_EXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = IoAcquireRemoveLock(&ext->RemoveLock, Irp);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    if (stack->MinorFunction == IRP_MN_REMOVE_DEVICE) {
        IoSkipCurrentIrpStackLocation(Irp);
        status = IoCallDriver(ext->LowerDevice, Irp);
        IoReleaseRemoveLockAndWait(&ext->RemoveLock, Irp);

        ExAcquireFastMutex(&g_GpuListLock);
        RemoveEntryList(&ext->ListEntry);
        InterlockedDecrement(&g_GpuAttachedCount);
        ExReleaseFastMutex(&g_GpuListLock);

        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(DeviceObject);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return status;
}

static VOID HwDiagAttachGpuName(_In_z_ const wchar_t* Name, _In_ ULONG GpuIndex)
{
    UNICODE_STRING devName;
    PFILE_OBJECT fileObj = NULL;
    PDEVICE_OBJECT targetDev = NULL;
    PDEVICE_OBJECT topDev = NULL;
    PDEVICE_OBJECT filterDev = NULL;
    PHWDIAG_GPU_FILTER_EXT ext = NULL;
    NTSTATUS status;

    RtlInitUnicodeString(&devName, Name);
    status = IoGetDeviceObjectPointer(&devName, FILE_READ_ATTRIBUTES, &fileObj, &targetDev);
    if (!NT_SUCCESS(status)) {
        return;
    }

    topDev = IoGetAttachedDeviceReference(targetDev);
    ObDereferenceObject(fileObj);
    if (topDev == NULL || topDev->DriverObject == g_GpuDriverObject) {
        if (topDev != NULL) ObDereferenceObject(topDev);
        return;
    }

    status = IoCreateDevice(
        g_GpuDriverObject,
        sizeof(HWDIAG_GPU_FILTER_EXT),
        NULL,
        topDev->DeviceType,
        topDev->Characteristics & FILE_CHARACTERISTIC_PNP_DEVICE,
        FALSE,
        &filterDev
    );
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(topDev);
        return;
    }

    ext = (PHWDIAG_GPU_FILTER_EXT)filterDev->DeviceExtension;
    RtlZeroMemory(ext, sizeof(HWDIAG_GPU_FILTER_EXT));
    ext->Magic = HWDIAG_DEV_MAGIC_GPU;
    ext->SelfDevice = filterDev;
    ext->TargetDevice = topDev;
    ext->GpuIndex = GpuIndex;
    IoInitializeRemoveLock(&ext->RemoveLock, 'rGpH', 0, 0);

    filterDev->Flags |= (topDev->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE));

    status = IoAttachDeviceToDeviceStackSafe(filterDev, topDev, &ext->LowerDevice);
    ObDereferenceObject(topDev);
    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(filterDev);
        return;
    }

    ExAcquireFastMutex(&g_GpuListLock);
    InsertTailList(&g_GpuListHead, &ext->ListEntry);
    InterlockedIncrement(&g_GpuAttachedCount);
    ExReleaseFastMutex(&g_GpuListLock);

    filterDev->Flags &= ~DO_DEVICE_INITIALIZING;
}

NTSTATUS HwDiagGpuInit(_In_ PDRIVER_OBJECT DriverObject)
{
    g_GpuDriverObject = DriverObject;
    ExInitializeFastMutex(&g_GpuListLock);
    InitializeListHead(&g_GpuListHead);

    HwDiagAttachGpuName(L"\\Device\\NvAdminDevice", 0);
    HwDiagAttachGpuName(L"\\Device\\Video0", 1);
    HwDiagAttachGpuName(L"\\Device\\Video1", 2);
    return STATUS_SUCCESS;
}

VOID HwDiagGpuShutdown(VOID)
{
    for (;;) {
        PHWDIAG_GPU_FILTER_EXT ext = NULL;
        ExAcquireFastMutex(&g_GpuListLock);
        if (!IsListEmpty(&g_GpuListHead)) {
            PLIST_ENTRY entry = RemoveHeadList(&g_GpuListHead);
            ext = CONTAINING_RECORD(entry, HWDIAG_GPU_FILTER_EXT, ListEntry);
            InterlockedDecrement(&g_GpuAttachedCount);
        }
        ExReleaseFastMutex(&g_GpuListLock);

        if (ext == NULL) break;

        IoAcquireRemoveLock(&ext->RemoveLock, ext);
        IoReleaseRemoveLockAndWait(&ext->RemoveLock, ext);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->SelfDevice);
    }
}

LONG HwDiagGetGpuAttachedCount(VOID)
{
    return InterlockedCompareExchange(&g_GpuAttachedCount, 0, 0);
}

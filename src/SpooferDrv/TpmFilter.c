#include "TpmFilter.h"
#include "StorageFilter.h"
#include <ntstrsafe.h>

// Magic distinguishes TPM filter DOs from Storage filter DOs and Control DO
#define HWDIAG_DEV_MAGIC_TPM 0x54504D46u /* 'TPMF' */

typedef struct _HWDIAG_TPM_FILTER_EXT {
    ULONG Magic; // HWDIAG_DEV_MAGIC_TPM
    PDEVICE_OBJECT SelfDevice;
    PDEVICE_OBJECT LowerDevice;
    IO_REMOVE_LOCK RemoveLock;
} HWDIAG_TPM_FILTER_EXT, *PHWDIAG_TPM_FILTER_EXT;

static PDRIVER_OBJECT g_TpmDriverObject = NULL;
static PHWDIAG_TPM_FILTER_EXT g_TpmExt = NULL;
static LONG g_TpmAttached = 0;

typedef struct _HWDIAG_TPM_CTX {
    ULONG CommandCode;
    ULONG HandleOrIndex;
} HWDIAG_TPM_CTX, *PHWDIAG_TPM_CTX;

static __inline ULONG HwDiagReadBe32(_In_reads_bytes_(4) const UCHAR* p)
{
    return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | (ULONG)p[3];
}

static NTSTATUS HwDiagTpmDeviceControlCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context
)
{
    PHWDIAG_TPM_CTX ctx = (PHWDIAG_TPM_CTX)Context;
    PHWDIAG_TPM_FILTER_EXT ext = (PHWDIAG_TPM_FILTER_EXT)DeviceObject->DeviceExtension;
    HWDIAG_SEED seed = { 0, 0 };

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }

    if (ctx != NULL && NT_SUCCESS(Irp->IoStatus.Status) &&
        Irp->AssociatedIrp.SystemBuffer != NULL &&
        Irp->IoStatus.Information >= 14 &&
        HwDiagIsSpoofEnabled(&seed)) {

        PUCHAR rsp = (PUCHAR)Irp->AssociatedIrp.SystemBuffer;
        ULONG rspCode = HwDiagReadBe32(rsp + 6);

        // Only patch successful TPM2 responses for EK ReadPublic (0x173) or EK Cert NV_Read (0x14E)
        // Leaves SRK, Unseal, PCR, and Quote untouched so BitLocker and Windows Hello continue working.
        if (rspCode == 0) {
            ULONG totalLen = (ULONG)Irp->IoStatus.Information;
            if (ctx->CommandCode == 0x00000173u && ctx->HandleOrIndex == 0x81010001u && totalLen > 24) {
                // TPM2_ReadPublic response: mask public key tail deterministically
                UINT64 r = HwDiagDeriveU64(seed, 0x54504D454BULL, 1);
                ULONG start = totalLen - min((ULONG)32, totalLen - 20);
                for (ULONG i = start; i < totalLen; ++i) {
                    r = HwDiagMix64(r + i);
                    rsp[i] ^= (UCHAR)(r & 0xFFu);
                }
            } else if (ctx->CommandCode == 0x0000014Eu &&
                       (ctx->HandleOrIndex == 0x01C00002u || ctx->HandleOrIndex == 0x01C0000Au) &&
                       totalLen > 24) {
                // TPM2_NV_Read on EK Certificate NV index: mask cert serial/modulus bytes
                UINT64 r = HwDiagDeriveU64(seed, 0x54504D4E56ULL, ctx->HandleOrIndex);
                ULONG start = 16;
                ULONG end = min(totalLen, (ULONG)64);
                for (ULONG i = start; i < end; ++i) {
                    r = HwDiagMix64(r + i);
                    rsp[i] ^= (UCHAR)(r & 0xFFu);
                }
            }
        }
    }

    if (ctx != NULL) {
        ExFreePoolWithTag(ctx, 'mTpH');
    }
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return STATUS_SUCCESS;
}

NTSTATUS HwDiagTpmDispatchPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_TPM_FILTER_EXT ext = (PHWDIAG_TPM_FILTER_EXT)DeviceObject->DeviceExtension;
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

NTSTATUS HwDiagTpmDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_TPM_FILTER_EXT ext = (PHWDIAG_TPM_FILTER_EXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = IoAcquireRemoveLock(&ext->RemoveLock, Irp);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    if (Irp->AssociatedIrp.SystemBuffer != NULL &&
        stack->Parameters.DeviceIoControl.InputBufferLength >= 14) {
        const UCHAR* cmd = (const UCHAR*)Irp->AssociatedIrp.SystemBuffer;
        ULONG cmdCode = HwDiagReadBe32(cmd + 6);
        if (cmdCode == 0x00000173u || cmdCode == 0x0000014Eu) {
            PHWDIAG_TPM_CTX ctx = (PHWDIAG_TPM_CTX)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(HWDIAG_TPM_CTX), 'mTpH');
            if (ctx != NULL) {
                ctx->CommandCode = cmdCode;
                ctx->HandleOrIndex = (cmdCode == 0x00000173u)
                    ? HwDiagReadBe32(cmd + 10)
                    : ((stack->Parameters.DeviceIoControl.InputBufferLength >= 18) ? HwDiagReadBe32(cmd + 14) : 0);

                IoCopyCurrentIrpStackLocationToNext(Irp);
                IoSetCompletionRoutine(Irp, HwDiagTpmDeviceControlCompletion, ctx, TRUE, TRUE, TRUE);
                return IoCallDriver(ext->LowerDevice, Irp);
            }
        }
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return status;
}

NTSTATUS HwDiagTpmDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_TPM_FILTER_EXT ext = (PHWDIAG_TPM_FILTER_EXT)DeviceObject->DeviceExtension;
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
        InterlockedExchange(&g_TpmAttached, 0);
        g_TpmExt = NULL;
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(DeviceObject);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return status;
}

NTSTATUS HwDiagTpmInit(_In_ PDRIVER_OBJECT DriverObject)
{
    UNICODE_STRING tpmName;
    PFILE_OBJECT fileObj = NULL;
    PDEVICE_OBJECT targetDev = NULL;
    PDEVICE_OBJECT topDev = NULL;
    PDEVICE_OBJECT filterDev = NULL;
    NTSTATUS status;

    g_TpmDriverObject = DriverObject;
    RtlInitUnicodeString(&tpmName, L"\\Device\\TPM");

    status = IoGetDeviceObjectPointer(&tpmName, FILE_READ_ATTRIBUTES, &fileObj, &targetDev);
    if (!NT_SUCCESS(status)) {
        return STATUS_SUCCESS; // TPM device not present on this system
    }

    topDev = IoGetAttachedDeviceReference(targetDev);
    ObDereferenceObject(fileObj);
    if (topDev == NULL) {
        return STATUS_SUCCESS;
    }

    status = IoCreateDevice(
        DriverObject,
        sizeof(HWDIAG_TPM_FILTER_EXT),
        NULL,
        topDev->DeviceType,
        topDev->Characteristics & FILE_CHARACTERISTIC_PNP_DEVICE,
        FALSE,
        &filterDev
    );
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(topDev);
        return status;
    }

    g_TpmExt = (PHWDIAG_TPM_FILTER_EXT)filterDev->DeviceExtension;
    RtlZeroMemory(g_TpmExt, sizeof(HWDIAG_TPM_FILTER_EXT));
    g_TpmExt->Magic = HWDIAG_DEV_MAGIC_TPM;
    g_TpmExt->SelfDevice = filterDev;
    IoInitializeRemoveLock(&g_TpmExt->RemoveLock, 'rTpH', 0, 0);

    filterDev->Flags |= (topDev->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE));

    status = IoAttachDeviceToDeviceStackSafe(filterDev, topDev, &g_TpmExt->LowerDevice);
    ObDereferenceObject(topDev);
    if (!NT_SUCCESS(status)) {
        g_TpmExt = NULL;
        IoDeleteDevice(filterDev);
        return status;
    }

    InterlockedExchange(&g_TpmAttached, 1);
    filterDev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

VOID HwDiagTpmShutdown(VOID)
{
    if (g_TpmExt != NULL) {
        PHWDIAG_TPM_FILTER_EXT ext = g_TpmExt;
        g_TpmExt = NULL;
        InterlockedExchange(&g_TpmAttached, 0);
        IoAcquireRemoveLock(&ext->RemoveLock, ext);
        IoReleaseRemoveLockAndWait(&ext->RemoveLock, ext);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->SelfDevice);
    }
}

LONG HwDiagGetTpmAttachedCount(VOID)
{
    return InterlockedCompareExchange(&g_TpmAttached, 0, 0);
}

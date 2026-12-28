#include "StorageFilter.h"
#include <ntstrsafe.h>
#include <initguid.h>
#include <ntddstor.h>
#include <wdmguid.h>

#ifndef IOCTL_SMART_RECEIVE_DRIVE_DATA
#define IOCTL_SMART_RECEIVE_DRIVE_DATA \
    CTL_CODE(IOCTL_DISK_BASE, 0x0022, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#endif

#ifndef PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_DEVICES
#define PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_DEVICES 0x00000001
#endif

// StorageDeviceSerialNumberProperty = 3 in ntddstor.h on WDK 10+; guard for clarity
#define HWDIAG_STORAGE_DEVICE_PROPERTY        0
#define HWDIAG_STORAGE_ADAPTER_PROPERTY       1
#define HWDIAG_STORAGE_DEVICE_SERIAL_PROPERTY 3

static PDRIVER_OBJECT g_StorageDriverObject = NULL;
static FAST_MUTEX g_FilterListLock;
static LIST_ENTRY g_FilterListHead;
static LONG g_FilterCount = 0;
static ULONG g_NextDeviceIndex = 0;

static PVOID g_PnpNotifyDisk = NULL;
static PVOID g_PnpNotifyVolume = NULL;
static PVOID g_PnpNotifyCdrom = NULL;

typedef struct _HWDIAG_IRP_CONTEXT {
    ULONG IoControlCode;
    ULONG SubCode;
    ULONG DeviceIndex;
    PMDL DirectMdl;
    ULONG DirectLen;
    UCHAR Cdb[16];
    UCHAR AtaCommand;
} HWDIAG_IRP_CONTEXT, *PHWDIAG_IRP_CONTEXT;

// Write ASCII string into ATA IDENTIFY 16-bit big-endian word-swapped buffer
static VOID HwDiagWriteAtaSwappedString(
    _Out_writes_bytes_(byteLen) PUCHAR Dest,
    _In_ ULONG ByteLen,
    _In_z_ const char* Src
)
{
    ULONG i;
    ULONG srcLen = 0;
    while (Src[srcLen] != '\0') {
        ++srcLen;
    }

    for (i = 0; i + 1 < ByteLen; i += 2) {
        UCHAR c0 = (i < srcLen) ? (UCHAR)Src[i] : ' ';
        UCHAR c1 = (i + 1 < srcLen) ? (UCHAR)Src[i + 1] : ' ';
        // ATA IDENTIFY swaps each pair of bytes within a 16-bit word
        Dest[i] = c1;
        Dest[i + 1] = c0;
    }
}

// Extract model string (words 27..46, 40 bytes swapped) to detect vendor accurately
static VOID HwDiagReadAtaSwappedString(
    _In_reads_bytes_(ByteLen) const UCHAR* Src,
    _In_ ULONG ByteLen,
    _Out_writes_(OutSize) char* OutBuf,
    _In_ ULONG OutSize
)
{
    ULONG i;
    ULONG out = 0;
    for (i = 0; i + 1 < ByteLen && out + 2 < OutSize; i += 2) {
        OutBuf[out++] = (char)Src[i + 1];
        OutBuf[out++] = (char)Src[i];
    }
    OutBuf[out] = '\0';
}

// Patch 512-byte ATA IDENTIFY DEVICE / IDENTIFY PACKET DEVICE sector in place
static VOID HwDiagPatchAtaIdentifySector(
    _Inout_updates_bytes_(512) PUCHAR Sector,
    _In_ HWDIAG_SEED Seed,
    _In_ ULONG DeviceIndex
)
{
    char model[44];
    char serial[32];
    HWDIAG_VENDOR_KIND vendor;
    UCHAR sum = 0;
    ULONG i;

    HwDiagReadAtaSwappedString(Sector + 54 /* word 27 */, 40, model, sizeof(model));
    vendor = HwDiagDetectVendor(model);
    HwDiagFormatDiskSerial(Seed, DeviceIndex, vendor, serial, sizeof(serial));

    // Words 10..19 (bytes 20..39) = 20-byte ASCII serial number
    HwDiagWriteAtaSwappedString(Sector + 20, 20, serial);

    // Update ATA checksum at byte 511 if byte 510 == 0xA5 (ATA8-ACS integrity word)
    if (Sector[510] == 0xA5) {
        for (i = 0; i < 511; ++i) {
            sum = (UCHAR)(sum + Sector[i]);
        }
        Sector[511] = (UCHAR)(0 - sum);
    }
}

// Patch SCSI INQUIRY VPD pages (0x80 Unit Serial Number, 0x83 Device Identification)
static VOID HwDiagPatchScsiInquiry(
    _Inout_updates_bytes_(Len) PUCHAR Buf,
    _In_ ULONG Len,
    _In_reads_(16) const UCHAR* Cdb,
    _In_ HWDIAG_SEED Seed,
    _In_ ULONG DeviceIndex
)
{
    char serial[32];
    size_t serLen;

    if (Len < 4) return;

    // EVPD bit set?
    if ((Cdb[1] & 0x01) != 0) {
        UCHAR pageCode = Cdb[2];
        if (pageCode == 0x80 && Buf[1] == 0x80) {
            ULONG pageLen = Buf[3];
            if (4 + pageLen <= Len && pageLen > 0) {
                serLen = HwDiagFormatDiskSerial(Seed, DeviceIndex, HwVendorGeneric, serial, sizeof(serial));
                RtlFillMemory(Buf + 4, pageLen, ' ');
                RtlCopyMemory(Buf + 4, serial, min(pageLen, (ULONG)serLen));
            }
        } else if (pageCode == 0x83 && Buf[1] == 0x83) {
            ULONG totalLen = ((ULONG)Buf[2] << 8) | Buf[3];
            ULONG offset = 4;
            if (4 + totalLen > Len) totalLen = Len - 4;
            while (offset + 4 <= 4 + totalLen) {
                UCHAR idLen = Buf[offset + 3];
                if (offset + 4 + idLen > 4 + totalLen) break;
                if (idLen > 0) {
                    UINT64 r = HwDiagDeriveU64(Seed, 0x5650443833ULL, DeviceIndex + offset);
                    UCHAR codeSet = Buf[offset] & 0x0F;
                    if (codeSet == 2 || codeSet == 3) {
                        // ASCII descriptor
                        serLen = HwDiagFormatDiskSerial(Seed, DeviceIndex, HwVendorGeneric, serial, sizeof(serial));
                        RtlFillMemory(Buf + offset + 4, idLen, ' ');
                        RtlCopyMemory(Buf + offset + 4, serial, min(idLen, (ULONG)serLen));
                    } else {
                        // Binary descriptor (NAA/EUI)
                        for (ULONG k = 0; k < idLen; ++k) {
                            Buf[offset + 4 + k] ^= (UCHAR)((r >> ((k % 8) * 8)) & 0xFFu);
                        }
                    }
                }
                offset += 4 + idLen;
            }
        }
    }
}

static NTSTATUS HwDiagStorageDeviceControlCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context
)
{
    PHWDIAG_IRP_CONTEXT ctx = (PHWDIAG_IRP_CONTEXT)Context;
    PHWDIAG_STORAGE_FILTER_EXT ext = (PHWDIAG_STORAGE_FILTER_EXT)DeviceObject->DeviceExtension;
    HWDIAG_SEED seed = { 0, 0 };

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }

    if (ctx != NULL && NT_SUCCESS(Irp->IoStatus.Status) && HwDiagIsSpoofEnabled(&seed)) {
        PVOID sysBuf = Irp->AssociatedIrp.SystemBuffer;
        ULONG_PTR info = Irp->IoStatus.Information;

        switch (ctx->IoControlCode) {
        case IOCTL_STORAGE_QUERY_PROPERTY:
            if (sysBuf != NULL && ctx->SubCode == HWDIAG_STORAGE_DEVICE_PROPERTY &&
                info >= sizeof(STORAGE_DEVICE_DESCRIPTOR)) {
                PSTORAGE_DEVICE_DESCRIPTOR desc = (PSTORAGE_DEVICE_DESCRIPTOR)sysBuf;
                if (desc->SerialNumberOffset != 0 && desc->SerialNumberOffset < info) {
                    const char* productId = (desc->ProductIdOffset != 0 && desc->ProductIdOffset < info)
                        ? (const char*)((PUCHAR)sysBuf + desc->ProductIdOffset)
                        : NULL;
                    HWDIAG_VENDOR_KIND vendor = HwDiagDetectVendor(productId);
                    char* targetSer = (char*)((PUCHAR)sysBuf + desc->SerialNumberOffset);
                    size_t avail = (size_t)(info - desc->SerialNumberOffset);
                    size_t origLen = strnlen(targetSer, avail);
                    if (origLen > 0 && origLen < avail) {
                        char newSer[64];
                        size_t newLen = HwDiagFormatDiskSerial(seed, ctx->DeviceIndex, vendor, newSer, sizeof(newSer));
                        size_t copyLen = min(origLen, newLen);
                        RtlZeroMemory(targetSer, origLen);
                        RtlCopyMemory(targetSer, newSer, copyLen);
                    }
                }
            } else if (sysBuf != NULL && ctx->SubCode == HWDIAG_STORAGE_DEVICE_SERIAL_PROPERTY &&
                       info > 4) {
                char newSer[64];
                size_t newLen = HwDiagFormatDiskSerial(seed, ctx->DeviceIndex, HwVendorGeneric, newSer, sizeof(newSer));
                char* dst = (char*)sysBuf;
                size_t avail = (size_t)info - 1;
                RtlZeroMemory(dst, avail);
                RtlCopyMemory(dst, newSer, min(avail, newLen));
            }
            break;

        case IOCTL_SMART_RECEIVE_DRIVE_DATA:
            if (sysBuf != NULL && info >= sizeof(SENDCMDOUTPARAMS) - 1 + 512) {
                PSENDCMDOUTPARAMS outParams = (PSENDCMDOUTPARAMS)sysBuf;
                if (outParams->cBufferSize >= 512) {
                    HwDiagPatchAtaIdentifySector(outParams->bBuffer, seed, ctx->DeviceIndex);
                }
            }
            break;

        case IOCTL_ATA_PASS_THROUGH:
            if (sysBuf != NULL && info >= sizeof(ATA_PASS_THROUGH_EX) &&
                (ctx->AtaCommand == 0xEC || ctx->AtaCommand == 0xA1)) {
                PATA_PASS_THROUGH_EX apt = (PATA_PASS_THROUGH_EX)sysBuf;
                if (apt->DataBufferOffset >= sizeof(ATA_PASS_THROUGH_EX) &&
                    apt->DataTransferLength >= 512 &&
                    apt->DataBufferOffset + 512 <= info) {
                    HwDiagPatchAtaIdentifySector((PUCHAR)sysBuf + apt->DataBufferOffset, seed, ctx->DeviceIndex);
                }
            }
            break;

        case IOCTL_ATA_PASS_THROUGH_DIRECT:
            if (ctx->DirectMdl != NULL && ctx->DirectLen >= 512 &&
                (ctx->AtaCommand == 0xEC || ctx->AtaCommand == 0xA1)) {
                PUCHAR mapped = (PUCHAR)MmGetSystemAddressForMdlSafe(ctx->DirectMdl, NormalPagePriority | MdlMappingNoExecute);
                if (mapped != NULL) {
                    HwDiagPatchAtaIdentifySector(mapped, seed, ctx->DeviceIndex);
                }
            }
            break;

        case IOCTL_SCSI_PASS_THROUGH:
            if (sysBuf != NULL && info >= sizeof(SCSI_PASS_THROUGH) && ctx->Cdb[0] == 0x12) {
                PSCSI_PASS_THROUGH spt = (PSCSI_PASS_THROUGH)sysBuf;
                if (spt->DataBufferOffset >= sizeof(SCSI_PASS_THROUGH) &&
                    spt->DataBufferOffset + spt->DataTransferLength <= info) {
                    HwDiagPatchScsiInquiry(
                        (PUCHAR)sysBuf + spt->DataBufferOffset,
                        spt->DataTransferLength,
                        ctx->Cdb,
                        seed,
                        ctx->DeviceIndex
                    );
                }
            }
            break;

        case IOCTL_SCSI_PASS_THROUGH_DIRECT:
            if (ctx->DirectMdl != NULL && ctx->DirectLen > 0 && ctx->Cdb[0] == 0x12) {
                PUCHAR mapped = (PUCHAR)MmGetSystemAddressForMdlSafe(ctx->DirectMdl, NormalPagePriority | MdlMappingNoExecute);
                if (mapped != NULL) {
                    HwDiagPatchScsiInquiry(mapped, ctx->DirectLen, ctx->Cdb, seed, ctx->DeviceIndex);
                }
            }
            break;

        default:
            break;
        }
    }

    if (ctx != NULL) {
        if (ctx->DirectMdl != NULL) {
            MmUnlockPages(ctx->DirectMdl);
            IoFreeMdl(ctx->DirectMdl);
            ctx->DirectMdl = NULL;
        }
        ExFreePoolWithTag(ctx, 'tSwH');
    }
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return STATUS_SUCCESS;
}

static NTSTATUS HwDiagQueryVolumeCompletion(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context
)
{
    PHWDIAG_STORAGE_FILTER_EXT ext = (PHWDIAG_STORAGE_FILTER_EXT)DeviceObject->DeviceExtension;
    HWDIAG_SEED seed = { 0, 0 };
    UNREFERENCED_PARAMETER(Context);

    if (Irp->PendingReturned) {
        IoMarkIrpPending(Irp);
    }

    if (NT_SUCCESS(Irp->IoStatus.Status) &&
        Irp->AssociatedIrp.SystemBuffer != NULL &&
        Irp->IoStatus.Information >= sizeof(FILE_FS_VOLUME_INFORMATION) &&
        HwDiagIsSpoofEnabled(&seed)) {
        PFILE_FS_VOLUME_INFORMATION volInfo = (PFILE_FS_VOLUME_INFORMATION)Irp->AssociatedIrp.SystemBuffer;
        volInfo->VolumeSerialNumber = HwDiagDeriveVolumeSerial(seed, ext->DeviceIndex);
    }

    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return STATUS_SUCCESS;
}

NTSTATUS HwDiagStorageDispatchPassThrough(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_STORAGE_FILTER_EXT ext = (PHWDIAG_STORAGE_FILTER_EXT)DeviceObject->DeviceExtension;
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

NTSTATUS HwDiagStorageDispatchDeviceControl(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_STORAGE_FILTER_EXT ext = (PHWDIAG_STORAGE_FILTER_EXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = stack->Parameters.DeviceIoControl.IoControlCode;
    NTSTATUS status = IoAcquireRemoveLock(&ext->RemoveLock, Irp);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    if (code == IOCTL_STORAGE_QUERY_PROPERTY ||
        code == IOCTL_SMART_RECEIVE_DRIVE_DATA ||
        code == IOCTL_ATA_PASS_THROUGH ||
        code == IOCTL_ATA_PASS_THROUGH_DIRECT ||
        code == IOCTL_SCSI_PASS_THROUGH ||
        code == IOCTL_SCSI_PASS_THROUGH_DIRECT) {

        PHWDIAG_IRP_CONTEXT ctx = (PHWDIAG_IRP_CONTEXT)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(HWDIAG_IRP_CONTEXT), 'tSwH');
        if (ctx != NULL) {
            RtlZeroMemory(ctx, sizeof(HWDIAG_IRP_CONTEXT));
            ctx->IoControlCode = code;
            ctx->DeviceIndex = ext->DeviceIndex;

            if (code == IOCTL_STORAGE_QUERY_PROPERTY &&
                Irp->AssociatedIrp.SystemBuffer != NULL &&
                stack->Parameters.DeviceIoControl.InputBufferLength >= sizeof(STORAGE_PROPERTY_QUERY)) {
                PSTORAGE_PROPERTY_QUERY q = (PSTORAGE_PROPERTY_QUERY)Irp->AssociatedIrp.SystemBuffer;
                ctx->SubCode = (ULONG)q->PropertyId;
            } else if ((code == IOCTL_ATA_PASS_THROUGH || code == IOCTL_ATA_PASS_THROUGH_DIRECT) &&
                       Irp->AssociatedIrp.SystemBuffer != NULL &&
                       stack->Parameters.DeviceIoControl.InputBufferLength >= sizeof(ATA_PASS_THROUGH_EX)) {
                PATA_PASS_THROUGH_EX apt = (PATA_PASS_THROUGH_EX)Irp->AssociatedIrp.SystemBuffer;
                ctx->AtaCommand = apt->CurrentTaskFile[6];
                if (code == IOCTL_ATA_PASS_THROUGH_DIRECT &&
                    stack->Parameters.DeviceIoControl.InputBufferLength >= sizeof(ATA_PASS_THROUGH_DIRECT)) {
                    PATA_PASS_THROUGH_DIRECT aptd = (PATA_PASS_THROUGH_DIRECT)Irp->AssociatedIrp.SystemBuffer;
                    if (aptd->DataBuffer != NULL && aptd->DataTransferLength >= 512 && aptd->DataTransferLength <= 65536) {
                        PMDL mdl = IoAllocateMdl(aptd->DataBuffer, aptd->DataTransferLength, FALSE, FALSE, NULL);
                        if (mdl != NULL) {
                            __try {
                                MmProbeAndLockPages(mdl, Irp->RequestorMode, IoModifyAccess);
                                ctx->DirectMdl = mdl;
                                ctx->DirectLen = aptd->DataTransferLength;
                            } __except (EXCEPTION_EXECUTE_HANDLER) {
                                IoFreeMdl(mdl);
                            }
                        }
                    }
                }
            } else if ((code == IOCTL_SCSI_PASS_THROUGH || code == IOCTL_SCSI_PASS_THROUGH_DIRECT) &&
                       Irp->AssociatedIrp.SystemBuffer != NULL &&
                       stack->Parameters.DeviceIoControl.InputBufferLength >= sizeof(SCSI_PASS_THROUGH)) {
                PSCSI_PASS_THROUGH spt = (PSCSI_PASS_THROUGH)Irp->AssociatedIrp.SystemBuffer;
                RtlCopyMemory(ctx->Cdb, spt->Cdb, 16);
                if (code == IOCTL_SCSI_PASS_THROUGH_DIRECT &&
                    stack->Parameters.DeviceIoControl.InputBufferLength >= sizeof(SCSI_PASS_THROUGH_DIRECT)) {
                    PSCSI_PASS_THROUGH_DIRECT sptd = (PSCSI_PASS_THROUGH_DIRECT)Irp->AssociatedIrp.SystemBuffer;
                    if (sptd->DataBuffer != NULL && sptd->DataTransferLength > 0 && sptd->DataTransferLength <= 65536) {
                        PMDL mdl = IoAllocateMdl(sptd->DataBuffer, sptd->DataTransferLength, FALSE, FALSE, NULL);
                        if (mdl != NULL) {
                            __try {
                                MmProbeAndLockPages(mdl, Irp->RequestorMode, IoModifyAccess);
                                ctx->DirectMdl = mdl;
                                ctx->DirectLen = sptd->DataTransferLength;
                            } __except (EXCEPTION_EXECUTE_HANDLER) {
                                IoFreeMdl(mdl);
                            }
                        }
                    }
                }
            }

            IoCopyCurrentIrpStackLocationToNext(Irp);
            IoSetCompletionRoutine(Irp, HwDiagStorageDeviceControlCompletion, ctx, TRUE, TRUE, TRUE);
            return IoCallDriver(ext->LowerDevice, Irp);
        }
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return status;
}

NTSTATUS HwDiagStorageDispatchQueryVolume(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_STORAGE_FILTER_EXT ext = (PHWDIAG_STORAGE_FILTER_EXT)DeviceObject->DeviceExtension;
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(Irp);
    NTSTATUS status = IoAcquireRemoveLock(&ext->RemoveLock, Irp);
    if (!NT_SUCCESS(status)) {
        Irp->IoStatus.Status = status;
        Irp->IoStatus.Information = 0;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return status;
    }

    if (stack->Parameters.QueryVolume.FsInformationClass == FileFsVolumeInformation) {
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, HwDiagQueryVolumeCompletion, NULL, TRUE, TRUE, TRUE);
        return IoCallDriver(ext->LowerDevice, Irp);
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return status;
}

NTSTATUS HwDiagStorageDispatchPnp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _Inout_ PIRP Irp
)
{
    PHWDIAG_STORAGE_FILTER_EXT ext = (PHWDIAG_STORAGE_FILTER_EXT)DeviceObject->DeviceExtension;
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

        ExAcquireFastMutex(&g_FilterListLock);
        RemoveEntryList(&ext->ListEntry);
        InterlockedDecrement(&g_FilterCount);
        ExReleaseFastMutex(&g_FilterListLock);

        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(DeviceObject);
        return status;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    status = IoCallDriver(ext->LowerDevice, Irp);
    IoReleaseRemoveLock(&ext->RemoveLock, Irp);
    return status;
}

static BOOLEAN HwDiagIsTargetAlreadyAttached(
    _In_ PDEVICE_OBJECT TargetTopDevice
)
{
    PLIST_ENTRY entry;
    BOOLEAN found = FALSE;

    ExAcquireFastMutex(&g_FilterListLock);
    for (entry = g_FilterListHead.Flink; entry != &g_FilterListHead; entry = entry->Flink) {
        PHWDIAG_STORAGE_FILTER_EXT ext = CONTAINING_RECORD(entry, HWDIAG_STORAGE_FILTER_EXT, ListEntry);
        if (ext->TargetDevice == TargetTopDevice || ext->LowerDevice == TargetTopDevice || ext->SelfDevice == TargetTopDevice) {
            found = TRUE;
            break;
        }
    }
    ExReleaseFastMutex(&g_FilterListLock);
    return found;
}

static NTSTATUS HwDiagAttachToDeviceName(
    _In_ PUNICODE_STRING DeviceName,
    _In_ BOOLEAN IsVolume
)
{
    PFILE_OBJECT fileObject = NULL;
    PDEVICE_OBJECT targetDevice = NULL;
    PDEVICE_OBJECT topDevice = NULL;
    PDEVICE_OBJECT filterDevice = NULL;
    PHWDIAG_STORAGE_FILTER_EXT ext = NULL;
    NTSTATUS status;

    status = IoGetDeviceObjectPointer(DeviceName, FILE_READ_ATTRIBUTES, &fileObject, &targetDevice);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    topDevice = IoGetAttachedDeviceReference(targetDevice);
    ObDereferenceObject(fileObject);

    if (topDevice == NULL || topDevice->DriverObject == g_StorageDriverObject || HwDiagIsTargetAlreadyAttached(topDevice)) {
        if (topDevice != NULL) ObDereferenceObject(topDevice);
        return STATUS_SUCCESS;
    }

    status = IoCreateDevice(
        g_StorageDriverObject,
        sizeof(HWDIAG_STORAGE_FILTER_EXT),
        NULL,
        topDevice->DeviceType,
        topDevice->Characteristics & FILE_CHARACTERISTIC_PNP_DEVICE,
        FALSE,
        &filterDevice
    );
    if (!NT_SUCCESS(status)) {
        ObDereferenceObject(topDevice);
        return status;
    }

    ext = (PHWDIAG_STORAGE_FILTER_EXT)filterDevice->DeviceExtension;
    RtlZeroMemory(ext, sizeof(HWDIAG_STORAGE_FILTER_EXT));
    ext->Magic = HWDIAG_DEV_MAGIC_FILTER;
    ext->SelfDevice = filterDevice;
    ext->TargetDevice = topDevice;
    ext->IsVolume = IsVolume;
    ext->DeviceIndex = (ULONG)InterlockedIncrement((PLONG)&g_NextDeviceIndex);
    IoInitializeRemoveLock(&ext->RemoveLock, 'rSwH', 0, 0);

    filterDevice->Flags |= (topDevice->Flags & (DO_BUFFERED_IO | DO_DIRECT_IO | DO_POWER_PAGABLE));

    status = IoAttachDeviceToDeviceStackSafe(filterDevice, topDevice, &ext->LowerDevice);
    ObDereferenceObject(topDevice);

    if (!NT_SUCCESS(status)) {
        IoDeleteDevice(filterDevice);
        return status;
    }

    ExAcquireFastMutex(&g_FilterListLock);
    InsertTailList(&g_FilterListHead, &ext->ListEntry);
    InterlockedIncrement(&g_FilterCount);
    ExReleaseFastMutex(&g_FilterListLock);

    filterDevice->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}

static NTSTATUS HwDiagPnpDeviceInterfaceCallback(
    _In_ PVOID NotificationStructure,
    _In_opt_ PVOID Context
)
{
    PDEVICE_INTERFACE_CHANGE_NOTIFICATION notif = (PDEVICE_INTERFACE_CHANGE_NOTIFICATION)NotificationStructure;
    BOOLEAN isVolume = (Context != NULL);

    if (IsEqualGUID(&notif->Event, &GUID_DEVICE_INTERFACE_ARRIVAL) && notif->SymbolicLinkName != NULL) {
        HwDiagAttachToDeviceName(notif->SymbolicLinkName, isVolume);
    }
    return STATUS_SUCCESS;
}

static VOID HwDiagAttachStaticNames(VOID)
{
    wchar_t buf[64];
    UNICODE_STRING name;
    ULONG i;

    for (i = 0; i < 8; ++i) {
        RtlStringCbPrintfW(buf, sizeof(buf), L"\\Device\\Harddisk%u\\DR0", i);
        RtlInitUnicodeString(&name, buf);
        HwDiagAttachToDeviceName(&name, FALSE);
    }
    for (i = 1; i <= 16; ++i) {
        RtlStringCbPrintfW(buf, sizeof(buf), L"\\Device\\HarddiskVolume%u", i);
        RtlInitUnicodeString(&name, buf);
        HwDiagAttachToDeviceName(&name, TRUE);
    }
    for (i = 0; i < 4; ++i) {
        RtlStringCbPrintfW(buf, sizeof(buf), L"\\Device\\CdRom%u", i);
        RtlInitUnicodeString(&name, buf);
        HwDiagAttachToDeviceName(&name, FALSE);

        RtlStringCbPrintfW(buf, sizeof(buf), L"\\Device\\ScsiPort%u", i);
        RtlInitUnicodeString(&name, buf);
        HwDiagAttachToDeviceName(&name, FALSE);
    }
}

NTSTATUS HwDiagStorageInit(
    _In_ PDRIVER_OBJECT DriverObject
)
{
    g_StorageDriverObject = DriverObject;
    ExInitializeFastMutex(&g_FilterListLock);
    InitializeListHead(&g_FilterListHead);

    HwDiagAttachStaticNames();

    IoRegisterPlugPlayNotification(
        EventCategoryDeviceInterfaceChange,
        PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_DEVICES,
        (PVOID)&GUID_DEVINTERFACE_DISK,
        DriverObject,
        HwDiagPnpDeviceInterfaceCallback,
        NULL,
        &g_PnpNotifyDisk
    );

    IoRegisterPlugPlayNotification(
        EventCategoryDeviceInterfaceChange,
        PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_DEVICES,
        (PVOID)&GUID_DEVINTERFACE_VOLUME,
        DriverObject,
        HwDiagPnpDeviceInterfaceCallback,
        (PVOID)(ULONG_PTR)1,
        &g_PnpNotifyVolume
    );

    IoRegisterPlugPlayNotification(
        EventCategoryDeviceInterfaceChange,
        PNPNOTIFY_DEVICE_INTERFACE_INCLUDE_EXISTING_DEVICES,
        (PVOID)&GUID_DEVINTERFACE_CDROM,
        DriverObject,
        HwDiagPnpDeviceInterfaceCallback,
        NULL,
        &g_PnpNotifyCdrom
    );

    return STATUS_SUCCESS;
}

VOID HwDiagStorageShutdown(VOID)
{
    if (g_PnpNotifyDisk) {
        IoUnregisterPlugPlayNotificationEx(g_PnpNotifyDisk);
        g_PnpNotifyDisk = NULL;
    }
    if (g_PnpNotifyVolume) {
        IoUnregisterPlugPlayNotificationEx(g_PnpNotifyVolume);
        g_PnpNotifyVolume = NULL;
    }
    if (g_PnpNotifyCdrom) {
        IoUnregisterPlugPlayNotificationEx(g_PnpNotifyCdrom);
        g_PnpNotifyCdrom = NULL;
    }

    for (;;) {
        PHWDIAG_STORAGE_FILTER_EXT ext = NULL;
        ExAcquireFastMutex(&g_FilterListLock);
        if (!IsListEmpty(&g_FilterListHead)) {
            PLIST_ENTRY entry = RemoveHeadList(&g_FilterListHead);
            ext = CONTAINING_RECORD(entry, HWDIAG_STORAGE_FILTER_EXT, ListEntry);
            InterlockedDecrement(&g_FilterCount);
        }
        ExReleaseFastMutex(&g_FilterListLock);

        if (ext == NULL) break;

        IoAcquireRemoveLock(&ext->RemoveLock, ext);
        IoReleaseRemoveLockAndWait(&ext->RemoveLock, ext);
        IoDetachDevice(ext->LowerDevice);
        IoDeleteDevice(ext->SelfDevice);
    }
}

LONG HwDiagGetStorageAttachedCount(VOID)
{
    return InterlockedCompareExchange(&g_FilterCount, 0, 0);
}

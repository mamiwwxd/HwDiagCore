#include "NdisFilter.h"
#include "StorageFilter.h"
#pragma warning(push)
#pragma warning(disable: 4324)
#include <ndis.h>
#pragma warning(pop)

#ifndef OID_DOT11_CURRENT_ADDRESS
#define OID_DOT11_CURRENT_ADDRESS   0x0D010102u
#endif
#ifndef OID_DOT11_PERMANENT_ADDRESS
#define OID_DOT11_PERMANENT_ADDRESS 0x0D010103u
#endif

typedef struct _HWDIAG_NDIS_MODULE {
    NDIS_HANDLE FilterHandle;
    ULONG NicIndex;
} HWDIAG_NDIS_MODULE, *PHWDIAG_NDIS_MODULE;

static NDIS_HANDLE g_NdisFilterDriverHandle = NULL;
static LONG g_NdisActive = 0;
static LONG g_NextNicIndex = 0;

static NDIS_STATUS HwDiagFilterAttach(
    _In_ NDIS_HANDLE NdisFilterHandle,
    _In_ NDIS_HANDLE FilterDriverContext,
    _In_ PNDIS_FILTER_ATTACH_PARAMETERS AttachParameters
)
{
    PHWDIAG_NDIS_MODULE mod;
    NDIS_FILTER_ATTRIBUTES attrs;
    NDIS_STATUS status;

    UNREFERENCED_PARAMETER(FilterDriverContext);
    UNREFERENCED_PARAMETER(AttachParameters);

    mod = (PHWDIAG_NDIS_MODULE)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(HWDIAG_NDIS_MODULE), 'dNwH');
    if (mod == NULL) {
        return NDIS_STATUS_RESOURCES;
    }

    mod->FilterHandle = NdisFilterHandle;
    mod->NicIndex = (ULONG)InterlockedIncrement(&g_NextNicIndex);

    RtlZeroMemory(&attrs, sizeof(attrs));
    attrs.Header.Type = NDIS_OBJECT_TYPE_FILTER_ATTRIBUTES;
    attrs.Header.Revision = NDIS_FILTER_ATTRIBUTES_REVISION_1;
    attrs.Header.Size = sizeof(NDIS_FILTER_ATTRIBUTES);
    attrs.Flags = 0;

    status = NdisFSetAttributes(NdisFilterHandle, mod, &attrs);
    if (status != NDIS_STATUS_SUCCESS) {
        ExFreePoolWithTag(mod, 'dNwH');
        return status;
    }

    InterlockedIncrement(&g_NdisActive);
    return NDIS_STATUS_SUCCESS;
}

static VOID HwDiagFilterDetach(
    _In_ NDIS_HANDLE FilterModuleContext
)
{
    PHWDIAG_NDIS_MODULE mod = (PHWDIAG_NDIS_MODULE)FilterModuleContext;
    if (mod != NULL) {
        InterlockedDecrement(&g_NdisActive);
        ExFreePoolWithTag(mod, 'dNwH');
    }
}

static NDIS_STATUS HwDiagFilterOidRequest(
    _In_ NDIS_HANDLE FilterModuleContext,
    _In_ PNDIS_OID_REQUEST OidRequest
)
{
    PHWDIAG_NDIS_MODULE mod = (PHWDIAG_NDIS_MODULE)FilterModuleContext;
    return NdisFOidRequest(mod->FilterHandle, OidRequest);
}

static VOID HwDiagFilterOidRequestComplete(
    _In_ NDIS_HANDLE FilterModuleContext,
    _In_ PNDIS_OID_REQUEST OidRequest,
    _In_ NDIS_STATUS Status
)
{
    PHWDIAG_NDIS_MODULE mod = (PHWDIAG_NDIS_MODULE)FilterModuleContext;
    HWDIAG_SEED seed = { 0, 0 };

    if (Status == NDIS_STATUS_SUCCESS &&
        OidRequest->RequestType == NdisRequestQueryInformation &&
        HwDiagIsSpoofEnabled(&seed)) {

        NDIS_OID oid = OidRequest->DATA.QUERY_INFORMATION.Oid;
        if ((oid == OID_802_3_CURRENT_ADDRESS ||
             oid == OID_802_3_PERMANENT_ADDRESS ||
             oid == OID_DOT11_CURRENT_ADDRESS ||
             oid == OID_DOT11_PERMANENT_ADDRESS) &&
            OidRequest->DATA.QUERY_INFORMATION.InformationBuffer != NULL &&
            OidRequest->DATA.QUERY_INFORMATION.InformationBufferLength >= 6) {

            PUCHAR mac = (PUCHAR)OidRequest->DATA.QUERY_INFORMATION.InformationBuffer;
            UINT8 orig[6];
            UINT8 spoofed[6];
            RtlCopyMemory(orig, mac, 6);
            HwDiagDeriveMac(seed, mod->NicIndex, orig, spoofed);
            RtlCopyMemory(mac, spoofed, 6);
        }
    }

    NdisFOidRequestComplete(mod->FilterHandle, OidRequest, Status);
}

NTSTATUS HwDiagNdisInit(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
)
{
    NDIS_FILTER_DRIVER_CHARACTERISTICS chars;
    UNICODE_STRING friendlyName;
    UNICODE_STRING uniqueName;
    UNICODE_STRING serviceName;
    NDIS_STATUS status;

    RtlZeroMemory(&chars, sizeof(chars));
    chars.Header.Type = NDIS_OBJECT_TYPE_FILTER_DRIVER_CHARACTERISTICS;
    chars.Header.Revision = NDIS_FILTER_CHARACTERISTICS_REVISION_2;
    chars.Header.Size = NDIS_SIZEOF_FILTER_DRIVER_CHARACTERISTICS_REVISION_2;
    chars.MajorNdisVersion = 6;
    chars.MinorNdisVersion = 30;
    chars.MajorDriverVersion = 1;
    chars.MinorDriverVersion = 0;
    chars.Flags = 0;

    RtlInitUnicodeString(&friendlyName, L"Hardware Diagnostics NDIS Filter");
    RtlInitUnicodeString(&uniqueName, L"{8E7D2C10-5A4B-4F3E-9C21-1234567890AC}");
    RtlInitUnicodeString(&serviceName, L"hwdiagcore");

    chars.FriendlyName = friendlyName;
    chars.UniqueName = uniqueName;
    chars.ServiceName = serviceName;

    chars.AttachHandler = HwDiagFilterAttach;
    chars.DetachHandler = HwDiagFilterDetach;
    chars.OidRequestHandler = HwDiagFilterOidRequest;
    chars.OidRequestCompleteHandler = HwDiagFilterOidRequestComplete;

    status = NdisFRegisterFilterDriver(
        DriverObject,
        (NDIS_HANDLE)RegistryPath,
        &chars,
        &g_NdisFilterDriverHandle
    );

    return (status == NDIS_STATUS_SUCCESS) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

VOID HwDiagNdisShutdown(VOID)
{
    if (g_NdisFilterDriverHandle != NULL) {
        NdisFDeregisterFilterDriver(g_NdisFilterDriverHandle);
        g_NdisFilterDriverHandle = NULL;
    }
}

LONG HwDiagGetNdisFilterActive(VOID)
{
    return InterlockedCompareExchange(&g_NdisActive, 0, 0);
}

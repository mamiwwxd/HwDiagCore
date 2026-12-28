#pragma once

#include <ntddk.h>
#include "Identity.h"

NTSTATUS HwDiagNdisInit(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
);

VOID HwDiagNdisShutdown(
    VOID
);

LONG HwDiagGetNdisFilterActive(
    VOID
);

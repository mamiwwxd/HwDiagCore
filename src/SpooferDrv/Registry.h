#pragma once

#include <ntddk.h>
#include "Identity.h"

NTSTATUS HwDiagRegistryInit(
    _In_ PDRIVER_OBJECT DriverObject
);

VOID HwDiagRegistryShutdown(
    VOID
);

LONG HwDiagGetRegistryCallbackActive(
    VOID
);

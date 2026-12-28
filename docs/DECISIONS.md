# Architecture & Design Decisions

## Phase 1 (Skeleton + DriverEntry + INF + Build Scripts)

1. **Neutral Driver & Device Naming**
   - The Visual Studio project names remain `SpooferDrv`, `SpooferCtl`, and `SpooferVerify` as specified.
   - The compiled kernel binary is named `hwdiagcore.sys` (`<TargetName>hwdiagcore</TargetName>`), with service name `hwdiagcore`, device `\Device\HwDiagCore`, and symbolic link `\DosDevices\HwDiagCore`. This avoids obvious strings in the loaded driver list and device namespace.

2. **WDM vs. KMDF**
   - `SpooferDrv` uses raw WDM (`DriverType=WDM`) rather than KMDF, because later phases (storage IRP interception for `IRP_MJ_DEVICE_CONTROL` / `IRP_MJ_QUERY_VOLUME_INFORMATION`, passthrough IOCTLs, and stacked device attachment) are cleaner and avoid KMDF queue/request abstraction overhead.

3. **Control Device Security**
   - `IoCreateDeviceSecure` with `SDDL_DEVOBJ_SYS_ALL_ADM_ALL` (`wdmsec.lib`) restricts user-mode handles to `SYSTEM` and `Administrators`, preventing unprivileged processes from probing or toggling the control device.

4. **Shared IOCTL Protocol**
   - `src/Common/Ioctl.h` defines `HWDIAG_PROTOCOL_MAGIC` (`0x48574447`), `HWDIAG_PROTOCOL_VERSION`, and `StructSize` checks so user-mode CLIs and the kernel driver fail loudly on version/struct mismatches.

5. **Build Environment Note**
   - The solution targets `WindowsTargetPlatformVersion` `10.0.26100.0` (WDK 10.0.26100) and `v143` (VS 2022) with `/W4 /WX` (warnings treated as errors).

## Phases 2–8 Decisions

6. **SMBIOS & No-ntoskrnl-Patching Constraint**
   - `Smbios.c` patches legacy physical `_SM_` tables in place and `Registry.c` patches `mssmbios\Data\SMBiosData` on query. Hooking `NtQuerySystemInformation(SystemFirmwareTableInformation)` directly would require SSDT or `ntoskrnl` code patching, which is explicitly disallowed.

7. **Portable User-Mode EXEs & Native GUI (`SpooferUI`)**
   - `SpooferUI.exe`, `SpooferCtl.exe`, and `SpooferVerify.exe` use static CRT (`/MT` in MSVC, `-static` in MinGW) so the `Release` folder can be shared directly without requiring VC++ Redistributable.
   - `SpooferUI` is implemented in pure Win32 C++20 (`Comctl32`) with zero third-party UI libraries.

8. **NDIS 6.30 Lightweight Filter**
   - `NdisFilter.c` registers an NDIS 6.30 LWF (`NdisFRegisterFilterDriver`). For `FilterAttach` to bind automatically to adapters on Windows, NetCfg INF registration (`NetService` class) is required alongside the boot-start service.


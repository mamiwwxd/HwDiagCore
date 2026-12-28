# Hardware Identity Coverage Matrix

## Covered Identity Surfaces

| Value | API / Kernel Path | Status |
|---|---|---|
| Disk Serial | `IOCTL_STORAGE_QUERY_PROPERTY` (`StorageDeviceProperty`, `StorageDeviceSerialNumberProperty`) | Covered (`StorageFilter.c`) |
| Disk Serial (ATA/SMART) | `IOCTL_SMART_RECEIVE_DRIVE_DATA`, `IOCTL_ATA_PASS_THROUGH[_DIRECT]` (0xEC, 0xA1) | Covered (`StorageFilter.c`) |
| Disk Serial (SCSI VPD) | `IOCTL_SCSI_PASS_THROUGH[_DIRECT]` (INQUIRY VPD 0x80, 0x83) | Covered (`StorageFilter.c`) |
| Volume Serial | `IRP_MJ_QUERY_VOLUME_INFORMATION` (`FileFsVolumeInformation`) | Covered (`StorageFilter.c`) |
| SMBIOS (BIOS, System, Board, Chassis, DIMM) | Legacy `_SM_` physical scan + `mssmbios\Data\SMBiosData` registry hook | Covered (`Smbios.c`, `Registry.c`) |
| Registry GUIDs & Hardware Keys | `CmRegisterCallbackEx` (`MachineGuid`, `ProductId`, `BIOS`, `SystemInformation`, `EDID`, `Enum\*`) | Covered (`Registry.c`) |
| Network MAC | NDIS 6.30 LWF (`OID_802_3_CURRENT_ADDRESS`, `PERMANENT_ADDRESS`, `OID_DOT11_*`) | Covered (`NdisFilter.c`) |

## Expected Anti-Cheat Behavior (Honest Assessment)
- **EAC / BattlEye / Ricochet**: Strong coverage on storage IOCTLs (including ATA/SCSI pass-through), volume serials, registry, and SMBIOS when signed with an attestation certificate. Note: `NtQuerySystemInformation(SystemFirmwareTableInformation)` reads `ntoskrnl`'s internal cached SMBIOS buffer on UEFI systems unless patched in-kernel (avoided here per no-ntoskrnl-patching constraint).
- **Faceit / Vanguard**: Requires **Secure Boot + EV Attestation Signing** (test signing is rejected) and performs boot-time/TPM/hypervisor checks beyond a standard WDM filter.
- **GameGuard / XignCode**: Covered for standard storage, registry, and MAC surfaces.

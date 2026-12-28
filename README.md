# HwDiagCore — Windows x64 Kernel Hardware Identity Suite

A modular Windows 10 (19041+) / Windows 11 (22H2+) x64 WDM kernel-mode hardware identity driver with a native Win32 GUI (`SpooferUI.exe`) and two CLI utilities (`SpooferCtl.exe`, `SpooferVerify.exe`).

---

## Features & Architecture

- **`SpooferDrv` (`hwdiagcore.sys`)** — Boot-start WDM kernel driver (`StartType = 0`):
  - **Storage Filter** (`StorageFilter.c`): Attaches to `\Device\Harddisk*`, `\Device\HarddiskVolume*`, `\Device\CdRom*`, `\Device\ScsiPort*`, plus dynamic PnP arrival (`IoRegisterPlugPlayNotification`). Intercepts `IOCTL_STORAGE_QUERY_PROPERTY`, `IOCTL_SMART_RECEIVE_DRIVE_DATA`, `IOCTL_ATA_PASS_THROUGH[_DIRECT]` (with MDL locking for user-mode buffers), `IOCTL_SCSI_PASS_THROUGH[_DIRECT]` (VPD `0x80`/`0x83`), and `IRP_MJ_QUERY_VOLUME_INFORMATION`.
  - **SMBIOS Patcher** (`Smbios.c`): In-place Type 0/1/2/3/17 patching + checksum recalculation (`_SM_` physical scan + `mssmbios\Data\SMBiosData`).
  - **Registry Layer** (`Registry.c`): `CmRegisterCallbackEx` for `MachineGuid`, `ProductId`, `BIOS`, `SystemInformation`, `EDID`, `Enum\PCI|SCSI|IDE|STORAGE|USBSTOR`.
  - **NDIS 6.30 LWF** (`NdisFilter.c`): Rewrites `OID_802_3_*` and `OID_DOT11_*` MAC addresses while preserving vendor OUI and setting the locally-administered bit.
- **`SpooferUI.exe`** — Portable native Win32 GUI control panel (`/MT` static runtime, no external DLLs).
- **`SpooferCtl.exe`** — CLI (`install`, `uninstall`, `revert`, `enable`, `disable`, `randomize`, `seed set <hex>`, `mode <persistent|perboot|pergame>`, `status`, `dump`, `backup`, `restore`).
- **`SpooferVerify.exe`** — Read-only cross-path consistency verifier.

---

## Quick Install (from Releases) / Kurulum

1. **Download** the latest archive from **Releases** (`HwDiagCore-v1.0.0-win-x64.zip`) and extract all files into one folder.
2. **Build & Sign `hwdiagcore.sys`** (required for kernel drivers on x64 Windows):
   - See [docs/BUILD_NOTES.md](docs/BUILD_NOTES.md) to compile `hwdiagcore.sys` with **Visual Studio 2022 + WDK 10.0.26100.0** (`scripts\build.cmd`).
   - See [docs/SIGNING.md](docs/SIGNING.md) for **Test Signing** (`bcdedit /set testsigning on` with Secure Boot disabled) or **EV Attestation Signing**.
   - Place the signed `hwdiagcore.sys` next to `SpooferUI.exe`.
3. **Run `SpooferUI.exe` as Administrator**:
   - Click **Install / Start Driver**
   - Click **Randomize Seed** -> **Enable Spoof**
   - Click **Run Verify** to confirm cross-path consistency (`0` mismatches).
4. **Revert / Uninstall**:
   - Click **Revert / Remove** in `SpooferUI.exe` (or run `revert.cmd` / `SpooferCtl.exe revert` as Administrator).

---

## Building from Source

```cmd
scripts\build.cmd
```
Requires Visual Studio 2022 (Desktop C++) and Windows SDK / WDK `10.0.26100.0`. Outputs are placed in `build\x64\Release\`.

## Documentation
- [docs/BUILD_NOTES.md](docs/BUILD_NOTES.md) — Exact host-side build & deployment steps
- [docs/SIGNING.md](docs/SIGNING.md) — Test signing vs EV attestation & Secure Boot tradeoffs
- [docs/COVERAGE.md](docs/COVERAGE.md) — Identity surface matrix & anti-cheat notes
- [docs/DECISIONS.md](docs/DECISIONS.md) — Architectural & implementation decisions
- [docs/checklist.md](docs/checklist.md) — Host-side verification checklist

# Driver Signing & Secure Boot Notes

## 1. Test Signing (Development / Local Testing)
1. Disable **Secure Boot** in UEFI/BIOS (Windows blocks `bcdedit /set testsigning on` while Secure Boot is enabled).
2. Run as Administrator and reboot:
   ```cmd
   bcdedit /set testsigning on
   ```
3. Sign `hwdiagcore.sys` with a local test certificate (`signtool` / WDK test signing).

## 2. Production / Sharing (EV + Microsoft Attestation)
- Windows 10/11 x64 with Secure Boot enabled requires kernel drivers (`StartType = 0` boot-start) to be signed via **Microsoft Hardware Dev Center (Attestation Signing)** using an **EV Code Signing Certificate**.
- Without attestation signing, `hwdiagcore.sys` will not load on machines with Secure Boot enabled (`ERROR_INVALID_IMAGE_HASH` / `0xC0000428`).

## 3. Anti-Cheat Secure Boot Reality
- Kernel anti-cheats that enforce **Secure Boot + HVCI** (such as Riot Vanguard and Faceit AC) will **not** allow `testsigning on`. Test-signed drivers only work for local testing or environments that permit test signing.

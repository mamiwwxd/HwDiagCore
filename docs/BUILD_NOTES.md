# Build Notes

## Prerequisites (Host Machine)
1. **Visual Studio 2022** (with **Desktop development with C++** workload and `v143` toolset).
2. **Windows SDK 10.0.26100.0** and **WDK 10.0.26100.0** (matching `WindowsTargetPlatformVersion` in all `.vcxproj` files).

## Exact Build Steps
1. Open a terminal in the repository root (`c:\Users\R4pe\Desktop\spoofer`).
2. Run:
   ```cmd
   scripts\build.cmd
   ```
   This locates MSBuild via `vswhere.exe`, initializes the `amd64` build environment via `VsDevCmd.bat`, and builds `Spoofer.sln` in `Release|x64` with `/W4` (`/WX` enabled in projects).
3. Outputs are placed in `build\x64\Release\`:
   - `hwdiagcore.sys`
   - `SpooferCtl.exe`
   - `SpooferVerify.exe`

## Test-Signing & Loading (Host Machine Only)
1. Enable test signing (requires reboot and Secure Boot disabled for test-signed drivers):
   ```cmd
   bcdedit /set testsigning on
   ```
2. Sign `hwdiagcore.sys` with a test certificate (or use WDK's test signing configuration).
3. Run as Administrator:
   ```cmd
   scripts\install.cmd
   ```
4. Verify status:
   ```cmd
   build\x64\Release\SpooferCtl.exe status
   ```
5. To remove completely:
   ```cmd
   scripts\revert.cmd
   ```

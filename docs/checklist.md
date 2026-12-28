# Host-Side Verification Checklist

- [ ] Install Visual Studio 2022 (C++ Desktop) + Windows SDK/WDK `10.0.26100.0`
- [ ] Run `scripts\build.cmd` and confirm `Release|x64` builds with 0 errors and 0 warnings
- [ ] Sign `build\x64\Release\hwdiagcore.sys` (test cert with `testsigning on`, or EV attestation cert)
- [ ] Run `SpooferUI.exe` as Administrator -> click **Install / Start Driver**
- [ ] Click **Randomize Seed** -> **Enable Spoof** -> **Refresh Status** (confirm `Enabled: yes`)
- [ ] Click **Run Verify** (`SpooferVerify.exe`) and confirm 0 cross-path mismatches
- [ ] Verify `SpooferCtl.exe dump` outputs consistent JSON values
- [ ] Click **Revert / Remove** (`revert.cmd`) and confirm clean unload without BSOD

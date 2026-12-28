# HwDiagCore — Windows x64 Donanım Kimliği Aracı (Spoofer)

Windows 10 (19041+) ve Windows 11 (22H2+) x64 sistemler için WDM çekirdek sürücüsü (`hwdiagcore.sys`), kolay kullanımlı arayüz (`SpooferUI.exe`) ve doğrulama araçları (`SpooferCtl.exe`, `SpooferVerify.exe`).

---

## Türkçe Kurulum ve Kullanım Rehberi (Adım Adım)

> **Önemli Not:** Bu projeyi çalıştırmak için yönetici (Administrator) yetkisi ve imzalı `hwdiagcore.sys` sürücüsü gerekir.

### 1. İndirme
1. Sağ taraftaki **[Releases](https://github.com/mamiwwxd/HwDiagCore/releases)** bölümüne tıkla.
2. En son sürümden **`HwDiagCore-v1.1.0-win-x64.zip`** dosyasını indir.
3. Zip içindeki tüm dosyaları **tek bir klasöre** çıkar (`SpooferUI.exe`, `SpooferCtl.exe`, `SpooferVerify.exe`, `hwdiagcore.inf`, `install.cmd`, `revert.cmd`).

### 2. Tek Tıkla Otomatik Kurulum (`setup.ps1`)
Artık Visual Studio veya WDK kurulu olmasa bile **`setup.ps1`** her şeyi otomatik halleder:
1. **`setup.ps1`** dosyasına sağ tıkla → **PowerShell ile çalıştır** (veya CMD'den `powershell -ExecutionPolicy Bypass -File setup.ps1`).
2. Script otomatik yönetici izni ister ve sırasıyla şunları yapar:
   - `hwdiagcore.sys` yoksa `winget` ile **Visual Studio 2022 Build Tools + Windows 11 SDK + WDK 10.0.26100** kurar,
   - Kaynak koddan `hwdiagcore.sys` dosyasını derler ve test sertifikasıyla imzalar,
   - Sürücüyü kurar/başlatır, yeni 128-bit seed üretir, spoofing'i açar, EAC önbelleğini temizler, `SpooferVerify` ile doğrular ve **`SpooferUI.exe`** arayüzünü açar.

> **Not:** Test imzalı sürücünün Windows tarafından yüklenebilmesi için BIOS'tan **Secure Boot** kapalı olmalı ve yönetici CMD'de bir kez `bcdedit /set testsigning on` çalıştırılıp bilgisayar yeniden başlatılmalıdır. (Secure Boot açık sistemler ve gerçek EAC için EV + Microsoft Attestation imzası gerekir, bkz. [docs/SIGNING.md](docs/SIGNING.md).)

### 3. Manuel Çalıştırma (`SpooferUI.exe`)
İmzalı `hwdiagcore.sys` zaten `SpooferUI.exe` yanındaysa:
1. **`SpooferUI.exe`** dosyasına sağ tıkla → **Yönetici olarak çalıştır**.
2. **`One-Click: Setup & Spoof (Auto)`** butonuna bas.
3. Log ekranında **`Cross-path mismatches detected: 0`** yazdığını gör.

### 4. Kaldırma / Eski Haline Döndürme
- **`SpooferUI.exe`** üzerinden **`Revert / Remove Driver`** butonuna bas (veya yönetici CMD'de `revert.cmd` çalıştır).
- Test modunu açtıysan kapatmak için yönetici CMD'de `bcdedit /set testsigning off` yazıp bilgisayarı yeniden başlat.

---

## Neleri Değiştirir?
- **Disk & Bölüm (Volume):** Fiziksel disk seri numaraları (`STORAGE_QUERY_PROPERTY`, `SMART`, `ATA/SCSI PASS_THROUGH`) ve disk bölümü serialleri (`C:\` vb.).
- **Anakart / BIOS / RAM (SMBIOS):** Type 0/1/2/3/17 UUID ve seri numaraları.
- **Kayıt Defteri (Registry):** `MachineGuid`, `ProductId`, `ComputerName`, `Hostname`, `BIOS`, `EDID` (monitör), `Enum\PCI|SCSI|IDE|STORAGE|USBSTOR`.
- **Ağ (MAC):** NDIS 6.30 filtresi ile Ethernet / Wi-Fi MAC adresleri.
- **TPM 2.0 EK & GPU UUID:** BitLocker/Windows Hello'yu bozmadan salt-okunur TPM EK maskeleme ve GPU UUID maskeleme.

---

## English Quick Start

1. Download `HwDiagCore-v1.1.0-win-x64.zip` from **[Releases](https://github.com/mamiwwxd/HwDiagCore/releases)** and extract all files into one folder.
2. Build & sign `hwdiagcore.sys` with **Visual Studio 2022 + WDK 10.0.26100.0** (`scripts\build.cmd`, see [docs/SIGNING.md](docs/SIGNING.md)) and place it next to `SpooferUI.exe`.
3. Run `SpooferUI.exe` as **Administrator** and click **`One-Click: Setup & Spoof (Auto)`**.
4. To uninstall completely, click **`Revert / Remove Driver`**.

## Dokümantasyon / Documentation
- [docs/BUILD_NOTES.md](docs/BUILD_NOTES.md) — Derleme ve kurulum adımları
- [docs/SIGNING.md](docs/SIGNING.md) — Test signing vs EV attestation ve Secure Boot notları
- [docs/COVERAGE.md](docs/COVERAGE.md) — Kapsam matrisi ve anti-cheat notları
- [docs/DECISIONS.md](docs/DECISIONS.md) — Mimari kararlar
- [docs/checklist.md](docs/checklist.md) — Test kontrol listesi

# HwDiagCore — Windows x64 Donanım Kimliği Aracı (Spoofer)

Windows 10 (19041+) ve Windows 11 (22H2+) x64 sistemler için WDM çekirdek sürücüsü (`hwdiagcore.sys`), kolay kullanımlı arayüz (`SpooferUI.exe`) ve doğrulama araçları (`SpooferCtl.exe`, `SpooferVerify.exe`).

---

## Türkçe Kurulum ve Kullanım Rehberi (Adım Adım)

> **Önemli Not:** Bu projeyi çalıştırmak için yönetici (Administrator) yetkisi ve imzalı `hwdiagcore.sys` sürücüsü gerekir.

### 1. İndirme
1. Sağ taraftaki **[Releases](https://github.com/mamiwwxd/HwDiagCore/releases)** bölümüne tıkla.
2. En son sürümden **`HwDiagCore-v1.1.0-win-x64.zip`** dosyasını indir.
3. Zip içindeki tüm dosyaları **tek bir klasöre** çıkar (`SpooferUI.exe`, `SpooferCtl.exe`, `SpooferVerify.exe`, `hwdiagcore.inf`, `install.cmd`, `revert.cmd`).

### 2. Sürücüyü (`hwdiagcore.sys`) Hazırlama
Release paketinin içinde güvenlik/WDK gereksinimi nedeniyle hazır `hwdiagcore.sys` bulunmaz. Sürücüyü eklemek için:
1. **Visual Studio 2022** (C++ Desktop paketi) ve **WDK 10.0.26100.0** kurulu bir bilgisayarda `scripts\build.cmd` dosyasını çalıştır.
2. Oluşan `build\x64\Release\hwdiagcore.sys` dosyasını imzala:
   - **Kendi testin için:** BIOS'tan **Secure Boot**'u kapat → Yönetici CMD'de `bcdedit /set testsigning on` yaz → Bilgisayarı yeniden başlat → `hwdiagcore.sys`'i test sertifikasıyla imzala (detaylar: [docs/SIGNING.md](docs/SIGNING.md)).
   - **Secure Boot açık sistemler / EAC için:** EV Sertifika + Microsoft Attestation imzası gerekir.
3. İmzalı **`hwdiagcore.sys`** dosyasını **`SpooferUI.exe` ile aynı klasöre** koy.

### 3. Çalıştırma (Tek Tıkla PowerShell veya Arayüz)
- **Yöntem A — PowerShell ile Otomatik Kurulum (`setup.ps1`):**
  - `setup.ps1` dosyasına sağ tıkla → **PowerShell ile çalıştır** (veya CMD'den `powershell -ExecutionPolicy Bypass -File setup.ps1`).
  - Otomatik yönetici izni ister; gerekiyorsa sürücüyü derler, servisi kurar/başlatır, seed yeniler, spoof'u açar, EAC önbelleğini temizler, `SpooferVerify` çalıştırır ve `SpooferUI.exe`'yi açar.
- **Yöntem B — Doğrudan Arayüz (`SpooferUI.exe`):**
  1. **`SpooferUI.exe`** dosyasına sağ tıkla → **Yönetici olarak çalıştır**.
  2. Açılan pencerede **`One-Click: Setup & Spoof (Auto)`** butonuna bas.
  3. Alt kısımdaki log kutusunda **`Cross-path mismatches detected: 0`** yazdığını gör.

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

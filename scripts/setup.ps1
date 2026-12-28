<#
.SYNOPSIS
    HwDiagCore / Robrun Spoofer - One-Click Setup & Launch Script
.DESCRIPTION
    Auto-elevates to Administrator, builds hwdiagcore.sys if VS2022+WDK is present
    and the driver binary is missing, installs/starts the kernel service,
    randomizes the seed, enables spoofing, cleans EAC caches, runs SpooferVerify,
    and opens SpooferUI.exe.
#>

$ErrorActionPreference = "Stop"

# 1. Self-elevate to Administrator
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "[*] Yonetici izni isteniyor..." -ForegroundColor Cyan
    Start-Process -FilePath "powershell.exe" -Verb RunAs -ArgumentList @(
        "-NoProfile",
        "-ExecutionPolicy", "Bypass",
        "-File", "`"$PSCommandPath`""
    )
    exit 0
}

$ScriptDir = Split-Path -Parent $PSCommandPath
Set-Location $ScriptDir

# Locate binaries (either next to setup.ps1 in Release zip, or in ..\build\x64\Release)
$BinDir = $ScriptDir
if (-not (Test-Path (Join-Path $BinDir "SpooferUI.exe"))) {
    $Candidate = Join-Path (Split-Path -Parent $ScriptDir) "build\x64\Release"
    if (Test-Path (Join-Path $Candidate "SpooferUI.exe")) {
        $BinDir = $Candidate
    }
}

$CtlExe    = Join-Path $BinDir "SpooferCtl.exe"
$VerifyExe = Join-Path $BinDir "SpooferVerify.exe"
$UiExe     = Join-Path $BinDir "SpooferUI.exe"
$SysFile   = Join-Path $BinDir "hwdiagcore.sys"

Write-Host "==========================================" -ForegroundColor DarkCyan
Write-Host "  HwDiagCore / Robrun Spoofer - Setup" -ForegroundColor Cyan
Write-Host "==========================================" -ForegroundColor DarkCyan

if (-not (Test-Path $CtlExe) -or -not (Test-Path $UiExe)) {
    Write-Host "[HATA] SpooferCtl.exe veya SpooferUI.exe bulunamadi: $BinDir" -ForegroundColor Red
    Read-Host "Cikmak icin Enter'a bas"
    exit 1
}

# 2. Check / build hwdiagcore.sys if missing
if (-not (Test-Path $SysFile)) {
    Write-Host "[!] hwdiagcore.sys bulunamadi. Kaynak koddan derleme kontrol ediliyor..." -ForegroundColor Yellow
    $BuildCmd = Join-Path $ScriptDir "build.cmd"
    if (Test-Path $BuildCmd) {
        & cmd.exe /c "`"$BuildCmd`""
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path $SysFile)) {
            Write-Host ""
            Write-Host "[HATA] hwdiagcore.sys derlenemedi." -ForegroundColor Red
            Write-Host "       Visual Studio 2022 (C++ Desktop) + WDK 10.0.26100.0 kurulu olmali" -ForegroundColor Yellow
            Write-Host "       veya imzali hwdiagcore.sys dosyasini su klasore koymalisin:" -ForegroundColor Yellow
            Write-Host "       $BinDir" -ForegroundColor White
            Read-Host "Cikmak icin Enter'a bas"
            exit 1
        }
    } else {
        Write-Host "[HATA] hwdiagcore.sys eksik ve build.cmd bulunamadi." -ForegroundColor Red
        Write-Host "       Imzali hwdiagcore.sys dosyasini $BinDir klasorune koy." -ForegroundColor Yellow
        Read-Host "Cikmak icin Enter'a bas"
        exit 1
    }
}

# 3. Install & start kernel driver
Write-Host "[1/5] Kernel surucu kuruluyor ve baslatiliyor..." -ForegroundColor Cyan
& $CtlExe install
if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "[HATA] Surucu baslatilamadi." -ForegroundColor Red
    Write-Host "       Test imzali surucu kullaniyorsan Secure Boot'u kapatip:" -ForegroundColor Yellow
    Write-Host "       bcdedit /set testsigning on   (sonra bilgisayari yeniden baslat)" -ForegroundColor White
    Read-Host "Cikmak icin Enter'a bas"
    exit 1
}

# 4. Randomize seed, enable spoofing, clean EAC traces, verify
Write-Host "[2/5] Yeni 128-bit seed uretiliyor..." -ForegroundColor Cyan
& $CtlExe randomize

Write-Host "[3/5] Spoofing aktif ediliyor..." -ForegroundColor Cyan
& $CtlExe enable

Write-Host "[4/5] EAC / Epic onbellek izleri temizleniyor..." -ForegroundColor Cyan
& $CtlExe clean

if (Test-Path $VerifyExe) {
    Write-Host "[5/5] Capraz donanim dogrulamasi (SpooferVerify) calistiriliyor..." -ForegroundColor Cyan
    & $VerifyExe
}

Write-Host ""
Write-Host "[OK] Kurulum tamamlandi! SpooferUI.exe aciliyor..." -ForegroundColor Green
Start-Process -FilePath $UiExe -WorkingDirectory $BinDir

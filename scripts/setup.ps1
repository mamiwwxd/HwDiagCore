<#
.SYNOPSIS
    HwDiagCore / Robrun Spoofer - One-Click Full Setup & Launch Script
.DESCRIPTION
    Auto-elevates to Administrator. If hwdiagcore.sys is missing, automatically
    installs Visual Studio 2022 Build Tools + Windows 11 SDK + WDK 10.0.26100 via winget,
    downloads/uses repo source to compile hwdiagcore.sys, test-signs it if unsigned,
    installs and starts the driver, randomizes seed, enables spoofing, cleans EAC traces,
    runs SpooferVerify, and launches SpooferUI.exe.
#>

$ErrorActionPreference = "Continue"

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
Write-Host "  HwDiagCore / Robrun Spoofer - Full Setup" -ForegroundColor Cyan
Write-Host "==========================================" -ForegroundColor DarkCyan

if (-not (Test-Path $CtlExe) -or -not (Test-Path $UiExe)) {
    Write-Host "[HATA] SpooferCtl.exe veya SpooferUI.exe bulunamadi: $BinDir" -ForegroundColor Red
    Read-Host "Cikmak icin Enter'a bas"
    exit 1
}

# 2. Build hwdiagcore.sys if missing (auto-installing VS2022 + WDK 10.0.26100 if needed)
if (-not (Test-Path $SysFile)) {
    $VsWhere  = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $WdkKmDir = "${env:ProgramFiles(x86)}\Windows Kits\10\Include\10.0.26100.0\km"

    $NeedInstall = (-not (Test-Path $VsWhere)) -or (-not (Test-Path $WdkKmDir))
    if ($NeedInstall -and -not (Get-Command winget -ErrorAction SilentlyContinue)) {
        Write-Host "[HATA] winget bulunamadi. Visual Studio 2022 + WDK 10.0.26100.0 elle kurulmalidir." -ForegroundColor Red
        Read-Host "Cikmak icin Enter'a bas"
        exit 1
    }

    if (-not (Test-Path $VsWhere)) {
        Write-Progress -Activity "HwDiagCore Kurulum" -Status "Visual Studio 2022 Build Tools + Windows 11 SDK indiriliyor ve kuruluyor..." -PercentComplete 15
        Write-Host "[*] Visual Studio 2022 Build Tools + Windows 11 SDK 26100 kuruluyor (~2-3 GB, ilerleme penceresi acilacak)..." -ForegroundColor Yellow
        & winget install --id Microsoft.VisualStudio.2022.BuildTools --exact --accept-package-agreements --accept-source-agreements --override "--wait --passive --norestart --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --add Microsoft.VisualStudio.Component.Windows11SDK.26100"
        if (-not (Test-Path $VsWhere)) {
            Write-Host "[HATA] Visual Studio BuildTools kurulumu tamamlanamadi (vswhere.exe yok)." -ForegroundColor Red
            Read-Host "Cikmak icin Enter'a bas"
            exit 1
        }
    }

    if (-not (Test-Path $WdkKmDir)) {
        Write-Progress -Activity "HwDiagCore Kurulum" -Status "WDK 10.0.26100 indiriliyor ve kuruluyor..." -PercentComplete 35
        Write-Host "[*] WDK 10.0.26100 kuruluyor (ilerleme penceresi acilacak)..." -ForegroundColor Yellow
        & winget install --id Microsoft.WindowsWDK.10.0.26100 --exact --accept-package-agreements --accept-source-agreements
        if (-not (Test-Path $WdkKmDir)) {
            Write-Host "[HATA] WDK 10.0.26100 kurulumu tamamlanamadi." -ForegroundColor Red
            Read-Host "Cikmak icin Enter'a bas"
            exit 1
        }
    }

    # Locate solution root or download source from GitHub if running from standalone Release folder
    $RepoRoot = Split-Path -Parent $ScriptDir
    $BuildCmd = Join-Path $ScriptDir "build.cmd"
    $TempRepo = Join-Path $env:TEMP "HwDiagCoreSrc"

    if (-not (Test-Path (Join-Path $RepoRoot "Spoofer.sln"))) {
        Write-Host "[*] Kaynak kod GitHub'dan indiriliyor..." -ForegroundColor Cyan
        Remove-Item -Recurse -Force $TempRepo -ErrorAction SilentlyContinue
        $ZipSrc = Join-Path $env:TEMP "HwDiagCore-main.zip"
        try {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            Invoke-WebRequest -Uri "https://github.com/mamiwwxd/HwDiagCore/archive/refs/heads/main.zip" -OutFile $ZipSrc -UseBasicParsing
            Expand-Archive -Path $ZipSrc -DestinationPath $TempRepo -Force
        } catch {
            Write-Host "[HATA] GitHub'dan kaynak kod indirilemedi: $_" -ForegroundColor Red
            Read-Host "Cikmak icin Enter'a bas"
            exit 1
        }
        $RepoRoot = Join-Path $TempRepo "HwDiagCore-main"
        $BuildCmd = Join-Path $RepoRoot "scripts\build.cmd"
    }

    Write-Progress -Activity "HwDiagCore Kurulum" -Status "hwdiagcore.sys derleniyor..." -PercentComplete 55
    Write-Host "[*] hwdiagcore.sys derleniyor..." -ForegroundColor Cyan
    $proc = Start-Process -FilePath "cmd.exe" -ArgumentList "/c", "`"$BuildCmd`"" -Wait -NoNewWindow -PassThru
    $BuiltSys = Join-Path $RepoRoot "build\x64\Release\hwdiagcore.sys"
    if ($proc.ExitCode -ne 0 -or -not (Test-Path $BuiltSys)) {
        Write-Host "[HATA] hwdiagcore.sys derlemesi basarisiz oldu (kod: $($proc.ExitCode))." -ForegroundColor Red
        Read-Host "Cikmak icin Enter'a bas"
        exit 1
    }

    if ($BuiltSys -ne $SysFile) {
        Copy-Item -Force $BuiltSys $SysFile
    }
}

# 3. Test-sign hwdiagcore.sys if not signed
$sig = Get-AuthenticodeSignature -FilePath $SysFile
if ($sig.Status -eq "NotSigned") {
    Write-Host "[*] hwdiagcore.sys test sertifikasi ile imzalaniyor..." -ForegroundColor Cyan
    $cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq "CN=HwDiagCoreTest" } | Select-Object -First 1
    if (-not $cert) {
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject "CN=HwDiagCoreTest" -CertStoreLocation "Cert:\LocalMachine\My"
        $storeRoot = New-Object System.Security.Cryptography.X509Certificates.X509Store("Root", "LocalMachine")
        $storeRoot.Open("ReadWrite"); $storeRoot.Add($cert); $storeRoot.Close()
        $storePub = New-Object System.Security.Cryptography.X509Certificates.X509Store("TrustedPublisher", "LocalMachine")
        $storePub.Open("ReadWrite"); $storePub.Add($cert); $storePub.Close()
    }
    $SignTool = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe"
    if (Test-Path $SignTool) {
        & $SignTool sign /fd SHA256 /s My /n "HwDiagCoreTest" $SysFile
    } else {
        Set-AuthenticodeSignature -FilePath $SysFile -Certificate $cert | Out-Null
    }
}

# 4. Install & start kernel driver
Write-Progress -Activity "HwDiagCore Kurulum" -Status "Kernel surucu kuruluyor..." -PercentComplete 75
Write-Host "[1/5] Kernel surucu kuruluyor ve baslatiliyor..." -ForegroundColor Cyan
& $CtlExe install
if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "[HATA] Surucu baslatilamadi." -ForegroundColor Red
    Write-Host "       Test imzali surucu icin Secure Boot kapali olmali ve su komut calistirilip yeniden baslatilmalidir:" -ForegroundColor Yellow
    Write-Host "       bcdedit /set testsigning on" -ForegroundColor White
    Read-Host "Cikmak icin Enter'a bas"
    exit 1
}

# 5. Randomize seed, enable spoofing, clean EAC traces, verify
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

Write-Progress -Activity "HwDiagCore Kurulum" -Status "Tamamlandi!" -PercentComplete 100 -Completed
Write-Host ""
Write-Host "[OK] Kurulum tamamlandi! SpooferUI.exe aciliyor..." -ForegroundColor Green
Start-Process -FilePath $UiExe -WorkingDirectory $BinDir

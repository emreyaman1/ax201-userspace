# Step 1: temporarily give the AX201 to the axprobe driver, read its
# identification registers, then restore Intel's driver. Run build.ps1 first.
# With -Boot (step 2) it loads Intel's firmware into the chip instead.
# Messages are Turkish (ASCII, so Windows PowerShell 5.1 prints them right).
param([switch]$Boot, [switch]$Serve, [switch]$Awdl)
$ErrorActionPreference = 'Stop'
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    ).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Start-Process powershell.exe -Verb RunAs -ArgumentList `
        "-NoProfile -NoExit -ExecutionPolicy Bypass -File `"$PSCommandPath`" $(if ($Boot) { '-Boot' }) $(if ($Serve) { '-Serve' }) $(if ($Awdl) { '-Awdl' })"
    return
}

$hardware = 'PCI\VEN_8086&DEV_43F0'
$subject = 'CN=axprobe local test'
$out = Join-Path $env:USERPROFILE 'axprobe-build'
$signed = Join-Path $out 'signed'
$kit = "${env:ProgramFiles(x86)}\Windows Kits\10"
$signtool = "$kit\bin\10.0.26100.0\x64\signtool.exe"
$inf2cat = "$kit\bin\10.0.26100.0\x86\Inf2Cat.exe"
$devcon = "$kit\Tools\10.0.26100.0\x64\devcon.exe"

foreach ($f in "$out\package\axprobe.dll", "$out\axread.exe", $signtool, $inf2cat, $devcon) {
    if (-not (Test-Path $f)) { throw "Eksik dosya: $f (once build.ps1 calistirin)" }
}
$card = Get-PnpDevice -PresentOnly |
    Where-Object { $_.InstanceId -like "$hardware*" } | Select-Object -First 1
if (-not $card) { throw 'Intel AX201 karti bulunamadi.' }

$log = "$PSScriptRoot\sonuc.txt"
$firmware = "$PSScriptRoot\firmware\iwlwifi-QuZ-a0-hr-b0-77.ucode"
if ($Boot) {
    $log = if ($Awdl) { "$PSScriptRoot\sonuc-awdl.txt" } elseif ($Serve) { "$PSScriptRoot\sonuc-hat.txt" } else { "$PSScriptRoot\sonuc-yukleme.txt" }
    $awdld = Join-Path $env:USERPROFILE 'awdl-build\winawdl\build\awdl\awdld.exe'
    if ($Awdl -and -not (Test-Path $awdld)) { throw "awdld yok: $awdld" }
    $expected = '8F1B9BB98739A402D8414B7855B2C42256550EDE329D06947D0F431F538DDE77'
    if (-not (Test-Path "$out\fwboot.exe")) { throw 'Eksik: fwboot.exe (once build.ps1)' }
    if (-not (Test-Path $firmware)) { throw 'Firmware yok (once fetch-firmware.ps1)' }
    if ((Get-FileHash $firmware -Algorithm SHA256).Hash -ne $expected) {
        throw "Firmware dosyasi beklenen dosya degil: $firmware"
    }
}

Write-Host 'Bu deneme sunlari yapar:'
Write-Host ' 1. Gecici bir sertifika olusturup bilgisayarin guvenilen listesine ekler.'
Write-Host ' 2. Wi-Fi kartini deneme surucusune verir (Wi-Fi yaklasik 1 dakika KAPANIR).'
if ($Boot -and $Awdl) {
    Write-Host ' 3. Intel firmware dosyasini karta yukler ve karti 6. kanalda hat uzerinden'
    Write-Host '    hazir AWDL programina (awdld, winawdl projesinden) sunar. Program'
    Write-Host '    iPhone ile AWDL eslesmesini dener; sanal ag karti ACILMAZ, hicbir sey'
    Write-Host '    kurulmaz. Yaklasik 60 sn. Cihaz adresleri kayitta gizlenir.'
    Write-Host '    IPUCU: iPhone''da bir fotograf secip Paylas > AirDrop ekranini acin ve'
    Write-Host '    deneme bitene kadar acik tutun.'
} elseif ($Boot -and $Serve) {
    Write-Host ' 3. Intel firmware dosyasini karta yukler ve karti 6. kanalda bir "hat"'
    Write-Host '    uzerinden sunar. Kucuk bir test programi hattan gelen paketleri sayar,'
    Write-Host '    hat uzerinden 20 standart "ag arama" paketi gonderir. Yaklasik 45 sn.'
    Write-Host '    IPUCU: Simdi iPhone''da bir fotograf secip Paylas > AirDrop ekranini'
    Write-Host '    acin ve deneme bitene kadar acik tutun (telefon bilgisayarin yaninda).'
} elseif ($Boot) {
    Write-Host ' 3. Intel firmware dosyasini karta yukler, "calisiyorum" cevabini bekler'
    Write-Host '    ve komutlar gonderir. Bunu uc farkli ayarla uc kez tekrarlar; toplam 60'
    Write-Host '    standart "ag arama" paketi GONDERIR ve gelen cevaplarin kacinin tekrar'
    Write-Host '    oldugunu sayar ("aldim" onayi olcumu). Wi-Fi yaklasik 1,5 dakika kapanir.'
    Write-Host '    Kart bu sirada bilgisayarin bellegine yazar. Hata olursa mavi ekran ya da'
    Write-Host '    donma olabilir; o durumda yeniden baslatip restore.ps1 calistirin.'
} else {
    Write-Host ' 3. Karttan 4 kimlik degeri okur. Karta hicbir sey yazmaz.'
}
Write-Host ' 4. Surucuyu ve sertifikayi silip Wi-Fi karti Intel surucusune geri verir.'
Write-Host 'Calisirken pencereyi KAPATMAYIN. Acik islerinizi kaydedin.'
if ((Read-Host 'Devam edilsin mi? (E/H)') -notin 'E', 'e') { return }

Start-Transcript -Path $log -Force | Out-Null
try {
    $before = (Get-PnpDeviceProperty -InstanceId $card.InstanceId `
        -KeyName DEVPKEY_Device_DriverInfPath).Data
    Write-Host "Kart: $($card.InstanceId)"
    Write-Host "Mevcut surucu dosyasi: $before"

    if (Test-Path $signed) { Remove-Item $signed -Recurse -Force }
    New-Item -ItemType Directory -Force $signed | Out-Null
    Copy-Item "$out\package\*" $signed

    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject `
        -CertStoreLocation Cert:\LocalMachine\My -KeyExportPolicy NonExportable `
        -NotAfter (Get-Date).AddDays(1)
    Export-Certificate -Cert $cert -FilePath "$out\axprobe.cer" | Out-Null
    foreach ($store in 'Root', 'TrustedPublisher') {
        Import-Certificate -FilePath "$out\axprobe.cer" `
            -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
    }

    & $signtool sign /q /fd sha256 /sm /s My /sha1 $cert.Thumbprint "$signed\axprobe.dll"
    if ($LASTEXITCODE -ne 0) { throw 'DLL imzalanamadi.' }
    & $inf2cat "/driver:$signed" /os:10_RS4_X64 /uselocaltime
    if ($LASTEXITCODE -ne 0) { throw 'Katalog olusturulamadi.' }
    & $signtool sign /q /fd sha256 /sm /s My /sha1 $cert.Thumbprint "$signed\axprobe.cat"
    if ($LASTEXITCODE -ne 0) { throw 'Katalog imzalanamadi.' }
    # Nothing else can be signed with this certificate from here on.
    Remove-Item "Cert:\LocalMachine\My\$($cert.Thumbprint)" -DeleteKey

    $ErrorActionPreference = 'Continue'
    if ($Boot -and $Awdl) {
        # The card is served over a pipe to winawdl's AWDL daemon, with no
        # virtual adapter (-n) and device addresses hidden in its log (-r).
        $daemon = Start-Process -FilePath $awdld -PassThru -NoNewWindow `
            -ArgumentList '-c', '6', '-n', '-r', '-v' `
            -RedirectStandardOutput "$out\awdld.txt" -RedirectStandardError "$out\awdld-err.txt"
        Write-Host '--- Kart sunucusu ---'
        & "$out\fwboot.exe" $firmware --serve-install 6 60 $devcon update "$signed\axprobe.inf" `
            $hardware | Out-Host
        if (-not $daemon.WaitForExit(15000)) { $daemon.Kill() }
        Write-Host '--- AWDL programinin ciktisi ---'
        Get-Content "$out\awdld.txt", "$out\awdld-err.txt" | Select-Object -Last 120 | Out-Host
    } elseif ($Boot -and $Serve) {
        # The card is served over a pipe; a small client tests the pipe.
        $python = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python313\python.exe'
        if (-not (Test-Path $python)) { $python = (Get-Command python).Source }
        $client = Start-Process -FilePath $python -PassThru -NoNewWindow `
            -ArgumentList '-I', '-u', "`"$PSScriptRoot\test\radio_client.py`"" `
            -RedirectStandardOutput "$out\client.txt" -RedirectStandardError "$out\client-err.txt"
        Write-Host '--- Kart sunucusu ---'
        & "$out\fwboot.exe" $firmware --serve-install 6 45 $devcon update "$signed\axprobe.inf" `
            $hardware | Out-Host
        if (-not $client.WaitForExit(15000)) { $client.Kill() }
        Write-Host '--- Hat istemcisinin ciktisi ---'
        Get-Content "$out\client.txt", "$out\client-err.txt" | Out-Host
    } elseif ($Boot) {
        # fwboot takes its memory first, then installs the driver itself, so
        # Wi-Fi stays up if the memory cannot be had.
        Write-Host '--- Firmware yukleme ---'
        & "$out\fwboot.exe" $firmware --install $devcon update "$signed\axprobe.inf" `
            $hardware | Out-Host
    } else {
        Write-Host '--- Surucu kuruluyor (Wi-Fi simdi kapanacak) ---'
        & $devcon update "$signed\axprobe.inf" $hardware
        Write-Host "devcon cikis kodu: $LASTEXITCODE (0 tamam, 1 yeniden baslatma ister, 2 hata)"
        Start-Sleep -Seconds 3

        foreach ($key in 'DEVPKEY_Device_DriverInfPath', 'DEVPKEY_Device_ProblemCode',
                         'DEVPKEY_Device_ProblemStatus') {
            $value = (Get-PnpDeviceProperty -InstanceId $card.InstanceId -KeyName $key).Data
            Write-Host "$key = $value"
        }
        Write-Host '--- Karttan okuma ---'
        & "$out\axread.exe" | Out-Host
    }
}
catch {
    Write-Host "HATA: $($_.Exception.Message)"
}
finally {
    & "$PSScriptRoot\restore.ps1"
    Stop-Transcript | Out-Null
}

# Step 1: temporarily give the AX201 to the axprobe driver, read its
# identification registers, then restore Intel's driver. Run build.ps1 first.
# With -Boot (step 2) it loads Intel's firmware into the chip instead.
# Messages are Turkish (ASCII, so Windows PowerShell 5.1 prints them right).
param([switch]$Boot, [switch]$Serve, [switch]$Awdl, [switch]$AirDrop, [switch]$Send, [switch]$Station, [switch]$Hop, [switch]$Bridge, [switch]$Together, [int]$OnChannel = 0)
$ErrorActionPreference = 'Stop'
# -Station (docs\wifi-client-plan.md, stage W2/W3): the card joins the open
# network this PC is on as an ordinary Wi-Fi client, on its own, without Windows.
if ($Together) { $Bridge = $true }
if ($Station -or $Hop -or $Bridge) { $Boot = $true; $Station = $true }
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    ).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Start-Process powershell.exe -Verb RunAs -ArgumentList `
        "-NoProfile -NoExit -ExecutionPolicy Bypass -File `"$PSCommandPath`" $(if ($Boot) { '-Boot' }) $(if ($Serve) { '-Serve' }) $(if ($Awdl) { '-Awdl' }) $(if ($AirDrop) { '-AirDrop' }) $(if ($Send) { '-Send' }) $(if ($Station) { '-Station' }) $(if ($Hop) { '-Hop' }) $(if ($Bridge) { '-Bridge' }) $(if ($Together) { '-Together' }) $(if ($OnChannel -gt 0) { "-OnChannel $OnChannel" })"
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
    $log = if ($Station) { "$PSScriptRoot\sonuc-istasyon.txt" } elseif ($Send) { "$PSScriptRoot\sonuc-gonder.txt" } elseif ($AirDrop) { "$PSScriptRoot\sonuc-airdrop.txt" } elseif ($Awdl) { "$PSScriptRoot\sonuc-awdl.txt" } elseif ($Serve) { "$PSScriptRoot\sonuc-hat.txt" } else { "$PSScriptRoot\sonuc-yukleme.txt" }
    $awdld = Join-Path $env:USERPROFILE 'awdl-build\winawdl\build\awdl\awdld.exe'
    if ($Awdl -and -not (Test-Path $awdld)) { throw "awdld yok: $awdld" }
    $airdropDir = Join-Path $env:USERPROFILE 'awdl-build\winawdl\airdrop'
    $received = Join-Path $env:USERPROFILE 'AirDropAlinan'
    $python = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python313\python.exe'
    if (-not (Test-Path $python)) { $python = (Get-Command python).Source }
    if ($AirDrop -and -not (Test-Path "$airdropDir\receiver.py")) { throw "AirDrop katmani yok: $airdropDir" }
    if ($Bridge) {
        $wintun = Join-Path $env:USERPROFILE 'awdl-build\winawdl\build\awdl\wintun.dll'
        if (-not (Test-Path $wintun)) { throw "wintun.dll yok: $wintun" }
        if ($Together -and -not (Test-Path $awdld)) { throw "awdld yok: $awdld" }
        if ($Together -and -not (Test-Path "$airdropDir\receiver.py")) { throw "AirDrop katmani yok: $airdropDir" }
    }
    if ($Station) {
        # The network this PC is on now, read while Wi-Fi is still up. Only this
        # script and fwboot's command line see its name; nothing prints it.
        $netsh = netsh wlan show interfaces
        $ssid = (($netsh | Where-Object { $_ -match '^\s*SSID\s*:' } | Select-Object -First 1) -replace '^\s*SSID\s*:\s*', '').Trim()
        $channel = [int]((($netsh | Where-Object { $_ -match '^\s*(Channel|Kanal)\s*:' } | Select-Object -First 1) -replace '^\D*:\s*', '').Trim())
        $authentication = (($netsh | Where-Object { $_ -match '^\s*(Authentication|Kimlik)' } | Select-Object -First 1) -replace '^[^:]*:\s*', '').Trim()
        if (-not $ssid -or $channel -le 0) { throw 'Bilgisayar su an bir Wi-Fi aginda degil (ag adi ya da kanal okunamadi).' }
        if ($ssid -cnotmatch '^[\x20-\x7e]+$') { throw 'Ag adi ASCII disi karakter iceriyor; bu deneme yalniz ASCII adlari destekler.' }
        if ($authentication -ne 'Open') { throw "Bu deneme yalniz ACIK (sifresiz) agi destekler; simdiki ag: $authentication" }
        # -OnChannel: join the same network's access point on another channel
        # (a mesh has several), whichever one Windows happens to be on now.
        if ($OnChannel -gt 0) { $channel = $OnChannel }
    }
    if ($Send) {
        # Windows refuses to advertise while the Bluetooth radio is off; find
        # out now, with Wi-Fi still up.
        [void][Windows.Devices.Radios.Radio, Windows.System.Devices, ContentType = WindowsRuntime]
        Add-Type -AssemblyName System.Runtime.WindowsRuntime
        $asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
            $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
            $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
        $task = $asTask.MakeGenericMethod([System.Collections.Generic.IReadOnlyList[Windows.Devices.Radios.Radio]]).Invoke(
            $null, @([Windows.Devices.Radios.Radio]::GetRadiosAsync()))
        [void]$task.Wait(5000)
        $bluetooth = $task.Result | Where-Object { $_.Kind -eq 'Bluetooth' } | Select-Object -First 1
        if (-not $bluetooth -or "$($bluetooth.State)" -ne 'On') {
            throw 'Bluetooth KAPALI: Ayarlar > Bluetooth ve cihazlar > Bluetooth acin, sonra yeniden deneyin (hicbir sey degistirilmedi).'
        }
    }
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
if ($Boot -and $Station) {
    Write-Host ' 3. Karti Windows OLMADAN, kendi yazdigimiz kodla bu bilgisayarin su an bagli'
    Write-Host '    oldugu ACIK Wi-Fi agina baglamayi dener: once agin isaret cercevesini'
    Write-Host '    dinler, sonra karti istasyon olarak baslatir, kimlik dogrular, iliskilenir,'
    Write-Host '    DHCP ile adres ister, yonlendiriciyi bulur ve ona 4 ping yollar.'
    Write-Host '    Ag adi ve adresler ekrana ve kayda YAZILMAZ. Yaklasik 1,5 dakika.'
    if ($Bridge) {
        Write-Host '    Sonra bilgisayara gecici bir SANAL AG KARTI (AXDrop, WireGuard''in imzali'
        Write-Host '    Wintun surucusu) ekler, adresi, varsayilan yolu ve DNS''i ona verir:'
        Write-Host '    Windows interneti BU programin Wi-Fi baglantisindan kullanir. Ping, DNS,'
        Write-Host '    bir web sayfasi ve 8 MB indirme denenir (herkese acik siteler).'
        Write-Host '    Bittiginde sanal kart ve Wintun surucusu KALDIRILIR. Yaklasik 2 dakika.'
        if ($Together) {
            Write-Host '    BIRLESIK DENEME: AirDrop da AYNI kartta calisir. Ek olarak: ikinci bir sanal'
            Write-Host '    ag karti (awdl0) ve iki GUVENLIK DUVARI kurali eklenir; AirDrop ALICISI'
            Write-Host '    baslar: ONAY SORMAZ, gelen dosyayi otomatik kabul eder ve su klasore koyar,'
            Write-Host "    hicbirini acmaz: $received"
            Write-Host '    Kart once evde (agin kanalinda) durur ve internet calisir; sonra AirDrop'
            Write-Host '    kanalina gecer (o sirada internet DURAKLAR, kopmaz). Fotograf gelince'
            Write-Host '    ya da en gec 4 dakikada eve doner. iPhone: ekran ACIK ve kilitsiz,'
            Write-Host '    Ayarlar > Genel > AirDrop > "10 Dakika Boyunca Herkes".'
        }
    }
    if ($Hop) {
        Write-Host '    Baglandiktan sonra karti iki kez 6. kanala (AWDL kanali) gecirip geri'
        Write-Host '    getirir (gitmeden agi "uyuyorum" diye uyarir). Birinci ziyaret iPhone''u'
        Write-Host '    DUYAR DUYMAZ biter (en cok 25 sn), ikincisi 8 sn surer (bir fotograf'
        Write-Host '    aktarimi kadar). Her donusten sonra baglantinin yasayip yasamadigini'
        Write-Host '    pingle sinar. Bu sirada iPhone''da bir fotograf secip Paylas > AirDrop'
        Write-Host '    ekranini ACIK tutun. Toplam yaklasik 1 dakika; FOTOGRAF AKTARILMAZ.'
    }
    Write-Host '    Bilgisayarin gercek interneti bu sirada KAPALIDIR.'
} elseif ($Boot -and $Send) {
    Write-Host ' 3. Karti 6. kanalda hazir AWDL programina sunar, bilgisayara gecici bir'
    Write-Host '    SANAL AG KARTI (awdl0, Wintun) ve iki GUVENLIK DUVARI kurali ekler.'
    Write-Host '    Sonra BLUETOOTH ile yakindaki Apple cihazlarina "AirDrop var" sinyali'
    Write-Host '    yayar (herkese acik alicilari uyandirir; kimlik tasimaz), iPhone''u'
    Write-Host '    bulur ve kucuk bir TEST RESMI (renk gecisi, fotograf degil) gonderir.'
    Write-Host '    iPhone''da "Kabul Et" demeniz gerekir. Yaklasik 4 dakika; bitince sanal'
    Write-Host '    kart, surucu ve kurallar KALDIRILIR.'
    Write-Host '    iPhone: ekran ACIK ve kilitsiz; Ayarlar > Genel > AirDrop > "10 Dakika'
    Write-Host '    Boyunca Herkes".'
} elseif ($Boot -and $AirDrop) {
    Write-Host ' 3. Karti 6. kanalda hazir AWDL programina sunar, bilgisayara gecici bir'
    Write-Host '    SANAL AG KARTI (awdl0, WireGuard''in imzali Wintun surucusu) ekler ve iki'
    Write-Host '    GUVENLIK DUVARI kurali acar (yalnizca yerel AirDrop agindan gelen'
    Write-Host '    baglantilara). Sonra AirDrop ALICISINI baslatir: ONAY SORMAZ, gelen'
    Write-Host '    dosyalari otomatik kabul eder ve su klasore koyar, hicbirini acmaz:'
    Write-Host "    $received"
    Write-Host '    Yaklasik 4 dakika. Bitince sanal kart, surucu ve kurallar KALDIRILIR.'
    Write-Host '    iPhone: Ayarlar > Genel > AirDrop > "10 Dakika Boyunca Herkes".'
    Write-Host '    Hazir yazinca bir fotograf secip Paylas > AirDrop ile bu bilgisayari secin.'
} elseif ($Boot -and $Awdl) {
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
    if ($Boot -and $Station) {
        Write-Host '--- Istasyon denemesi ---'
        if ($Bridge) {
            $stopFile = Join-Path $out 'stop.flag'
            $bridgeMode = if ($Together) { '--together-install' } else { '--bridge-install' }
            $bridgeSeconds = if ($Together) { 420 } else { 150 }
            if ($Together) {
                $awayFile = Join-Path $out 'away.flag'
                Remove-Item $awayFile -ErrorAction SilentlyContinue
                $env:AXDROP_AWAY_FILE = $awayFile
                New-Item -ItemType Directory -Force $received | Out-Null
                & "$env:USERPROFILE\awdl-build\winawdl\scripts\airdrop-firewall.ps1" | Out-Host
                $awdlDaemon = Start-Process -FilePath $awdld -PassThru -NoNewWindow `
                    -ArgumentList '-c', '6', '-r', '-v' `
                    -RedirectStandardOutput "$out\awdld.txt" -RedirectStandardError "$out\awdld-err.txt"
            }
            Remove-Item $stopFile -ErrorAction SilentlyContinue
            $env:AXDROP_STOP_FILE = $stopFile
            $p = Start-Process -FilePath "$out\fwboot.exe" -PassThru -NoNewWindow `
                -ArgumentList "`"$firmware`"", $bridgeMode, "`"$ssid`"", $channel, $bridgeSeconds, "`"$wintun`"", `
                "`"$devcon`"", 'update', "`"$signed\axprobe.inf`"", "`"$hardware`"" `
                -RedirectStandardOutput "$out\bridge.txt" -RedirectStandardError "$out\bridge-err.txt"
            $ready = $false
            for ($i = 0; $i -lt 360; $i++) {
                if (Select-String -Path "$out\bridge.txt" -Pattern 'BRIDGE_READY' -Quiet -ErrorAction SilentlyContinue) { $ready = $true; break }
                if ($p.HasExited) { break }
                Start-Sleep -Milliseconds 500
            }
            if (-not $ready) {
                Write-Host 'Kopru hazir olmadi; programin ciktisi:'
        } elseif ($Together) {
            Write-Host '--- Evde: internet bizim baglantidan ---'
            Start-Sleep -Seconds 2
            ping.exe -n 3 -w 2500 1.1.1.1 | Out-Host
            $sw = [Diagnostics.Stopwatch]::StartNew()
            try { $r = Invoke-WebRequest -Uri 'https://example.com' -UseBasicParsing -TimeoutSec 25; Write-Host ('  HTTPS durum {0}, {1} ms' -f $r.StatusCode, $sw.ElapsedMilliseconds) }
            catch { Write-Host ('  HTTPS HATA: ' + $_.Exception.Message) }
            $receiver = Start-Process -FilePath $python -PassThru -NoNewWindow -WorkingDirectory $airdropDir `
                -ArgumentList '-u', "`"$airdropDir\receiver.py`"", '--outdir', "`"$received`"", '--name', 'AX201-Test', '--redact' `
                -RedirectStandardOutput "$out\airdrop.txt" -RedirectStandardError "$out\airdrop-err.txt"
            Start-Sleep -Seconds 4
            $before = @(Get-ChildItem $received -Recurse -File -ErrorAction SilentlyContinue).Count
            New-Item -ItemType File $awayFile -Force | Out-Null
            Write-Host ''
            Write-Host '*****************************************************'
            Write-Host '***  HAZIR: kart AirDrop kanalina gecti.           ***'
            Write-Host '***  iPhone: Foto sec > Paylas > AirDrop > AX201-Test ***'
            Write-Host '***  Fotograf gelince kendiliginden biter (en cok 4 dk) ***'
            Write-Host '*****************************************************'
            $got = $false
            $limit = (Get-Date).AddSeconds(235)
            # The receiver says when a transfer is complete. A file appearing in the
            # folder is not enough: it appears while the upload is still running,
            # and going home then cuts the transfer off (happened on 2026-12-11).
            while ((Get-Date) -lt $limit -and -not $p.HasExited) {
                if (Select-String -Path "$out\airdrop.txt", "$out\airdrop-err.txt" -Pattern 'upload \S+: stored|link stored as' -Quiet -ErrorAction SilentlyContinue) { $got = $true; break }
                Start-Sleep -Milliseconds 500
            }
            if ($got) { Start-Sleep -Seconds 3; Write-Host 'Fotograf geldi.' } else { Write-Host 'Fotograf gelmedi (sure doldu).' }
            Remove-Item $awayFile -ErrorAction SilentlyContinue
            Start-Sleep -Seconds 6
            Write-Host '--- Eve dondukten sonra: internet ---'
            ping.exe -n 3 -w 2500 1.1.1.1 | Out-Host
            $sw.Restart()
            try { $r = Invoke-WebRequest -Uri 'https://example.com' -UseBasicParsing -TimeoutSec 25; Write-Host ('  HTTPS durum {0}, {1} ms' -f $r.StatusCode, $sw.ElapsedMilliseconds) }
            catch { Write-Host ('  HTTPS HATA: ' + $_.Exception.Message) }
            $files = @(Get-ChildItem $received -Recurse -File -ErrorAction SilentlyContinue)
            Write-Host ("Alinan dosya sayisi: {0}, toplam {1} KB" -f $files.Count, [int](($files | Measure-Object Length -Sum).Sum / 1KB))
            } else {
                Write-Host '--- Windows tarafindan denemeler ---'
                Start-Sleep -Seconds 3
                Write-Host ('AXDrop karti: {0} IPv4 adresi, {1} varsayilan yol' -f @(Get-NetIPAddress -InterfaceAlias AXDrop -AddressFamily IPv4 -ErrorAction SilentlyContinue).Count, @(Get-NetRoute -InterfaceAlias AXDrop -DestinationPrefix '0.0.0.0/0' -ErrorAction SilentlyContinue).Count)
                Write-Host '- ping 1.1.1.1'
                ping.exe -n 4 -w 2500 1.1.1.1 | Out-Host
                Write-Host '- DNS: example.com'
                $names = @(Resolve-DnsName example.com -Type A -ErrorAction SilentlyContinue | Where-Object { $_.IPAddress })
                Write-Host ('  {0} adres cozuldu' -f $names.Count)
                Write-Host '- HTTPS: https://example.com'
                $sw = [Diagnostics.Stopwatch]::StartNew()
                try { $r = Invoke-WebRequest -Uri 'https://example.com' -UseBasicParsing -TimeoutSec 25; Write-Host ('  durum {0}, {1} bayt, {2} ms' -f $r.StatusCode, $r.RawContentLength, $sw.ElapsedMilliseconds) }
                catch { Write-Host ('  HATA: ' + $_.Exception.Message) }
                Write-Host '- indirme: 8 MB'
                $file = Join-Path $env:TEMP 'axdrop-speed.bin'
                $sw.Restart()
                try {
                    Invoke-WebRequest -Uri 'https://speed.cloudflare.com/__down?bytes=8000000' -OutFile $file -UseBasicParsing -TimeoutSec 90
                    $n = (Get-Item $file).Length
                    Write-Host ('  {0} KB, {1:N1} sn, {2:N2} Mbit/s' -f [int]($n / 1KB), $sw.Elapsed.TotalSeconds, ($n * 8 / 1e6 / $sw.Elapsed.TotalSeconds))
                } catch { Write-Host ('  HATA: ' + $_.Exception.Message) }
                Remove-Item $file -ErrorAction SilentlyContinue
            }
            New-Item -ItemType File $stopFile -Force | Out-Null
            if (-not $p.WaitForExit(60000)) { $p.Kill() }
            Remove-Item Env:AXDROP_STOP_FILE -ErrorAction SilentlyContinue
            if ($Together) {
                Remove-Item Env:AXDROP_AWAY_FILE -ErrorAction SilentlyContinue
                if ($receiver -and -not $receiver.WaitForExit(3000)) { $receiver.Kill() }
                if ($awdlDaemon -and -not $awdlDaemon.WaitForExit(15000)) { $awdlDaemon.Kill() }
                Write-Host '--- AirDrop alicisinin ciktisi (son satirlar) ---'
                Get-Content "$out\airdrop.txt", "$out\airdrop-err.txt" -ErrorAction SilentlyContinue | Select-Object -Last 40 | Out-Host
                Write-Host '--- AWDL programinin ciktisi (son satirlar) ---'
                Get-Content "$out\awdld.txt", "$out\awdld-err.txt" -ErrorAction SilentlyContinue | Select-Object -Last 30 | Out-Host
            }
            Write-Host '--- Kopru programinin ciktisi (son satirlar) ---'
            Get-Content "$out\bridge.txt", "$out\bridge-err.txt" | Select-Object -Last 40 | Out-Host
        } else {
        $mode = if ($Hop) { '--station-hop-install' } else { '--station-install' }
        & "$out\fwboot.exe" $firmware $mode $ssid $channel $devcon update "$signed\axprobe.inf" `
            $hardware | Out-Host
        }
    } elseif ($Boot -and $AirDrop) {
        # AWDL daemon with its virtual adapter, plus winawdl's AirDrop receiver.
        New-Item -ItemType Directory -Force $received | Out-Null
        & "$env:USERPROFILE\awdl-build\winawdl\scripts\airdrop-firewall.ps1" | Out-Host
        $daemon = Start-Process -FilePath $awdld -PassThru -NoNewWindow `
            -ArgumentList '-c', '6', '-r', '-v' `
            -RedirectStandardOutput "$out\awdld.txt" -RedirectStandardError "$out\awdld-err.txt"
        # Not in isolated mode (-I): the receiver imports modules that sit
        # beside it.
        if ($Send) {
            # Sender: after the AWDL daemon has had time to join, look for the
            # iPhone (Bluetooth wake-up included) and send a generated picture.
            $picture = Join-Path $out 'ax201-test.png'
            & $python "$PSScriptRoot\test\make_png.py" $picture | Out-Host
            $receiver = Start-Process -FilePath 'powershell.exe' -PassThru -NoNewWindow `
                -ArgumentList '-NoProfile', '-Command', "Start-Sleep 30; Set-Location `"$airdropDir`"; & `"$python`" -u sender.py `"$picture`" --name AX201-Test --search 150" `
                -RedirectStandardOutput "$out\airdrop.txt" -RedirectStandardError "$out\airdrop-err.txt"
        } else {
            $receiver = Start-Process -FilePath $python -PassThru -NoNewWindow -WorkingDirectory $airdropDir `
                -ArgumentList '-u', "`"$airdropDir\receiver.py`"", '--outdir', "`"$received`"", '--name', 'AX201-Test', '--redact' `
                -RedirectStandardOutput "$out\airdrop.txt" -RedirectStandardError "$out\airdrop-err.txt"
        }
        Write-Host '--- Kart sunucusu (hazir yazinca iPhone ile gonderin) ---'
        & "$out\fwboot.exe" $firmware --serve-install 6 240 $devcon update "$signed\axprobe.inf" `
            $hardware | Out-Host
        if (-not $receiver.WaitForExit(3000)) { $receiver.Kill() }
        if (-not $daemon.WaitForExit(15000)) { $daemon.Kill() }
        Write-Host '--- AirDrop alicisinin ciktisi (son satirlar) ---'
        Get-Content "$out\airdrop.txt", "$out\airdrop-err.txt" | Select-Object -Last 60 | Out-Host
        Write-Host '--- AWDL programinin ciktisi (son satirlar) ---'
        Get-Content "$out\awdld.txt", "$out\awdld-err.txt" | Select-Object -Last 25 | Out-Host
        $files = @(Get-ChildItem $received -Recurse -File -ErrorAction SilentlyContinue)
        Write-Host ("Alinan dosya sayisi: {0}, toplam {1} KB" -f $files.Count, [int](($files | Measure-Object Length -Sum).Sum / 1KB))
    } elseif ($Boot -and $Awdl) {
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
    if ($Together) {
        & "$env:USERPROFILE\awdl-build\winawdl\scripts\airdrop-firewall.ps1" -Remove | Out-Host
        Get-Process awdld -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
        Write-Host ('Kalan awdl0 karti: {0}' -f @(Get-NetAdapter -Name awdl0 -ErrorAction SilentlyContinue).Count)
    }
    if ($Bridge) {
        Get-WindowsDriver -Online | Where-Object { $_.OriginalFileName -like '*wintun*' } |
            ForEach-Object { pnputil.exe /delete-driver $_.Driver /uninstall /force | Out-Host }
        Write-Host ('Kalan AXDrop sanal karti: {0}' -f @(Get-NetAdapter -Name AXDrop -ErrorAction SilentlyContinue).Count)
    }
    if ($AirDrop) {
        # Leave the system as it was: firewall rules and Wintun go again.
        & "$env:USERPROFILE\awdl-build\winawdl\scripts\airdrop-firewall.ps1" -Remove | Out-Host
        Get-WindowsDriver -Online | Where-Object { $_.OriginalFileName -like '*wintun*' } |
            ForEach-Object { pnputil.exe /delete-driver $_.Driver /uninstall /force | Out-Host }
        Write-Host ("Kalan awdl0 karti: {0}" -f @(Get-NetAdapter -Name awdl0 -ErrorAction SilentlyContinue).Count)
    }
    & "$PSScriptRoot\restore.ps1"
    Stop-Transcript | Out-Null
}

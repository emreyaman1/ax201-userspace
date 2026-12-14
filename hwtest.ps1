# Hardware test of the long-running link (src\link.h, fwboot --link): the card
# joins the Wi-Fi network this PC is on, Windows uses it for the internet, an
# iPhone sends a photo by AirDrop while pings and a download keep going, and the
# card goes back to Windows. With Bluetooth on it then tries the harder case, an
# access point on another channel than AirDrop's. Run build.ps1 and
# build-awdld.ps1 first. Messages are Turkish in ASCII.
#   -ConnectOnly   connection and internet only (for a WPA2 network, say)
#   -NoSplit       without the other-channel case
#   -OtherChannel  the channel of that case (default 11)
#   -LoginPause    if the internet does not answer, wait while the user opens a
#                  browser (a login page may appear), then test again
#   -RealMac       join with the card's own hardware address (some networks
#                  know only their devices)
#   -Borrow        the other way round: Windows keeps the card and the network
#                  (whatever kind it is) until an iPhone nearby opens AirDrop;
#                  the card is then taken for that one transfer only and given
#                  back. Measures how long the internet is away.
param([switch]$ConnectOnly, [switch]$NoSplit, [int]$OtherChannel = 11, [switch]$RealMac, [switch]$LoginPause, [switch]$Borrow)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'    # a progress bar slows PS 5.1 downloads

$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    ).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Start-Process powershell.exe -Verb RunAs -ArgumentList `
        "-NoProfile -NoExit -ExecutionPolicy Bypass -File `"$PSCommandPath`" $(if ($ConnectOnly) { '-ConnectOnly' }) $(if ($NoSplit) { '-NoSplit' }) $(if ($RealMac) { '-RealMac' }) $(if ($LoginPause) { '-LoginPause' }) $(if ($Borrow) { '-Borrow' }) -OtherChannel $OtherChannel"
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
$awdlDir = Join-Path $env:USERPROFILE 'awdl-build\winawdl\build\awdl'
$awdld = Join-Path $awdlDir 'awdld.exe'
$wintun = Join-Path $awdlDir 'wintun.dll'
$firewall = Join-Path $env:USERPROFILE 'awdl-build\winawdl\scripts\airdrop-firewall.ps1'
$firmware = "$PSScriptRoot\firmware\iwlwifi-QuZ-a0-hr-b0-77.ucode"
$python = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python313\python.exe'
if (-not (Test-Path $python)) { $python = (Get-Command python).Source }
$received = Join-Path $env:USERPROFILE 'AirDropAlinan'
$log = "$PSScriptRoot\$(if ($Borrow) { 'sonuc-odunc.txt' } else { 'sonuc-baglanti.txt' })"

foreach ($f in "$out\package\axprobe.dll", "$out\fwboot.exe", "$out\blewatch.exe", $awdld, $wintun, $firewall, $firmware,
    $signtool, $inf2cat, $devcon, "$PSScriptRoot\airdrop\engine.py") {
    if (-not (Test-Path $f)) { throw "Eksik dosya: $f (once build.ps1 / build-awdld.ps1 / fetch-firmware.ps1)" }
}
if ((Get-FileHash $firmware -Algorithm SHA256).Hash -ne '8F1B9BB98739A402D8414B7855B2C42256550EDE329D06947D0F431F538DDE77') {
    throw "Firmware dosyasi beklenen dosya degil: $firmware"
}
$card = Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like "$hardware*" } | Select-Object -First 1
if (-not $card) { throw 'Intel AX201 karti bulunamadi.' }
# Intel's driver as it is now, to switch straight back to.
$intelInf = (Get-PnpDeviceProperty -InstanceId $card.InstanceId -KeyName DEVPKEY_Device_DriverInfPath).Data
. "$PSScriptRoot\wifi-networks.ps1"
if (Get-Process axdrop -ErrorAction SilentlyContinue) {
    throw 'AXDrop calisiyor: once bildirim alanindaki simgesinden kapatin (hicbir sey degistirilmedi).'
}
$netsh = netsh wlan show interfaces
if (-not ($netsh | Where-Object { $_ -match '^\s*SSID\s*:' })) {
    throw 'Bilgisayar su an bir Wi-Fi aginda degil. (Onceki deneme yarida kaldiysa restore.ps1 calistirin.)'
}

function Get-Bluetooth {
    try {
        [void][Windows.Devices.Radios.Radio, Windows.System.Devices, ContentType = WindowsRuntime]
        Add-Type -AssemblyName System.Runtime.WindowsRuntime
        $asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
                $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and
                $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
        $task = $asTask.MakeGenericMethod([System.Collections.Generic.IReadOnlyList[Windows.Devices.Radios.Radio]]).Invoke(
            $null, @([Windows.Devices.Radios.Radio]::GetRadiosAsync()))
        [void]$task.Wait(5000)
        $radio = $task.Result | Where-Object { $_.Kind -eq 'Bluetooth' } | Select-Object -First 1
        if ($radio) { return "$($radio.State)" }
    } catch { }
    return 'bilinmiyor'
}

if ($Borrow) {
    Write-Host 'GERCEK CIHAZ DENEMESI (odunc alma). Sunlari yapar:'
    Write-Host ' 1. Gecici bir sertifika olusturup guvenilen listesine ekler, iki guvenlik duvari kurali ekler.'
    Write-Host ' 2. Wi-Fi Windows''ta kalir, hicbir sifre istenmez. iPhone''da AirDrop listesi acilinca'
    Write-Host '    Wi-Fi kartini KISA SURE kendi surucumuze alir: bu sirada INTERNET KESILIR.'
    Write-Host " 3. AirDrop alicisini baslatir: ONAY SORMAZ, gelen dosyayi su klasore koyar,"
    Write-Host "    acmaz: $received ."
    Write-Host ' 4. Kart Windows''a geri verilir, internetin kac saniye yok oldugu olculur.'
    Write-Host '    (Internet sinamasi: Windows''un kendi deneme adresi msftconnecttest.com.)'
    Write-Host ' Bir sorun olursa en gec 20 dakikada kendiliginden geri verilir. Pencereyi KAPATMAYIN.'
    Write-Host ' Bos bellek bulunamazsa Windows''un onbellegi bosaltilir (kisa bir yavaslama).'
    Write-Host ' Devam eden indirme, goruntulu gorusme gibi isleriniz varsa bitirin.'
} else {
    Write-Host 'GERCEK CIHAZ DENEMESI. Sunlari yapar:'
    Write-Host ' 1. Gecici bir sertifika olusturup guvenilen listesine ekler, deneme surucusunu kurar.'
    Write-Host ' 2. Wi-Fi kartini bu bilgisayarin SU AN bagli oldugu aga KENDI kodumuzla baglar'
    Write-Host '    (acik ya da WPA2 ag; sifreli agda kayitli sifre yalnizca programin belleginde kalir;'
    Write-Host '    kullanici adi isteyen agda once eaplogin.exe ile giris kaydedilmis olmali).'
    Write-Host '    Gecici sanal ag kartlari (AXDrop, awdl0) ve iki guvenlik duvari kurali eklenir.'
    Write-Host ' 3. Interneti sinar: ping, DNS, bir web sayfasi ve speed.cloudflare.com adresinden'
    Write-Host '    8 MB hiz denemesi (veri saklanmaz; AirDrop sirasinda bir kez daha).'
    if (-not $ConnectOnly) {
        Write-Host " 4. AirDrop alicisini baslatir: ONAY SORMAZ, gelen dosyayi su klasore koyar,"
        Write-Host "    acmaz: $received . HAZIR yazinca iPhone'dan bir fotograf gonderin."
        if (-not $NoSplit) {
            Write-Host " 5. Sonra oburu: erisim noktasi AirDrop kanalinda degilse (ya da tersi) bir fotograf"
            Write-Host '    daha istenir. Bluetooth acik olmali.'
        }
    }
    Write-Host ' Sonda her sey kaldirilir ve Wi-Fi karti Intel surucusune geri verilir.'
    Write-Host ' Bu sirada internet sizin kodumuzdan gecer; bir sorun olursa en gec 20 dakikada'
    Write-Host ' kendiliginden geri verilir. Pencereyi KAPATMAYIN. Acik islerinizi kaydedin.'
}
Write-Host " Bluetooth su an: $(Get-Bluetooth)"
# -Borrow hears the phone over Bluetooth: without it the wait would be for nothing.
while ($Borrow -and (Get-Bluetooth) -eq 'Off') {
    if ((Read-Host ' Bluetooth KAPALI. Acin (Windows tusu + A), sonra Enter (vazgecmek icin H)') -in 'H', 'h') { return }
}
# A cable or a VPN would carry the internet tests instead of the card.
$wifi = Get-NetAdapter -Physical -ErrorAction SilentlyContinue | Where-Object { $_.PnPDeviceID -like "$hardware*" }
$others = @(Get-NetRoute -DestinationPrefix '0.0.0.0/0' -ErrorAction SilentlyContinue |
    Where-Object { -not $wifi -or $_.InterfaceIndex -ne $wifi.ifIndex })
if ($others.Count -gt 0) {
    Write-Host " UYARI: Wi-Fi disinda bir internet yolu var ($(($others.InterfaceAlias | Sort-Object -Unique) -join ', ')):"
    Write-Host '        ag kablosunu cikarip VPN''i kapatin, yoksa olcumler yaniltici olur.'
}
if ((Read-Host 'Devam edilsin mi? (E/H)') -notin 'E', 'e') { return }

# A click in the window must not freeze the test (QuickEdit).
$console = Add-Type -PassThru -Name Console -Namespace Win32 -MemberDefinition (
    '[DllImport("kernel32.dll")] public static extern IntPtr GetStdHandle(int h);' +
    '[DllImport("kernel32.dll")] public static extern bool GetConsoleMode(IntPtr h, out uint m);' +
    '[DllImport("kernel32.dll")] public static extern bool SetConsoleMode(IntPtr h, uint m);')
$handle = $console::GetStdHandle(-10)
$mode = [uint32]0
if ($console::GetConsoleMode($handle, [ref]$mode)) {
    [void]$console::SetConsoleMode($handle, [uint32](($mode -band (-bnot 0x40)) -bor 0x80))
}

# A flag of this run's own: an earlier run's watchdog must not see it missing.
# (outside the build folder, which build.ps1 wipes)
$flagDir = Join-Path $env:USERPROFILE 'axprobe-flags'
New-Item -ItemType Directory -Force $flagDir | Out-Null
# Which adapter has the saved networks now: restore.ps1 brings them to the next one.
if ($wifi) { Set-Content -Path (Join-Path $flagDir 'wifi-adapter.txt') -Value $wifi.InterfaceGuid }
$flag = Join-Path $flagDir ('hwtest-done-{0:yyyyMMdd-HHmmss}.flag' -f (Get-Date))
Start-Process powershell.exe -WindowStyle Hidden -ArgumentList (
    "-NoProfile -ExecutionPolicy Bypass -File `"$PSScriptRoot\test\watchdog.ps1`" -Flag `"$flag`" " +
    "-Restore `"$PSScriptRoot\restore.ps1`" -Minutes 20")

# ---- helpers ----------------------------------------------------------------
$children = New-Object System.Collections.Generic.List[object]

function New-Child([string]$Exe, [string]$Arguments, [string]$Name) {
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $Exe
    $info.Arguments = $Arguments
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = [Text.Encoding]::UTF8
    $info.StandardErrorEncoding = [Text.Encoding]::UTF8
    $info.WorkingDirectory = Split-Path $Exe
    $process = [System.Diagnostics.Process]::Start($info)
    $file = Join-Path $out "hwtest-$Name.txt"
    Set-Content -Path $file -Value $null
    $child = [pscustomobject]@{
        Name = $Name; P = $process; File = $file; Seen = 0
        Out = $process.StandardOutput.ReadLineAsync(); Err = $process.StandardError.ReadLineAsync()
        Lines = New-Object System.Collections.Generic.List[string]
    }
    $children.Add($child)
    return $child
}

# Every child's output is read as it comes: a full pipe would stop it.
function Read-Children {
    foreach ($child in $children) {
        foreach ($stream in 'Out', 'Err') {
            while ($child.$stream -and $child.$stream.IsCompleted) {
                $line = $child.$stream.Result
                if ($null -eq $line) { $child.$stream = $null; break }
                Add-Content -Path $child.File -Value $line
                $child.Lines.Add($line)
                $reader = if ($stream -eq 'Out') { $child.P.StandardOutput } else { $child.P.StandardError }
                $child.$stream = $reader.ReadLineAsync()
            }
        }
    }
}

# The next line of a child that matches, within a time; $null otherwise.
function Wait-Line($Child, [string]$Pattern, [int]$Seconds) {
    $until = (Get-Date).AddSeconds($Seconds)
    do {
        Read-Children
        while ($Child.Seen -lt $Child.Lines.Count) {
            $line = $Child.Lines[$Child.Seen]
            $Child.Seen++
            if ($line -match $Pattern) { return $line }
        }
        if ($Child.P.HasExited) { return $null }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $until)
    return $null
}

function Send-Line($Child, [string]$Line) {
    if (-not $Child.P.HasExited) { $Child.P.StandardInput.WriteLine($Line); $Child.P.StandardInput.Flush() }
}

function Stop-Child($Child, [int]$Seconds = 10) {
    if (-not $Child -or $Child.P.HasExited) { return }
    try { $Child.P.StandardInput.Close() } catch { }
    if (-not $Child.P.WaitForExit($Seconds * 1000)) { $Child.P.Kill() }
    Read-Children
}

$pinger = New-Object System.Net.NetworkInformation.Ping
function Test-Ping { try { return $pinger.Send('1.1.1.1', 1000).Status -eq 'Success' } catch { return $false } }

function Test-Web {
    try { return (Invoke-WebRequest -Uri 'https://example.com' -UseBasicParsing -TimeoutSec 15).StatusCode -eq 200 }
    catch { return $false }
}

function Measure-Download {
    $file = Join-Path $env:TEMP 'axdrop-speed.bin'
    try {
        $watch = [Diagnostics.Stopwatch]::StartNew()
        Invoke-WebRequest -Uri 'https://speed.cloudflare.com/__down?bytes=8000000' -OutFile $file -UseBasicParsing -TimeoutSec 90
        $mbit = (Get-Item $file).Length * 8 / 1e6 / $watch.Elapsed.TotalSeconds
        return ('{0:N1} Mbit/s' -f $mbit)
    } catch { return 'BASARISIZ: ' + $_.Exception.Message }
    finally { Remove-Item $file -ErrorAction SilentlyContinue }
}

function Wait-Route {
    foreach ($i in 1..30) {
        if (Get-NetRoute -InterfaceAlias AXDrop -DestinationPrefix '0.0.0.0/0' -ErrorAction SilentlyContinue) { return $true }
        Read-Children
        Start-Sleep -Milliseconds 500
    }
    return $false
}

# Windows' side of the internet through our connection.
function Test-Internet {
    if (-not (Wait-Route)) { Write-Host '  AXDrop uzerinde varsayilan yol YOK'; return $false }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $first = $false
    while (-not $first -and $watch.Elapsed.TotalSeconds -lt 20) { $first = Test-Ping; Read-Children }
    if (-not $first) {
        Write-Host '  ping: HIC cevap yok'
        $gateway = (Get-NetRoute -InterfaceAlias AXDrop -DestinationPrefix '0.0.0.0/0' -ErrorAction SilentlyContinue | Select-Object -First 1).NextHop
        $router = $false
        if ($gateway) { try { $router = $pinger.Send($gateway, 1500).Status -eq 'Success' } catch { } }
        Write-Host "  yonlendirici ping: $(if ($router) { 'cevap var' } else { 'cevap yok' })"
        $names = @(Resolve-DnsName example.com -Type A -ErrorAction SilentlyContinue | Where-Object { $_.IPAddress })
        Write-Host "  DNS: $($names.Count) adres"
        try {
            $r = Invoke-WebRequest -Uri 'http://neverssl.com' -UseBasicParsing -TimeoutSec 10 -MaximumRedirection 0 -ErrorAction Stop
            Write-Host "  http: $($r.StatusCode)"
        } catch {
            $c = $_.Exception.Response
            Write-Host ('  http: ' + $(if ($c) { [int]$c.StatusCode } else { 'cevap yok' }))
        }
        return $false
    }
    Write-Host ('  ilk ping cevabi: {0:N1} sn sonra' -f $watch.Elapsed.TotalSeconds)
    $ok = 0
    foreach ($i in 1..10) { if (Test-Ping) { $ok++ }; Read-Children; Start-Sleep -Milliseconds 200 }
    Write-Host "  ping: $ok/10"
    $names = @(Resolve-DnsName example.com -Type A -ErrorAction SilentlyContinue | Where-Object { $_.IPAddress })
    Write-Host "  DNS: $($names.Count) adres"
    Write-Host "  web sayfasi: $(if (Test-Web) { 'tamam' } else { 'BASARISIZ' })"
    Write-Host "  hiz denemesi: $(Measure-Download)"
    Read-Children
    return $ok -ge 8
}

# One AirDrop transfer, while the internet is measured.
function Test-AirDrop([string]$Case, $Link, $Watcher) {
    Write-Host "--- AirDrop ($Case) ---"
    $engine = New-Child $python "-u `"$PSScriptRoot\airdrop\engine.py`" --name AX201-Test --take-all --outdir `"$received`"" "airdrop"
    if (-not (Wait-Line $engine '"event": "receiving", "on": true' 40)) {
        Write-Host '  AirDrop alicisi hazir olamadi.'
        Stop-Child $engine 5
        return $false
    }
    Write-Host ''
    Write-Host '*************************************************************'
    Write-Host '***  HAZIR. iPhone: Fotograf sec > Paylas > AirDrop    ***'
    Write-Host '***  > AX201-Test. (Ekran acik ve kilitsiz olsun.)      ***'
    Write-Host '***  4 dakika icinde gelmezse sonraki adima gecilir.    ***'
    Write-Host '*************************************************************'
    $pings = New-Object System.Collections.Generic.List[object]
    $start = $null; $done = $null; $job = $null; $visits = 0
    $until = (Get-Date).AddSeconds(240)
    $lastLink = $Link.Lines.Count
    while ((Get-Date) -lt $until) {
        Read-Children
        if ($Watcher) {
            while ($Watcher.Seen -lt $Watcher.Lines.Count) {
                if ($Watcher.Lines[$Watcher.Seen] -like 'AIRDROP*') { Send-Line $Link 'wake 15' }
                $Watcher.Seen++
            }
        }
        while ($engine.Seen -lt $engine.Lines.Count) {
            $line = $engine.Lines[$engine.Seen]; $engine.Seen++
            if (-not $start -and $line -match '"event": "(asked|incoming)"') {
                $start = Get-Date
                Write-Host '  aktarim basladi'
                $job = Start-Job -ScriptBlock {
                    $ProgressPreference = 'SilentlyContinue'
                    $file = Join-Path $env:TEMP 'axdrop-during.bin'
                    try {
                        $watch = [Diagnostics.Stopwatch]::StartNew()
                        Invoke-WebRequest -Uri 'https://speed.cloudflare.com/__down?bytes=8000000' -OutFile $file -UseBasicParsing -TimeoutSec 90
                        '{0:N1} Mbit/s' -f ((Get-Item $file).Length * 8 / 1e6 / $watch.Elapsed.TotalSeconds)
                    } catch { 'BASARISIZ: ' + $_.Exception.Message }
                    finally { Remove-Item $file -ErrorAction SilentlyContinue }
                }
            }
            if ($line -match '"event": "stored"' -and -not $done) { $done = Get-Date; Write-Host '  fotograf geldi' }
        }
        $at = Get-Date
        $ok = Test-Ping
        $pings.Add([pscustomobject]@{ T = $at; Ok = $ok })
        if ($done -and ((Get-Date) - $done).TotalSeconds -ge 5) { break }
        Start-Sleep -Milliseconds 200
    }
    if (-not $done) { Write-Host '  fotograf GELMEDI (sure doldu)' }
    # Pings around the transfer (from its start, or all of the wait).
    $window = @($pings | Where-Object { -not $start -or $_.T -ge $start })
    $lost = @($window | Where-Object { -not $_.Ok }).Count
    $gap = 0.0; $lastGood = $null
    foreach ($p in $window) {
        if ($p.Ok) {
            if ($lastGood) { $gap = [Math]::Max($gap, ($p.T - $lastGood).TotalSeconds) }
            $lastGood = $p.T
        }
    }
    if ($start -and $done) { Write-Host ('  aktarim suresi: {0:N1} sn' -f ($done - $start).TotalSeconds) }
    Write-Host ('  aktarim sirasinda ping: {0} gonderildi, {1} kayip, en uzun bosluk {2:N1} sn' -f $window.Count, $lost, $gap)
    if ($job) {
        $during = $job | Wait-Job -Timeout 100 | Receive-Job
        Write-Host "  aktarim sirasinda indirme: $(if ($during) { $during } else { 'bitmedi' })"
        Remove-Job $job -Force -ErrorAction SilentlyContinue
    }
    $new = @($Link.Lines | Select-Object -Skip $lastLink)
    $visits = @($new | Where-Object { $_ -eq '@visit away' }).Count
    if ($Watcher) { Write-Host "  AirDrop kanalina ziyaret: $visits" }
    Stop-Child $engine 5
    return [bool]$done
}

# The probe driver, signed by a certificate made for this run.
function New-SignedDriver {
    if (Test-Path $signed) { Remove-Item $signed -Recurse -Force }
    New-Item -ItemType Directory -Force $signed | Out-Null
    Copy-Item "$out\package\*" $signed
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject `
        -CertStoreLocation Cert:\LocalMachine\My -KeyExportPolicy NonExportable -NotAfter (Get-Date).AddDays(1)
    Export-Certificate -Cert $cert -FilePath "$out\axprobe.cer" | Out-Null
    foreach ($store in 'Root', 'TrustedPublisher') {
        Import-Certificate -FilePath "$out\axprobe.cer" -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
    }
    & $signtool sign /q /fd sha256 /sm /s My /sha1 $cert.Thumbprint "$signed\axprobe.dll"
    if ($LASTEXITCODE -ne 0) { throw 'DLL imzalanamadi.' }
    & $inf2cat "/driver:$signed" /os:10_RS4_X64 /uselocaltime | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Katalog olusturulamadi.' }
    & $signtool sign /q /fd sha256 /sm /s My /sha1 $cert.Thumbprint "$signed\axprobe.cat"
    if ($LASTEXITCODE -ne 0) { throw 'Katalog imzalanamadi.' }
    Remove-Item "Cert:\LocalMachine\My\$($cert.Thumbprint)" -DeleteKey
}

# Whether the internet answers, the way Windows itself asks.
function Test-WindowsNet {
    try {
        $r = Invoke-WebRequest -Uri 'http://www.msftconnecttest.com/connecttest.txt' -UseBasicParsing -TimeoutSec 2
        return "$($r.Content)" -match 'Microsoft Connect Test'
    } catch { return $false }
}

# -Borrow, up to the transfer: wait for a phone, take the card, receive one file.
# What it starts and measures is left in script variables, for the clean-up.
function Invoke-Borrow {
    $script:radio = New-Child "$out\fwboot.exe" "`"$firmware`" --service 6 600" 'radio'
    if (-not (Wait-Line $script:radio '^MEMORY_READY' 90)) { throw 'Kart bellegi hazirlanamadi (bilgisayari yeniden baslatip deneyin).' }
    New-SignedDriver
    & $firewall | Out-Null
    if (-not (Test-WindowsNet)) { Write-Host '  UYARI: internet sinamasi su an da cevap vermiyor; kesinti olcumu yaniltici olabilir.' }
    # The receiver starts now: it begins to listen the moment awdl0 appears.
    $engine = New-Child $python "-u `"$PSScriptRoot\airdrop\engine.py`" --name AX201-Test --take-all --outdir `"$received`"" 'airdrop'
    $script:engine = $engine
    $script:watcher = New-Child "$out\blewatch.exe" '' 'ble'
    Write-Host ''
    Write-Host '*************************************************************'
    Write-Host '***  HAZIR. iPhone''u bilgisayarin yanina getirin.        ***'
    Write-Host '***  Fotograf sec > Paylas > AirDrop, ve o ekrani ACIK   ***'
    Write-Host '***  tutun. AX201-Test gorununce ona dokunun.            ***'
    Write-Host '***  (5 dakika beklenir.)                                ***'
    Write-Host '*************************************************************'
    $heard = $null; $loudest = -999
    $until = (Get-Date).AddSeconds(300)
    while (-not $heard -and (Get-Date) -lt $until) {
        Read-Children
        while ($script:watcher.Seen -lt $script:watcher.Lines.Count) {
            if ($script:watcher.Lines[$script:watcher.Seen] -match '^AIRDROP\s+(-?\d+)') {
                $dbm = [int]$Matches[1]
                $loudest = [Math]::Max($loudest, $dbm)
                # Only a phone close by: other people's phones must not cost the internet.
                if ($dbm -ge -70) { $heard = Get-Date }
            }
            $script:watcher.Seen++
        }
        if ($script:radio.P.HasExited) { throw 'Radyo programi beklerken kapandi.' }
        Start-Sleep -Milliseconds 100
    }
    if (-not $heard) { throw "Yakinda AirDrop acan iPhone duyulmadi (en guclu sinyal: $loudest dBm)." }
    Write-Host "  iPhone duyuldu (sinyal $loudest dBm). Kart aliniyor..."

    $script:swapped = Get-Date
    & $devcon update "$signed\axprobe.inf" $hardware | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "devcon basarisiz: $LASTEXITCODE" }
    if (-not (Wait-Line $script:radio '^RADIO_READY' 60)) { throw 'Kart hazir olmadi.' }
    Write-Host ('  kart surucumuzde: {0:N1} sn' -f ((Get-Date) - $script:swapped).TotalSeconds)
    $script:awdl = New-Child $awdld '-c 6 -r -v' 'awdld'
    if (-not (Wait-Line $engine '"event": "receiving", "on": true' 40)) { throw 'AirDrop alicisi hazir olamadi.' }
    $ready = Get-Date
    $script:result['bilgisayar-gorundu'] = $true
    Write-Host ('  AX201-Test hazir: iPhone duyulduktan {0:N1} sn sonra' -f ($ready - $heard).TotalSeconds)

    $start = $null; $done = $null
    $until = $ready.AddSeconds(180)
    while (-not $done -and (Get-Date) -lt $until) {
        Read-Children
        while ($engine.Seen -lt $engine.Lines.Count) {
            $line = $engine.Lines[$engine.Seen]; $engine.Seen++
            if (-not $start -and $line -match '"event": "(asked|incoming)"') {
                $start = Get-Date
                $until = $start.AddSeconds(180)
                Write-Host ('  aktarim basladi ({0:N1} sn sonra)' -f ($start - $ready).TotalSeconds)
            }
            if ($line -match '"event": "stored"') { $done = Get-Date }
        }
        Start-Sleep -Milliseconds 100
    }
    if ($done) {
        $script:result['fotograf'] = $true
        Write-Host '  fotograf geldi'
        if ($start) { Write-Host ('  aktarim suresi: {0:N1} sn' -f ($done - $start).TotalSeconds) }
        Start-Sleep -Milliseconds 500    # the phone is still being answered
    } else {
        Write-Host '  fotograf GELMEDI (sure doldu)'
    }
    Restore-Card
}

# -Borrow: the card back to Windows first, straight to Intel's driver; the
# tidying up (restore.ps1) comes after, with the internet already back.
function Restore-Card {
    $script:returned = $true
    $began = Get-Date
    Stop-Child $script:engine 1
    if ($script:awdl -and -not $script:awdl.P.HasExited) { $script:awdl.P.Kill() }
    if ($script:radio -and -not $script:radio.P.WaitForExit(3000)) { $script:radio.P.Kill() }
    & $devcon update "$env:SystemRoot\INF\$intelInf" $hardware | Out-Host
    if ($LASTEXITCODE -ne 0) { Write-Host "  dogrudan geri verilemedi ($LASTEXITCODE): uzun yoldan verilecek"; return }
    $adapter = $null
    for ($i = 0; $i -lt 40 -and -not $adapter; $i++) {
        $adapter = Get-NetAdapter -Physical -ErrorAction SilentlyContinue | Where-Object { $_.PnPDeviceID -like "$hardware*" }
        if (-not $adapter) { Start-Sleep -Milliseconds 500 }
    }
    Write-Host ('  kart Intel surucusunde: {0:N1} sn' -f ((Get-Date) - $began).TotalSeconds)
    if ($adapter) { Restore-Networks $adapter.InterfaceGuid }
    $online = $false
    $until = (Get-Date).AddSeconds(60)
    while (-not $online -and (Get-Date) -lt $until) { $online = Test-WindowsNet; if (-not $online) { Start-Sleep -Milliseconds 500 } }
    $script:result['internet-geri'] = $online
    if ($online) {
        Write-Host ('  internet geri: {0:N1} sn (geri verme)' -f ((Get-Date) - $began).TotalSeconds)
        Write-Host ('  INTERNET KESINTISI: toplam {0:N0} sn' -f ((Get-Date) - $script:swapped).TotalSeconds)
    } else {
        Write-Host '  internet 60 sn icinde geri gelmedi (giris sayfasi olabilir)'
    }
}

# ---- the test ---------------------------------------------------------------
Start-Transcript -Path $log -Force | Out-Null
$link = $null; $awdl = $null; $watcher = $null
$result = [ordered]@{ 'baglanti' = $false; 'internet' = $false }
$radio = $null; $engine = $null; $swapped = $null; $returned = $false
if ($Borrow) { $result = [ordered]@{ 'bilgisayar-gorundu' = $false; 'fotograf' = $false } }
try {
    New-Item -ItemType Directory -Force $received | Out-Null
    Write-Host '--- Hazirlik ---'
    if ($Borrow) {
        Invoke-Borrow
    } else {
        if ($RealMac) { $env:AXDROP_REAL_MAC = '1' }
        $link = New-Child "$out\fwboot.exe" "`"$firmware`" --link `"$wintun`"" 'radio'
        if (-not (Wait-Line $link '^@memory ready' 90)) { throw 'Kart bellegi hazirlanamadi (bilgisayari yeniden baslatip deneyin).' }
        Send-Line $link 'network'
        $network = Wait-Line $link '^@network' 20
        Write-Host "  Windows'un agi: $network"
        if ($network -notmatch '^@network ok') { throw 'Bu ag desteklenmiyor ya da bagli degil.' }

        New-SignedDriver
        & $firewall | Out-Null
        Write-Host '  Wi-Fi karti deneme surucusune veriliyor...'
        & $devcon update "$signed\axprobe.inf" $hardware | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "devcon basarisiz: $LASTEXITCODE" }

        $awdl = New-Child $awdld '-c 6 -r -v' 'awdld'
        Write-Host '--- Baglanti ---'
        $began = Get-Date
        Send-Line $link 'connect'
        # "failed" comes after three tries: no need to wait out the whole time.
        $online = Wait-Line $link '^@state (online|failed)' 90
        if ($online -notmatch '^@state online') {
            $link.Lines | Where-Object { $_ -match '^(@state|@stuck|@crash|Istasyon)|alindi:|gonderildi:|istasyon ozeti|neden kodu' } |
                Select-Object -Last 20 | ForEach-Object { Write-Host "  $_" }
            throw "Aga baglanilamadi: $online"
        }
        Write-Host ('  {0}  ({1:N1} sn)' -f $online, ((Get-Date) - $began).TotalSeconds)
        $result['baglanti'] = $true
        Write-Host '--- Internet (bizim baglantidan) ---'
        $result['internet'] = Test-Internet
        if (-not $result['internet'] -and $LoginPause) {
            Write-Host ''
            Write-Host '  Simdi bir tarayici acip herhangi bir http:// adresine gidin (ornegin neverssl.com).'
            Write-Host '  Giris sayfasi cikarsa giris yapin. Bitince buraya donup Enter tusuna basin.'
            [void](Read-Host '  Enter')
            $result['internet'] = Test-Internet
        }

        if (-not $ConnectOnly) {
            # Split: the access point is not on AirDrop's channel, so Bluetooth has to wake us.
            $split = $online -match ' split '
            if ($split) {
                if ((Get-Bluetooth) -ne 'On') {
                    Write-Host '  UYARI: erisim noktasi baska kanalda ve Bluetooth kapali: iPhone gormeyebilir.'
                }
                $watcher = New-Child "$out\blewatch.exe" '' 'ble'
            }
            $result['airdrop'] = Test-AirDrop $(if ($split) { 'erisim noktasi baska kanalda' } else { 'ayni kanalda' }) $link $watcher
            if ($split) { [void](Wait-Line $link '^@visit home' 30) }
            Write-Host "  sonrasinda ping: $(if (Test-Ping) { 'tamam' } else { 'BASARISIZ' })"
            if (-not $NoSplit) {
                $channel = if ($split) { 6 } else { $OtherChannel }
                if (-not $split -and (Get-Bluetooth) -ne 'On') {
                    Write-Host "--- Ikinci deneme ATLANDI: Bluetooth $(Get-Bluetooth) ---"
                } else {
                    Write-Host "--- Ikinci deneme: $channel. kanaldaki erisim noktasi ---"
                    Send-Line $link 'release'
                    [void](Wait-Line $link '^@state released' 20)
                    Send-Line $link "connect $channel"
                    $online = Wait-Line $link '^@state (online|failed)' 60
                    if ($online -notmatch '^@state online') {
                        Write-Host "  $channel. kanalda erisim noktasi bulunamadi ya da baglanilamadi."
                    } else {
                        Write-Host "  $online"
                        if ($online -match ' split ' -and -not $watcher) { $watcher = New-Child "$out\blewatch.exe" '' 'ble' }
                        Write-Host "  internet: $(if (Test-Internet) { 'tamam' } else { 'SORUN' })"
                        $result['airdrop-2'] = Test-AirDrop "$channel. kanal" $link $watcher
                        Write-Host "  sonrasinda ping: $(if (Test-Ping) { 'tamam' } else { 'BASARISIZ' })"
                    }
                }
            }
        }
    }
}
catch {
    Write-Host "HATA: $($_.Exception.Message)"
}
finally {
    $ErrorActionPreference = 'Continue'
    Write-Host '--- Geri alma ---'
    if ($link) {
        Write-Host "  radio programi: $(if ($link.P.HasExited) { 'BITMIS, cikis kodu ' + $link.P.ExitCode } else { 'calisiyor' })"
        Send-Line $link 'release'; [void](Wait-Line $link '^@state released' 20)
    }
    if ($swapped -and -not $returned) { Restore-Card }    # something failed on the way
    Stop-Child $watcher 1
    Stop-Child $link 10
    if ($Borrow) {
        # The AWDL daemon first: the radio program ends when its client leaves.
        Stop-Child $engine 1
        if ($awdl -and -not $awdl.P.HasExited) { $awdl.P.Kill() }
        if ($radio -and -not $radio.P.WaitForExit(3000)) { $radio.P.Kill() }
    }
    if ($awdl -and -not $awdl.P.WaitForExit(15000)) { $awdl.P.Kill() }
    Read-Children
    & $firewall -Remove | Out-Null
    & "$PSScriptRoot\restore.ps1"
    $back = $false
    foreach ($i in 1..60) {
        if ((netsh wlan show interfaces) -match '^\s*SSID\s*:') { $back = $true; break }
        Start-Sleep -Seconds 1
    }
    Write-Host "Windows Wi-Fi yeniden bagli: $(if ($back) { 'evet' } else { 'HAYIR (restore.ps1 ya da yeniden baslatma)' })"
    $result['wifi-geri'] = $back
    # How the visits went: how often the card came home during them.
    if ($link) { $link.Lines | Where-Object { $_ -match 'eve ugradi|^@visit' } | ForEach-Object { Write-Host "  $_" } }
    foreach ($name in 'radio', 'awdld', 'airdrop', 'ble') {
        $file = Join-Path $out "hwtest-$name.txt"
        if (Test-Path $file) {
            Write-Host "--- $name (son satirlar) ---"
            Get-Content $file -Tail 60 | Out-Host
        }
    }
    Write-Host '--- OZET ---'
    foreach ($key in $result.Keys) { Write-Host ('  {0,-20} {1}' -f $key, $(if ($result[$key]) { 'BASARILI' } else { 'BASARISIZ' })) }
    New-Item -ItemType File $flag -Force | Out-Null
    Stop-Transcript | Out-Null
    Write-Host ''
    Write-Host "Bitti. Kayit: $log  (pencereyi kapatabilirsiniz)"
}

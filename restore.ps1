# Removes the probe driver and its certificate and gives the card back to
# Intel's driver. Safe to run more than once. Messages are Turkish (ASCII).
$ErrorActionPreference = 'Continue'
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    ).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Start-Process powershell.exe -Verb RunAs -ArgumentList `
        "-NoProfile -NoExit -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    return
}

. "$PSScriptRoot\wifi-networks.ps1"
$hardware = 'PCI\VEN_8086&DEV_43F0'
$subject = 'CN=axprobe local test'

function Get-Card {
    Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like "$hardware*" } |
        Select-Object -First 1
}
function Get-CardInf($card) {
    (Get-PnpDeviceProperty -InstanceId $card.InstanceId `
        -KeyName DEVPKEY_Device_DriverInfPath).Data
}

Write-Host '--- Geri alma basladi ---'
Get-WindowsDriver -Online |
    Where-Object { $_.OriginalFileName -like '*\axprobe.inf' } |
    ForEach-Object { pnputil.exe /delete-driver $_.Driver /uninstall /force }
pnputil.exe /scan-devices | Out-Null

foreach ($store in 'Root', 'TrustedPublisher', 'My') {
    Get-ChildItem "Cert:\LocalMachine\$store" |
        Where-Object { $_.Subject -eq $subject } |
        ForEach-Object {
            if ($store -eq 'My') { Remove-Item $_.PSPath -DeleteKey }
            else { Remove-Item $_.PSPath }
        }
}

$adapter = $null
for ($i = 0; $i -lt 40 -and -not $adapter; $i++) {
    Start-Sleep -Seconds 1
    $adapter = Get-NetAdapter -Physical -ErrorAction SilentlyContinue |
        Where-Object { $_.PnPDeviceID -like "$hardware*" }
    # Half way through, remove the device node and let Windows find it again.
    if ($i -eq 20 -and -not $adapter) {
        $card = Get-Card
        if ($card) { pnputil.exe /remove-device $card.InstanceId }
        pnputil.exe /scan-devices | Out-Null
    }
}

$left = @(Get-ChildItem Cert:\LocalMachine\Root, Cert:\LocalMachine\TrustedPublisher |
    Where-Object { $_.Subject -eq $subject }).Count
Write-Host "Kalan deneme sertifikasi: $left"
if ($adapter) {
    Write-Host "Wi-Fi karti geri geldi (surucu dosyasi: $(Get-CardInf (Get-Card)))."
    Restore-Networks $adapter.InterfaceGuid
} else {
    Write-Host 'UYARI: Wi-Fi karti geri gelmedi. Bilgisayari yeniden baslatin.'
    Write-Host 'Yine gelmezse Aygit Yoneticisi > Eylem > Donanim degisikliklerini tara.'
}

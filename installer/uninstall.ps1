# Takes AXDrop off this PC: gives the Wi-Fi card back to its own driver, removes
# the driver, the trust in the certificate it was signed with, the firewall
# rules, the startup task, the Start Menu entry and the files. What was received
# stays where it was stored. -RemoveData also deletes the app's settings and logs.
# -DryRun says what would be done and changes nothing. -Yes asks no questions.
#
# Based on the uninstaller of winawdl (https://github.com/raph559/winawdl, MIT
# licence, copyright (c) 2026 Raphael Richaud), changed for the Intel AX201.
param([switch]$Yes, [switch]$DryRun, [switch]$RemoveData)
$ErrorActionPreference = 'Stop'
# A 32-bit program that starts this is shown the 32-bit Program Files and no
# pnputil, so it carries on in the 64-bit PowerShell.
if (-not [Environment]::Is64BitProcess -and [Environment]::Is64BitOperatingSystem) {
  $native = Join-Path $env:SystemRoot 'Sysnative\WindowsPowerShell\v1.0\powershell.exe'
  $again = @($PSBoundParameters.Keys | ForEach-Object { "-$_" })
  & $native -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath @again
  exit $LASTEXITCODE
}
# Started from the folder it removes, it would hold that folder open.
Set-Location $env:SystemRoot
[Environment]::CurrentDirectory = $env:SystemRoot

$Target        = Join-Path $env:ProgramFiles 'AXDrop'
$HardwareId    = 'PCI\VEN_8086&DEV_43F0'
$InfName       = 'axprobe.inf'
$CertSubject   = 'CN=axprobe driver (signed on this PC)'
$TrustStores   = 'Root', 'TrustedPublisher'
$FirewallGroup = 'AXDrop AirDrop'
$UninstallKey  = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\AXDrop'
$Shortcut      = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\AXDrop.lnk'
$DataFolder    = Join-Path $env:ProgramData 'axdrop'
$Data          = (Join-Path $env:LOCALAPPDATA 'axdrop'), $DataFolder
$GrantMarker   = Join-Path $DataFolder 'granted-lock-memory.txt'
$AdminsSid     = '*S-1-5-32-544'
$GiveBackFlag  = '--give-wifi-back'
$LogFolder     = Join-Path $DataFolder 'logs'
$StartupTask   = 'AXDrop Wi-Fi'
$ServiceTask   = 'AXDrop Service'
$StopSignal    = 'Global\axdrop-service-stop'
$RunKey        = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'

function Step([string]$what, [scriptblock]$do) {
  if ($DryRun) { "  would: $what"; return }
  "  $what"
  & $do
}

function Get-CardDriver {
  $card = Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like "$HardwareId*" } | Select-Object -First 1
  if (-not $card) { return 'not found' }
  $inf = (Get-PnpDeviceProperty -InstanceId $card.InstanceId -KeyName DEVPKEY_Device_DriverInfPath).Data
  "$($card.FriendlyName), driver package $inf"
}

function Get-PublishedPackages {
  $store = [xml](pnputil /enum-drivers /format xml | Out-String)
  $store.PnpUtil.Driver | Where-Object { $_.OriginalName -eq $InfName } | ForEach-Object { $_.DriverName }
}

# Takes the Administrators group off the "Lock pages in memory" line again.
function Remove-LockMemoryRight {
  $work = Join-Path $env:TEMP ('axdrop-policy-' + [guid]::NewGuid().ToString('N'))
  New-Item -ItemType Directory $work | Out-Null
  try {
    $cfg = Join-Path $work 'rights.inf'
    secedit /export /cfg $cfg /areas USER_RIGHTS | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'The local security policy could not be read.' }
    $out = New-Object System.Collections.Generic.List[string]
    $found = $false
    foreach ($line in (Get-Content $cfg)) {
      if ($line -match '^SeLockMemoryPrivilege\s*=\s*(.*)$') {
        $found = $true
        $who = @($Matches[1] -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ -and $_ -ne $AdminsSid })
        $out.Add('SeLockMemoryPrivilege = ' + ($who -join ','))
      } else {
        $out.Add($line)
      }
    }
    if (-not $found) { return }
    Set-Content $cfg $out -Encoding Unicode
    secedit /configure /db (Join-Path $work 'rights.sdb') /cfg $cfg /areas USER_RIGHTS | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'The local security policy could not be changed.' }
  } finally {
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
  }
}

if ($DryRun) { 'Dry run: nothing on this PC is changed.'; '' }
$me = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $DryRun -and -not $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'This needs administrator rights. Start uninstall.cmd, which asks Windows for them.'
}
$Programs = 'axdrop', 'awdld', 'fwboot', 'blewatch'
$running = [bool](Get-Process $Programs -ErrorAction SilentlyContinue)

"The Wi-Fi card now: $(Get-CardDriver)"
if ($running) { 'AXDrop is running, and will be closed first.' }
if (-not $Yes -and -not $DryRun -and (Read-Host 'Take AXDrop off this PC? (y/n)') -ne 'y') {
  'Nothing was changed.'
  exit 1
}

if ($running) {
  'The app'
  Step 'close it, and let it stop its radio' {
    # The background service gives Wi-Fi back when it is told to stop.
    try {
      $signal = [Threading.EventWaitHandle]::OpenExisting($StopSignal)
      [void]$signal.Set()
      $signal.Dispose()
    } catch { }
    foreach ($second in 1..40) {
      $service = Get-CimInstance Win32_Process -Filter "Name = 'axdrop.exe'" | Where-Object { $_.CommandLine -match '--service' }
      if (-not $service) { break }
      Start-Sleep -Seconds 1
    }
    # The copy that runs the radio stops both programs when the window's process ends.
    Get-CimInstance Win32_Process -Filter "Name = 'axdrop.exe'" |
      Where-Object { $_.CommandLine -notmatch '--radio' } |
      ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    foreach ($second in 1..15) {
      if (-not (Get-Process $Programs -ErrorAction SilentlyContinue)) { break }
      Start-Sleep -Seconds 1
    }
    Get-Process $Programs -ErrorAction SilentlyContinue | Stop-Process -Force
  }
}

'Wi-Fi'
Step 'give the Wi-Fi card back, if AXDrop''s driver has it' {
  # Removing the driver below gives it back too; this way says why, if it cannot.
  $app = Join-Path $Target 'axdrop.exe'
  if (Test-Path $app) {
    $giver = Start-Process $app -ArgumentList $GiveBackFlag -Wait -PassThru
    if ($giver.ExitCode -ne 0) {
      "  could not: $(Get-Content (Join-Path $LogFolder 'wifi.log') -Tail 1 -ErrorAction SilentlyContinue)"
    }
  }
}
Step 'remove the tasks and the sign-in start' {
  Unregister-ScheduledTask -TaskName $ServiceTask -Confirm:$false -ErrorAction SilentlyContinue
  Unregister-ScheduledTask -TaskName $StartupTask -Confirm:$false -ErrorAction SilentlyContinue
  Remove-ItemProperty $RunKey -Name 'AXDrop' -ErrorAction SilentlyContinue
}

'Driver'
Step 'remove it, so that Windows gives the card back to its own driver' {
  foreach ($package in Get-PublishedPackages) {
    pnputil /delete-driver $package /uninstall /force | Out-Null
  }
  pnputil /scan-devices | Out-Null
}
Step 'stop trusting the certificate it was signed with' {
  foreach ($store in $TrustStores) {
    Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object { $_.Subject -eq $CertSubject } | Remove-Item
  }
  # An install that was cut short may have left the key behind. Remove-Item
  # only knows -DeleteKey when it is given the certificate's path, not from a pipeline.
  Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $CertSubject } |
    ForEach-Object { Remove-Item "Cert:\CurrentUser\My\$($_.Thumbprint)" -DeleteKey }
}

if (Test-Path $GrantMarker) {
  'Memory'
  Step 'take the right "Lock pages in memory" away from the Administrators group again (AXDrop gave it)' {
    Remove-LockMemoryRight
    Remove-Item $GrantMarker -ErrorAction SilentlyContinue
  }
}

'Firewall'
Step 'remove the two rules' {
  Get-NetFirewallRule -Group $FirewallGroup -ErrorAction SilentlyContinue | Remove-NetFirewallRule
}

'Start Menu and files'
Step "remove the shortcut, the entry in the list of installed apps, and $Target" {
  Remove-Item $Shortcut -ErrorAction SilentlyContinue
  Remove-Item $UninstallKey -Recurse -ErrorAction SilentlyContinue
  if (Test-Path $Target) { Remove-Item $Target -Recurse -Force }
}
if ($RemoveData) {
  Step 'remove the app''s settings, its certificate and its logs' {
    $Data | Where-Object { Test-Path $_ } | ForEach-Object { Remove-Item $_ -Recurse -Force }
  }
}

''
if ($DryRun) { 'Dry run done: nothing was changed.'; exit 0 }
"The Wi-Fi card now: $(Get-CardDriver)"
'AXDrop is off this PC. Files it received are still where they were stored.'
if (-not $RemoveData) { "Its settings and logs are still in $($Data -join ' and ')." }
# uninstall.cmd runs a copy of this file, made outside the folder that was removed.

# Installs AXDrop from the folder this script is in: copies it to Program Files,
# fetches Intel's firmware for the Wi-Fi card, signs the driver with a
# certificate made on this PC, lets AirDrop through the firewall, adds the task
# that runs the background service at sign-in and the one that gives Wi-Fi back
# after a crash, starts the app at sign-in, and adds a Start Menu entry.
# uninstall.ps1 undoes all of it.
# -DryRun says what would be done and changes nothing. -Yes asks no questions.
#
# Based on the installer of winawdl (https://github.com/raph559/winawdl, MIT
# licence, copyright (c) 2026 Raphael Richaud), changed for the Intel AX201.
param([switch]$Yes, [switch]$DryRun)
$ErrorActionPreference = 'Stop'
# A 32-bit program that starts this is shown the 32-bit Program Files and no
# pnputil, so it carries on in the 64-bit PowerShell.
if (-not [Environment]::Is64BitProcess -and [Environment]::Is64BitOperatingSystem) {
  $native = Join-Path $env:SystemRoot 'Sysnative\WindowsPowerShell\v1.0\powershell.exe'
  $again = @($PSBoundParameters.Keys | ForEach-Object { "-$_" })
  & $native -NoProfile -ExecutionPolicy Bypass -File $PSCommandPath @again
  exit $LASTEXITCODE
}

$Source        = $PSScriptRoot
$Target        = Join-Path $env:ProgramFiles 'AXDrop'
$HardwareId    = 'PCI\VEN_8086&DEV_43F0'
# What the app runs to give the Wi-Fi card back, and where it says how that went.
$GiveBackFlag  = '--give-wifi-back'
$LogFolder     = Join-Path $env:ProgramData 'axdrop\logs'
$DataFolder    = Join-Path $env:ProgramData 'axdrop'
$GrantMarker   = Join-Path $DataFolder 'granted-lock-memory.txt'
$StartupTask   = 'AXDrop Wi-Fi'
# The background service (axdrop.exe --service); the app starts it by this name.
$ServiceTask   = 'AXDrop Service'
$StopSignal    = 'Global\axdrop-service-stop'
$RunKey        = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
# The name the app looks for in the driver store (WifiCard.Signer).
$CertSubject   = 'CN=axprobe driver (signed on this PC)'
$TrustStores   = 'Root', 'TrustedPublisher'
$FirewallGroup = 'AXDrop AirDrop'
$ReceiverPort  = 8771
$UninstallKey  = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\AXDrop'
$Shortcut      = Join-Path $env:ProgramData 'Microsoft\Windows\Start Menu\Programs\AXDrop.lnk'
# The oldest Windows the driver's INF accepts.
$OldestBuild   = 17134
# Intel's firmware for the card, from the linux-firmware project, and its checksum.
$FirmwareName  = 'iwlwifi-QuZ-a0-hr-b0-77.ucode'
$FirmwareUrl   = 'https://gitlab.com/kernel-firmware/linux-firmware/-/raw/main/intel/iwlwifi/' + $FirmwareName
$FirmwareHash  = '8F1B9BB98739A402D8414B7855B2C42256550EDE329D06947D0F431F538DDE77'
$AdminsSid     = '*S-1-5-32-544'

function Step([string]$what, [scriptblock]$do) {
  if ($DryRun) { "  would: $what"; return }
  "  $what"
  & $do
}

function Test-Administrator {
  $me = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
  $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Get-WifiCard {
  Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like "$HardwareId*" } | Select-Object -First 1
}

function Get-CardDriver {
  $card = Get-WifiCard
  if (-not $card) { return 'not found' }
  $inf = (Get-PnpDeviceProperty -InstanceId $card.InstanceId -KeyName DEVPKEY_Device_DriverInfPath).Data
  "$($card.FriendlyName), driver package $inf"
}

function Get-PythonVersion {
  # The Store's stand-in for python.exe answers on its error stream only, and
  # Windows PowerShell ends a script over that unless told to carry on.
  $ErrorActionPreference = 'Continue'
  foreach ($name in 'py', 'python') {
    $found = Get-Command $name -ErrorAction SilentlyContinue | Select-Object -First 1
    if (-not $found) { continue }
    $said = & $found.Source --version 2>$null
    if ("$said" -match 'Python (\d+)\.(\d+)') { return [version]"$($Matches[1]).$($Matches[2])" }
  }
}

# What has to be on the PC already, with the name winget knows each by.
function Get-Missing {
  $lacking = @()
  if (-not (Test-Path (Join-Path $env:ProgramFiles 'dotnet\shared\Microsoft.WindowsDesktop.App\10.*'))) {
    $lacking += @{ Name = '.NET Desktop Runtime 10, which the app runs on'; Id = 'Microsoft.DotNet.DesktopRuntime.10' }
  }
  $python = Get-PythonVersion
  if (-not $python -or $python -lt [version]'3.10') {
    $lacking += @{ Name = 'Python 3.10 or newer, which the AirDrop part runs on'; Id = 'Python.Python.3.14' }
  }
  $lacking
}

# Whether this account holds "Lock pages in memory" (the radio program needs it
# for the card's buffers). Only an elevated prompt is shown the right.
function Test-LockMemory {
  $whoami = Join-Path $env:SystemRoot 'System32\whoami.exe'
  ((& $whoami /priv | Out-String) -match 'SeLockMemoryPrivilege')
}

# The local security policy's list of who may lock pages in memory, as lines.
function Get-PolicyLines([string]$folder) {
  $cfg = Join-Path $folder 'rights.inf'
  secedit /export /cfg $cfg /areas USER_RIGHTS | Out-Null
  if ($LASTEXITCODE -ne 0) { throw 'The local security policy could not be read.' }
  ,@(Get-Content $cfg)
}

# Adds (or removes) the Administrators group on the "Lock pages in memory" line.
function Set-LockMemoryRight([bool]$grant) {
  $work = Join-Path $env:TEMP ('axdrop-policy-' + [guid]::NewGuid().ToString('N'))
  New-Item -ItemType Directory $work | Out-Null
  try {
    $lines = Get-PolicyLines $work
    $out = New-Object System.Collections.Generic.List[string]
    $done = $false
    foreach ($line in $lines) {
      if ($line -match '^SeLockMemoryPrivilege\s*=\s*(.*)$') {
        $who = @($Matches[1] -split ',' | ForEach-Object { $_.Trim() } | Where-Object { $_ })
        if ($grant -and ($who -notcontains $AdminsSid)) { $who += $AdminsSid }
        if (-not $grant) { $who = @($who | Where-Object { $_ -ne $AdminsSid }) }
        $done = $true
        $out.Add('SeLockMemoryPrivilege = ' + ($who -join ','))
      } else {
        $out.Add($line)
        if ($grant -and -not $done -and $line -match '^\[Privilege Rights\]') {
          $out.Add("SeLockMemoryPrivilege = $AdminsSid")
          $done = $true
        }
      }
    }
    if (-not $done) {
      if ($grant) { throw 'The local security policy has no list of rights to change.' }
      return
    }
    $cfg = Join-Path $work 'rights.inf'
    Set-Content $cfg $out -Encoding Unicode
    secedit /configure /db (Join-Path $work 'rights.sdb') /cfg $cfg /areas USER_RIGHTS | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'The local security policy could not be changed.' }
  } finally {
    Remove-Item $work -Recurse -Force -ErrorAction SilentlyContinue
  }
}

# Asks the service of an earlier install to give Wi-Fi back and end, then closes the app.
function Stop-Axdrop {
  try {
    $signal = [Threading.EventWaitHandle]::OpenExisting($StopSignal)
    [void]$signal.Set()
    $signal.Dispose()
  } catch { }
  foreach ($second in 1..40) {
    $running = Get-CimInstance Win32_Process -Filter "Name = 'axdrop.exe'" | Where-Object { $_.CommandLine -match '--service' }
    if (-not $running) { break }
    Start-Sleep -Seconds 1
  }
  Stop-ScheduledTask -TaskName $ServiceTask -ErrorAction SilentlyContinue
  Get-Process axdrop -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
  Start-Sleep -Seconds 1
}

$Version = (Get-Content (Join-Path $Source 'VERSION') -TotalCount 1).Trim()
"AXDrop $Version"
if ($DryRun) { 'Dry run: nothing on this PC is changed.' }
''

if (-not $DryRun -and -not (Test-Administrator)) {
  throw 'This needs administrator rights. Start install.cmd, which asks Windows for them.'
}
if (-not [Environment]::Is64BitOperatingSystem -or [Environment]::OSVersion.Version.Build -lt $OldestBuild) {
  throw "AXDrop needs 64-bit Windows 10, build $OldestBuild, or newer."
}
if (-not (Get-WifiCard)) {
  "No Intel AX201 Wi-Fi card ($HardwareId) was found in this PC."
  'AXDrop drives that card and no other. Nothing was installed.'
  exit 1
}

$lacking = @(Get-Missing)
if ($lacking) {
  'Not on this PC yet:'
  $lacking | ForEach-Object { "  $($_.Name)" }
  $winget = Get-Command winget -ErrorAction SilentlyContinue
  if (-not $winget) {
    throw 'Install them, then start again.'
  }
  $lacking | ForEach-Object { "  winget install --id $($_.Id) -e" }
  if ($DryRun) {
    '  would: ask whether to run those now'
  } elseif ($Yes -or (Read-Host 'Run those now? Each asks for your agreement itself. (y/n)') -eq 'y') {
    foreach ($one in $lacking) {
      & $winget.Source install --id $one.Id -e
    }
    if (@(Get-Missing)) { throw 'Something is still missing. Install it, then start again.' }
  } else {
    throw 'Install them, then start again.'
  }
  ''
}

$needsRight = (Test-Administrator) -and -not (Test-LockMemory)

'This will:'
"  copy AXDrop to $Target"
'  give Wi-Fi back, if an earlier AXDrop has the Wi-Fi card'
"  download Intel's firmware for the card ($FirmwareName) and check it"
'  make a certificate on this PC, sign the driver with it, add the certificate to this'
'    PC''s trusted roots and trusted publishers, then delete its private key for good'
if ($needsRight) {
  '  give the Administrators group the right "Lock pages in memory" in the local security'
  '    policy: the radio program needs it for the card''s buffers. You sign out and in once after.'
}
"  let AirDrop through Windows Firewall, from link-local addresses only (TCP $ReceiverPort, UDP 5353)"
'  add a task that runs AXDrop''s background service at sign-in, with administrator rights'
'    (it takes the Wi-Fi card for AirDrop and gives it back), and start the app at sign-in'
'  add a task that gives Wi-Fi back when Windows starts or someone signs in, if AXDrop'
'    still has the card then'
'  add AXDrop to the Start Menu and to the list of installed apps'
''
'After this, AirDrop is ready whenever you are signed in. Windows keeps the Wi-Fi card and'
'your network, of any kind. When an iPhone near this PC opens AirDrop, AXDrop borrows the'
'card for that transfer and gives it back: the internet pauses for that time (about a'
'minute in the first tries). The switch in AXDrop turns it off.'
''
"The Wi-Fi card now: $(Get-CardDriver)"
''
if (-not $Yes -and -not $DryRun -and (Read-Host 'Go ahead? (y/n)') -ne 'y') {
  'Nothing was changed.'
  exit 1
}

if (Get-Process axdrop -ErrorAction SilentlyContinue) {
  Step 'close the AXDrop that is running (its Wi-Fi card goes back first)' { Stop-Axdrop }
}

'Files'
if ($Source.TrimEnd('\') -eq $Target) {
  '  already in place'
} else {
  Step "copy to $Target" {
    if (Test-Path $Target) {
      # The firmware stays: it is checked again below and is large to fetch twice.
      Get-ChildItem $Target -Force | Where-Object { $_.Name -ne 'firmware' } | Remove-Item -Recurse -Force
    }
    New-Item -ItemType Directory -Force $Target | Out-Null
    Get-ChildItem $Source -Force | Where-Object { $_.Name -ne 'firmware' } | Copy-Item -Destination $Target -Recurse -Force
  }
}

'Earlier install'
Step 'give Wi-Fi back, if AXDrop''s driver has the Wi-Fi card' {
  $giver = Start-Process (Join-Path $Target 'axdrop.exe') -ArgumentList $GiveBackFlag -Wait -PassThru
  if ($giver.ExitCode -ne 0) {
    $said = Get-Content (Join-Path $LogFolder 'wifi.log') -Tail 1 -ErrorAction SilentlyContinue
    throw "Wi-Fi could not be given back: $said"
  }
}

'Firmware'
$firmware = Join-Path $Target "firmware\$FirmwareName"
Step "put Intel's firmware in place and check it (SHA256 $($FirmwareHash.Substring(0, 12))...)" {
  New-Item -ItemType Directory -Force (Split-Path $firmware) | Out-Null
  if (-not ((Test-Path $firmware) -and (Get-FileHash $firmware -Algorithm SHA256).Hash -eq $FirmwareHash)) {
    $beside = Join-Path $Source "firmware\$FirmwareName"
    if ((Test-Path $beside) -and $beside -ne $firmware) {
      Copy-Item $beside $firmware -Force
    } else {
      [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
      Invoke-WebRequest -Uri $FirmwareUrl -OutFile "$firmware.part" -UseBasicParsing
      Move-Item "$firmware.part" $firmware -Force
    }
    $actual = (Get-FileHash $firmware -Algorithm SHA256).Hash
    if ($actual -ne $FirmwareHash) {
      Remove-Item $firmware
      throw "The firmware file is not the expected one (SHA256 $actual)."
    }
  }
}

'Driver'
$driver = Join-Path $Target 'driver'
$signed = 'axprobe.cat', 'axprobe.dll' | ForEach-Object { Join-Path $driver $_ }
Step 'remove the driver package of an earlier install' {
  # The card is back with its own driver by now; a package left here would be used again.
  $store = [xml](pnputil /enum-drivers /format xml | Out-String)
  foreach ($package in ($store.PnpUtil.Driver | Where-Object { $_.OriginalName -eq 'axprobe.inf' })) {
    pnputil /delete-driver $package.DriverName /uninstall /force | Out-Null
  }
}
Step 'forget the certificate of an earlier install' {
  foreach ($store in $TrustStores) {
    Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object { $_.Subject -eq $CertSubject } | Remove-Item
  }
}
Step 'make a certificate, trust it on this PC, and sign the driver with it' {
  $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $CertSubject `
            -CertStoreLocation Cert:\CurrentUser\My -KeyExportPolicy NonExportable `
            -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(10)
  try {
    $public = Join-Path $driver 'axdrop-signing.cer'
    Export-Certificate -Cert $cert -FilePath $public | Out-Null
    foreach ($store in $TrustStores) {
      Import-Certificate -FilePath $public -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
    }
    foreach ($file in $signed) {
      $result = Set-AuthenticodeSignature -FilePath $file -Certificate $cert -HashAlgorithm SHA256
      if ($result.Status -ne 'Valid') { throw "$file could not be signed: $($result.StatusMessage)" }
    }
  } finally {
    # Nothing else is ever signed with it, so what this PC now trusts can sign nothing more.
    Remove-Item "Cert:\CurrentUser\My\$($cert.Thumbprint)" -DeleteKey
  }
}

if ($needsRight) {
  'Memory'
  Step 'give the Administrators group "Lock pages in memory"' {
    Set-LockMemoryRight $true
    New-Item -ItemType Directory -Force $DataFolder | Out-Null
    Set-Content $GrantMarker 'AXDrop gave the Administrators group the right "Lock pages in memory". Uninstalling takes it away again.'
  }
}

'Firewall'
Step 'two inbound rules, for link-local addresses only' {
  Get-NetFirewallRule -Group $FirewallGroup -ErrorAction SilentlyContinue | Remove-NetFirewallRule
  $common = @{
    Group = $FirewallGroup; Direction = 'Inbound'; Action = 'Allow'; Profile = 'Any'
    RemoteAddress = 'fe80::/64'
  }
  New-NetFirewallRule @common -DisplayName 'AXDrop AirDrop receiver' -Protocol TCP -LocalPort $ReceiverPort | Out-Null
  New-NetFirewallRule @common -DisplayName 'AXDrop AirDrop discovery' -Protocol UDP -LocalPort 5353 | Out-Null
}

'Startup'
Step 'a task that gives Wi-Fi back when Windows starts, if AXDrop still has the card then' {
  # A restart or a crash with the radio on leaves the card with AXDrop's driver.
  $action = New-ScheduledTaskAction -Execute (Join-Path $Target 'axdrop.exe') -Argument $GiveBackFlag -WorkingDirectory $Target
  # Fast Startup powers on without a full start, which the startup trigger misses: signing in catches it.
  $when = (New-ScheduledTaskTrigger -AtStartup), (New-ScheduledTaskTrigger -AtLogOn)
  $who = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
  $how = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Minutes 2)
  Register-ScheduledTask -TaskName $StartupTask -TaskPath '\' -Action $action -Trigger $when -Principal $who `
    -Settings $how -Description 'Gives the Wi-Fi card back to Windows if AXDrop''s radio had it when the PC stopped.' -Force | Out-Null
}

'Background service'
Step 'a task that runs it at sign-in, which the app may also start without a permission prompt' {
  $me = [Security.Principal.WindowsIdentity]::GetCurrent()
  $action = New-ScheduledTaskAction -Execute (Join-Path $Target 'axdrop.exe') -Argument '--service' -WorkingDirectory $Target
  $when = New-ScheduledTaskTrigger -AtLogOn -User $me.Name
  $who = New-ScheduledTaskPrincipal -UserId $me.Name -LogonType Interactive -RunLevel Highest
  $how = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit ([TimeSpan]::Zero) `
    -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1) -MultipleInstances IgnoreNew -Priority 4
  Register-ScheduledTask -TaskName $ServiceTask -TaskPath '\' -Action $action -Trigger $when -Principal $who `
    -Settings $how -Description 'AXDrop: AirDrop beside the Wi-Fi connection. Takes the Wi-Fi card and gives it back.' -Force | Out-Null
  # Let this account start it from the (unelevated) app: read and run, nothing more.
  $scheduler = New-Object -ComObject Schedule.Service
  $scheduler.Connect()
  $task = $scheduler.GetFolder('\').GetTask($ServiceTask)
  $descriptor = $task.GetSecurityDescriptor(0xF)
  if ($descriptor -notmatch [regex]::Escape($me.User.Value)) {
    $task.SetSecurityDescriptor($descriptor + "(A;;GRGX;;;$($me.User.Value))", 0)
  }
}
Step 'start the app at sign-in, in the notification area (can be turned off in its settings)' {
  New-Item $RunKey -Force | Out-Null
  Set-ItemProperty $RunKey -Name 'AXDrop' -Value "`"$(Join-Path $Target 'axdrop.exe')`" --background"
}

'Start Menu'
Step 'a shortcut, and an entry in the list of installed apps' {
  $link = (New-Object -ComObject WScript.Shell).CreateShortcut($Shortcut)
  $link.TargetPath = Join-Path $Target 'axdrop.exe'
  $link.WorkingDirectory = $Target
  $link.Description = 'AirDrop with an iPhone, on Windows'
  $link.Save()
  New-Item $UninstallKey -Force | Out-Null
  $entry = @{
    DisplayName = 'AXDrop'; DisplayVersion = $Version; Publisher = 'AXDrop project'
    InstallLocation = $Target; DisplayIcon = (Join-Path $Target 'axdrop.exe')
    # Windows asks before it runs this, so the uninstaller does not ask again.
    UninstallString = "`"$(Join-Path $Target 'uninstall.cmd')`" /yes"
    URLInfoAbout = 'https://github.com/emreyaman1/ax201-userspace'
    InstallDate = Get-Date -Format 'yyyyMMdd'
  }
  foreach ($name in $entry.Keys) { Set-ItemProperty $UninstallKey -Name $name -Value $entry[$name] }
  foreach ($name in 'NoModify', 'NoRepair') { Set-ItemProperty $UninstallKey -Name $name -Value 1 -Type DWord }
  # The size the list of installed apps shows, in kilobytes.
  $bytes = (Get-ChildItem $Target -Recurse -File | Measure-Object Length -Sum).Sum
  Set-ItemProperty $UninstallKey -Name EstimatedSize -Value ([int][math]::Ceiling($bytes / 1KB)) -Type DWord
}

''
if ($DryRun) { 'Dry run done: nothing was changed.'; exit 0 }
"The Wi-Fi card now: $(Get-CardDriver)"
if ($needsRight) {
  'Sign out of Windows and sign in again once: only then does the new memory right count.'
}
if (-not $needsRight) {
  Step 'start the background service and open the app' {
    Start-ScheduledTask -TaskName $ServiceTask
    # Through Explorer, so that the app runs without administrator rights.
    Start-Process explorer.exe -ArgumentList "`"$Shortcut`""
  }
  'Installed. AXDrop is open and turns AirDrop on; from now on it starts by itself when you sign in.'
} else {
  'Installed. After you sign in again, AirDrop starts by itself.'
}
"To take it off again: `"$(Join-Path $Target 'uninstall.cmd')`", or Installed apps in Settings."

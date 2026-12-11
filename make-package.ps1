# Builds everything and puts it together in %USERPROFILE%\axdrop-dist\AXDrop, the
# folder installer\install.cmd installs from (and that can be zipped as it is).
# Changes nothing else on the system. Needs what build.ps1 needs (Visual Studio
# Build Tools with the Windows Driver Kit, which also provides Inf2Cat), the
# .NET 10 SDK, and the AWDL daemon built by build-awdld.ps1.
$ErrorActionPreference = 'Stop'
$version = (Get-Content "$PSScriptRoot\VERSION" -TotalCount 1).Trim()
# Not under AppData: packaged apps get a private, redirected copy of it that an
# elevated window outside the package cannot see.
$dist = Join-Path $env:USERPROFILE 'axdrop-dist'
$out = Join-Path $dist 'AXDrop'
$built = Join-Path $env:USERPROFILE 'axprobe-build'
$awdl = Join-Path $env:USERPROFILE 'awdl-build\winawdl\build\awdl'

# A dotnet that has the version 10 SDK (one with only the runtime cannot build).
$dotnet = @((Get-Command dotnet -ErrorAction SilentlyContinue).Source, (Join-Path $env:USERPROFILE 'dotnet-sdk\dotnet.exe')) |
    Where-Object { $_ -and (Test-Path $_) -and ((& $_ --list-sdks 2>$null) -match '^10\.') } | Select-Object -First 1
if (-not $dotnet) { throw 'The .NET 10 SDK was not found.' }
foreach ($file in "$awdl\awdld.exe", "$awdl\wintun.dll") {
    if (-not (Test-Path $file)) { throw "$file is missing: run build-awdld.ps1 first." }
}
$inf2cat = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x86\Inf2Cat.exe" -ErrorAction SilentlyContinue |
    Sort-Object FullName | Select-Object -Last 1
if (-not $inf2cat) { throw 'Inf2Cat (part of the Windows Driver Kit) was not found.' }

# 1. The driver and the radio program.
& "$PSScriptRoot\build.ps1"
if ($LASTEXITCODE -ne 0) { throw 'build.ps1 failed.' }

# 2. The driver's catalog. It is made here, from the unsigned files; the installer
#    signs the catalog and the DLL on the user's PC with a certificate made there.
$cat = Join-Path $dist 'catalog'
if (Test-Path $cat) { Remove-Item $cat -Recurse -Force }
New-Item -ItemType Directory -Force $cat | Out-Null
Copy-Item "$built\package\*" $cat
& $inf2cat.FullName "/driver:$cat" /os:10_RS4_X64 /uselocaltime
if ($LASTEXITCODE -ne 0 -or -not (Test-Path "$cat\axprobe.cat")) { throw 'Inf2Cat failed.' }

# 3. The app.
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory -Force $out | Out-Null
$env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
& $dotnet publish "$PSScriptRoot\app\axdrop.csproj" -c Release -o $out --nologo
if ($LASTEXITCODE -ne 0) { throw 'dotnet publish failed.' }
Remove-Item "$out\*.pdb" -ErrorAction SilentlyContinue

# 4. Everything else, in the layout the app looks for.
New-Item -ItemType Directory -Force "$out\airdrop", "$out\scripts", "$out\awdl", "$out\radio", "$out\driver" | Out-Null
Copy-Item "$PSScriptRoot\airdrop\*.py", "$PSScriptRoot\airdrop\LICENSE" "$out\airdrop"
# The sender wakes receivers with this Bluetooth beacon; it looks for it next to the airdrop folder.
Copy-Item "$PSScriptRoot\scripts\airdrop-beacon.ps1" "$out\scripts"
Copy-Item "$awdl\awdld.exe", "$awdl\wintun.dll" "$out\awdl"
Copy-Item "$PSScriptRoot\build-awdld.ps1" "$out\awdl"
Copy-Item "$built\fwboot.exe", "$built\blewatch.exe" "$out\radio"
Copy-Item "$cat\axprobe.dll", "$cat\axprobe.inf", "$cat\axprobe.cat" "$out\driver"
Copy-Item "$PSScriptRoot\installer\install.cmd", "$PSScriptRoot\installer\install.ps1", `
    "$PSScriptRoot\installer\uninstall.cmd", "$PSScriptRoot\installer\uninstall.ps1" $out
Copy-Item "$PSScriptRoot\VERSION", "$PSScriptRoot\LICENSE", "$PSScriptRoot\THIRD_PARTY_NOTICES.md" $out
@'
awdld.exe is the AWDL daemon of winawdl (https://github.com/raph559/winawdl),
built from commit 0db7031589dc2bca03c0893db341176376962047 with OWL, and
licensed under the GNU GPL version 3 (see airdrop\LICENSE for the MIT part and
the licence texts at the sources). Its source is there; build-awdld.ps1 in this
folder rebuilds it from that revision. wintun.dll is Wintun 0.14.1 by WireGuard LLC,
unchanged, signed by them.
'@ | Set-Content "$out\awdl\SOURCE.txt"

Write-Host "Package OK: $out (version $version)"

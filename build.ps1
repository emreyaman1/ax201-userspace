# Compiles the driver and the reader. Changes nothing on the system.
$ErrorActionPreference = 'Stop'
# Build in a short path: MSBuild fails on paths longer than 260 characters.
# Not under AppData: packaged apps get a private, redirected copy of it that
# an elevated window outside the package cannot see.
$out = Join-Path $env:USERPROFILE 'axprobe-build'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
if (-not $vs) { throw 'Visual Studio Build Tools not found.' }
# vcvars64.bat looks for vswhere on the PATH and complains on stderr when it is not there.
$env:PATH = "$(Split-Path $vswhere);$env:PATH"

if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory -Force "$out\src", "$out\package" | Out-Null
Copy-Item "$PSScriptRoot\src\*" "$out\src"

# The 64-bit MSBuild: WDK 26100 ships no 32-bit InfVerif.dll.
& "$vs\MSBuild\Current\Bin\amd64\MSBuild.exe" "$out\src\axprobe.vcxproj" /nologo /v:minimal `
    /p:Configuration=Release /p:Platform=x64 "/p:OutDir=$out\bin/" "/p:IntDir=$out\obj/"
if ($LASTEXITCODE -ne 0) { throw 'Driver build failed.' }

# A batch file avoids PowerShell 5.1 mangling the nested quotes.
@"
@echo off
call "$vs\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "$out\src"
cl /nologo /W4 /WX /MT axread.c /Fe:"$out\axread.exe" cfgmgr32.lib || exit /b 1
cl /nologo /W4 /WX /MT memtest.c /Fe:"$out\memtest.exe" advapi32.lib onecore.lib || exit /b 1
cl /nologo /W4 /WX /MT fwinfo.c /Fe:"$out\fwinfo.exe" || exit /b 1
cl /nologo /W4 /WX /MT fwboot.c /Fe:"$out\fwboot.exe" /Fm:"$out\fwboot.map" cfgmgr32.lib advapi32.lib onecore.lib winmm.lib iphlpapi.lib ws2_32.lib bcrypt.lib wlanapi.lib || exit /b 1
cl /nologo /W4 /WX /MT eaplogin.c /Fe:"$out\eaplogin.exe" wlanapi.lib iphlpapi.lib ws2_32.lib bcrypt.lib user32.lib || exit /b 1
cl /nologo /W4 /WX /MT /EHsc /std:c++17 blewatch.cpp /Fe:"$out\blewatch.exe" windowsapp.lib || exit /b 1
"@ | Set-Content "$out\reader.cmd" -Encoding Default
cmd.exe /c "$out\reader.cmd"
if ($LASTEXITCODE -ne 0) { throw 'Reader build failed.' }

$dll = Get-ChildItem "$out\bin" -Recurse -Filter axprobe.dll | Select-Object -First 1
$inf = Get-ChildItem "$out\bin" -Recurse -Filter axprobe.inf | Select-Object -First 1
if (-not $dll -or -not $inf) { throw 'Build output is incomplete.' }
Copy-Item $dll.FullName, $inf.FullName "$out\package"
Write-Host "Build OK: $out"

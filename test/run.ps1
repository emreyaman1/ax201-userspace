# Builds and runs the tests that need no hardware: the C tests of the frame,
# network, WPA2 and link code. Changes nothing on the system; output goes to a
# folder in TEMP. With -Name only the tests whose file name matches are run.
param([string]$Name = '*')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$out = Join-Path $env:TEMP 'axprobe-tests'
New-Item -ItemType Directory -Force $out | Out-Null
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -property installationPath
if (-not $vs) { throw 'Visual Studio Build Tools not found.' }
$env:PATH = "$(Split-Path $vswhere);$env:PATH"

$tests = Get-ChildItem $PSScriptRoot -Filter '*_test.c' | Where-Object { $_.BaseName -like $Name }
$lines = @('@echo off', "call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul", "cd /d `"$out`"")
foreach ($test in $tests) {
    $lines += "cl /nologo /W4 /WX /I `"$root\src`" `"$($test.FullName)`" /Fe:`"$out\$($test.BaseName).exe`" /link bcrypt.lib || exit /b 1"
}
$cmd = Join-Path $out 'build.cmd'
$lines | Set-Content $cmd -Encoding Default
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) { throw 'A test did not build.' }

$failed = 0
foreach ($test in $tests) {
    Write-Host "--- $($test.BaseName)"
    & "$out\$($test.BaseName).exe"
    if ($LASTEXITCODE -ne 0) { $failed++ }
}
if ($failed -ne 0) { throw "$failed test program(s) failed." }
Write-Host 'All C tests passed.'

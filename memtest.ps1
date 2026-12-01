# Step 2a: run the memory test elevated. Touches neither Wi-Fi nor settings.
$ErrorActionPreference = 'Stop'
$admin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    ).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    Start-Process powershell.exe -Verb RunAs -ArgumentList `
        "-NoProfile -NoExit -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    return
}
$exe = Join-Path $env:USERPROFILE 'axprobe-build\memtest.exe'
if (-not (Test-Path $exe)) { throw "Eksik dosya: $exe (once build.ps1 calistirin)" }
& $exe | Tee-Object -FilePath "$PSScriptRoot\sonuc-bellek.txt"

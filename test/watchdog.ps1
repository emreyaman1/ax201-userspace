# The dead-man switch of hwtest.ps1, run by it in a hidden window: if the test has
# not written its flag file within -Minutes (it hung, or its window was closed),
# the programs holding the card are ended and restore.ps1 gives Wi-Fi back.
param([Parameter(Mandatory)][string]$Flag, [Parameter(Mandatory)][string]$Restore, [int]$Minutes = 20)
Start-Sleep -Seconds ($Minutes * 60)
if (-not (Test-Path $Flag)) {
    Get-Process fwboot, awdld, blewatch -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 2
    & $Restore
}

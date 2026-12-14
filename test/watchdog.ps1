# The dead-man switch of hwtest.ps1, run by it in a hidden window: if the test has
# not written its flag file within -Minutes (it hung, or its window was closed),
# the programs holding the card are ended and restore.ps1 gives Wi-Fi back. It
# ends as soon as the flag appears, so that it never acts on a later test.
param([Parameter(Mandatory)][string]$Flag, [Parameter(Mandatory)][string]$Restore, [int]$Minutes = 20)
$until = (Get-Date).AddMinutes($Minutes)
while ((Get-Date) -lt $until) {
    if (Test-Path $Flag) { return }
    Start-Sleep -Seconds 5
}
if (-not (Test-Path $Flag)) {
    Get-Process fwboot, awdld, blewatch -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 2
    & $Restore
}

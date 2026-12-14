# After the card was with another driver, Windows takes it for a new one, without
# the saved Wi-Fi networks. Their files (one folder per adapter) are copied to the
# new adapter under the same names: a saved school sign-in belongs to that name,
# so nothing has to be typed again. Dot-sourced by restore.ps1 (administrator).
$profileRoot = "$env:ProgramData\Microsoft\Wlansvc\Profiles\Interfaces"
# The adapter the card had before it was taken, written by whoever takes it.
$adapterNote = Join-Path $env:USERPROFILE 'axprobe-flags\wifi-adapter.txt'

# The folder to copy from for the adapter $Now, or nothing: the one noted before
# the card was taken; without a note, only an adapter with hardly any network
# gets those of the most recently used one.
function Find-NetworkSource([string]$Root, [string]$Now, [string]$Noted) {
    if ($Noted -eq $Now) { return }
    if ($Noted -and (Test-Path "$Root\$Noted\*.xml")) { return $Noted }
    if (@(Get-ChildItem "$Root\$Now" -Filter *.xml -ErrorAction SilentlyContinue).Count -gt 1) { return }
    Get-ChildItem $Root -Directory |
        Where-Object { $_.Name -ne $Now -and (Test-Path "$($_.FullName)\*.xml") } |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1 -ExpandProperty Name
}

# Copies what the adapter lacks; returns how many files were copied.
function Copy-Networks([string]$Root, [string]$From, [string]$To) {
    New-Item -ItemType Directory -Force "$Root\$To" | Out-Null
    $copied = 0
    foreach ($file in Get-ChildItem "$Root\$From" -Filter *.xml) {
        if (-not (Test-Path "$Root\$To\$($file.Name)")) {
            Copy-Item $file.FullName "$Root\$To\$($file.Name)"
            $copied++
        }
    }
    return $copied
}

function Restore-Networks([string]$Guid) {
    $noted = $null
    if (Test-Path $adapterNote) { $noted = "$(Get-Content $adapterNote -TotalCount 1)".Trim() }
    $source = Find-NetworkSource $profileRoot $Guid $noted
    if ($source) {
        $copied = Copy-Networks $profileRoot $source $Guid
        if ($copied -gt 0) {
            Restart-Service WlanSvc -Force    # it reads the files when it starts
            Write-Host "Kayitli Wi-Fi aglari yeni karta tasindi: $copied"
        }
    }
    Remove-Item $adapterNote -ErrorAction SilentlyContinue
}

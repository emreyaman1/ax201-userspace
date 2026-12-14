# After the card was with another driver, Windows takes it for a new one, without
# the saved Wi-Fi networks. Windows lists a network only when it has both its file
# (one folder per adapter) and the adapter's registry records naming it: both are
# copied under the same names, so a saved school sign-in still matches and nothing
# is typed again. Dot-sourced by restore.ps1 and hwtest.ps1 (administrator).
$profileRoot = "$env:ProgramData\Microsoft\Wlansvc\Profiles\Interfaces"
$recordRoot = 'HKLM:\SOFTWARE\Microsoft\WlanSvc\Interfaces'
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

# The ids the adapter's records list.
function Get-Listed([string]$Records, [string]$Adapter) {
    if (Test-Path -LiteralPath "$Records\$Adapter") {
        @((Get-ItemProperty -LiteralPath "$Records\$Adapter").ProfileList) | Where-Object { $_ }
    }
}

# Lists for $To what it lacks of $From's networks; returns how many. The Wi-Fi
# service must be stopped. reg.exe copies, because Copy-Item asks to write to
# the source and is refused.
function Copy-Records([string]$Records, [string]$Root, [string]$From, [string]$To) {
    function Read-Name([string]$File) {
        if (Test-Path -LiteralPath $File) { ([xml](Get-Content -LiteralPath $File -Raw)).WLANProfile.name }
    }
    $list = New-Object System.Collections.Generic.List[string]
    foreach ($id in @(Get-Listed $Records $To)) { $list.Add($id) }
    $names = @($list | ForEach-Object { Read-Name "$Root\$To\$_.xml" })
    $added = 0
    $top = $null
    if ($list.Count) { $top = (Get-ItemProperty -LiteralPath "$Records\$To\Profiles\$($list[0])").ProfileIndex }
    foreach ($id in @(Get-Listed $Records $From)) {
        if ($list -contains $id -or -not (Test-Path -LiteralPath "$Records\$From\Profiles\$id")) { continue }
        $name = Read-Name "$Root\$From\$id.xml"
        if (-not $name -or $names -ccontains $name) { continue }
        if (-not (Test-Path -LiteralPath "$Root\$To\$id.xml")) {
            New-Item -ItemType Directory -Force "$Root\$To" | Out-Null
            Copy-Item -LiteralPath "$Root\$From\$id.xml" "$Root\$To\$id.xml"
        }
        $source = "$Records\$From\Profiles\$id" -replace '^(HK..):', '$1'
        $target = "$Records\$To\Profiles\$id" -replace '^(HK..):', '$1'
        reg.exe copy $source $target /s /f | Out-Null
        if ($null -eq $top) { $top = (Get-ItemProperty -LiteralPath "$Records\$From\Profiles\$id").ProfileIndex }
        # The higher the number, the sooner Windows tries the network.
        Set-ItemProperty -LiteralPath "$Records\$To\Profiles\$id" -Name ProfileIndex -Value ([int]($top - $list.Count)) -Type DWord
        $list.Add($id)
        $added++
    }
    if ($added) {
        Set-ItemProperty -LiteralPath "$Records\$To" -Name ProfileList -Value ([string[]]$list.ToArray()) -Type MultiString
    }
    return $added
}

function Restore-Networks([string]$Guid) {
    $noted = $null
    if (Test-Path $adapterNote) { $noted = "$(Get-Content $adapterNote -TotalCount 1)".Trim() }
    $source = Find-NetworkSource $profileRoot $Guid $noted
    if ($source) {
        # The service writes its records itself and reads them when it starts.
        Stop-Service WlanSvc -Force
        try { $copied = Copy-Records $recordRoot $profileRoot $source $Guid }
        finally { Start-Service WlanSvc }
        if ($copied -gt 0) { Write-Host "Kayitli Wi-Fi aglari yeni karta tasindi: $copied" }
    }
    Remove-Item $adapterNote -ErrorAction SilentlyContinue
}

# Downloads Intel's AX201 (QuZ + HR) firmware from the linux-firmware project
# into .\firmware and checks it. The file is Intel's, redistributable under the
# terms in linux-firmware's LICENCE.iwlwifi_firmware; this repository does not
# include it.
$ErrorActionPreference = 'Stop'
$name = 'iwlwifi-QuZ-a0-hr-b0-77.ucode'
$url = 'https://gitlab.com/kernel-firmware/linux-firmware/-/raw/main/intel/iwlwifi/' + $name
$expected = '8F1B9BB98739A402D8414B7855B2C42256550EDE329D06947D0F431F538DDE77'
$target = Join-Path $PSScriptRoot "firmware\$name"

New-Item -ItemType Directory -Force (Split-Path $target) | Out-Null
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Invoke-WebRequest -Uri $url -OutFile "$target.part" -UseBasicParsing
$actual = (Get-FileHash "$target.part" -Algorithm SHA256).Hash
if ($actual -ne $expected) {
    Remove-Item "$target.part"
    throw "Indirilen dosya beklenen dosya degil (SHA256 $actual)."
}
Move-Item "$target.part" $target -Force
Write-Host "Firmware hazir: $target"

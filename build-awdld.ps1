# Builds winawdl's AWDL daemon (awdld) in %USERPROFILE%\awdl-build. It is GPL
# code and is not part of this repository: this script only fetches it, at a
# fixed revision, applies our one change (patches\), and compiles it into a
# program that runs next to ours.
#
# Downloads (about 265 MB, mostly the compiler), each checked against a hash:
#   - winawdl and OWL source, from GitHub (git, fixed revision)
#   - MinGW-w64 GCC, WinLibs build, from GitHub
#   - Wintun 0.14.1, from wintun.net (also checked for WireGuard LLC's signature)
# Nothing is installed system-wide.
$ErrorActionPreference = 'Stop'

$root = Join-Path $env:USERPROFILE 'awdl-build'
$revision = '0db7031589dc2bca03c0893db341176376962047'
$mingwUrl = 'https://github.com/brechtsanders/winlibs_mingw/releases/download/16.2.0posix-23.1.3-14.0.0-ucrt-r3/winlibs-x86_64-posix-seh-gcc-16.2.0-mingw-w64ucrt-14.0.0-r3.zip'
$mingwHash = '3C69305081E4A647144339A936244FCF7D3D9E558319E1AD7BE2CD2886D4B6A1'
$wintunUrl = 'https://www.wintun.net/builds/wintun-0.14.1.zip'
$wintunHash = '07C256185D6EE3652E09FA55C0B673E2624B565E02C4B9091C79CA7D2F24EF51'
$cmake = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'

function Get-Checked($url, $file, $hash) {
    if (-not (Test-Path $file) -or (Get-FileHash $file -Algorithm SHA256).Hash -ne $hash) {
        # curl resumes an interrupted download; Invoke-WebRequest would not.
        & curl.exe -sSfL -C - --retry 8 --retry-delay 3 --retry-all-errors -o $file $url
    }
    if ((Get-FileHash $file -Algorithm SHA256).Hash -ne $hash) { throw "Unexpected hash for $url" }
}

New-Item -ItemType Directory -Force $root, "$root\mingw-dl", "$root\wintun-dl" | Out-Null

# Source
$repo = "$root\winawdl"
if (-not (Test-Path $repo)) { git clone -q https://github.com/raph559/winawdl.git $repo }
git -C $repo checkout -q $revision
git -C $repo submodule update --init -q upstream/owl
git -C "$repo\upstream\owl" submodule update --init -q radiotap
# Our change to OWL's daemon (sharing the radio with a station), on a clean copy.
git -C "$repo\upstream\owl" checkout -q -- daemon/core.c
git -C "$repo\upstream\owl" apply "$PSScriptRoot\patches\awdld-share-radio.patch"
if ($LASTEXITCODE -ne 0) { throw 'patches\awdld-share-radio.patch did not apply' }

# Compiler
Get-Checked $mingwUrl "$root\mingw-dl\winlibs.zip" $mingwHash
if (-not (Test-Path "$root\mingw\mingw64\bin\gcc.exe")) {
    New-Item -ItemType Directory -Force "$root\mingw" | Out-Null
    & "$env:SystemRoot\System32\tar.exe" -xf "$root\mingw-dl\winlibs.zip" -C "$root\mingw"
}

# Wintun
Get-Checked $wintunUrl "$root\wintun-dl\wintun.zip" $wintunHash
$tmp = "$root\wintun-x"
if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }
Expand-Archive "$root\wintun-dl\wintun.zip" -DestinationPath $tmp
$signature = Get-AuthenticodeSignature "$tmp\wintun\bin\amd64\wintun.dll"
if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'O=WireGuard LLC') {
    throw "wintun.dll is not validly signed by WireGuard LLC: $($signature.Status)"
}
New-Item -ItemType Directory -Force "$repo\deps\wintun" | Out-Null
Copy-Item "$tmp\wintun\bin\amd64\wintun.dll", "$tmp\wintun\LICENSE.txt" "$repo\deps\wintun" -Force

# Build
$mingw = "$root\mingw\mingw64\bin"
$env:PATH = "$mingw;$env:PATH"
$build = "$repo\build\awdl"
& $cmake -S "$repo\awdl" -B $build -G 'MinGW Makefiles' "-DCMAKE_C_COMPILER=$mingw\gcc.exe" `
    "-DCMAKE_MAKE_PROGRAM=$mingw\mingw32-make.exe" -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed' }
& $cmake --build $build
if ($LASTEXITCODE -ne 0) { throw 'build failed' }
Copy-Item "$repo\deps\wintun\wintun.dll" $build -Force
Write-Host "awdld: $build\awdld.exe"

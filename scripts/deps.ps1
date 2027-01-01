$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$deps = Join-Path $root '.deps'
New-Item -ItemType Directory -Force $deps | Out-Null
function Get-Archive([string]$Name, [string]$Url, [string]$Hash, [string]$Target, [string]$Check) {
    $path = Join-Path $deps $Name
    if (!(Test-Path $path) -or (Get-FileHash $path).Hash -ne $Hash) {
        & curl.exe --fail --location --retry 2 --silent --show-error $Url -o "$path.partial"
        if ($LASTEXITCODE -ne 0 -or (Get-FileHash "$path.partial").Hash -ne $Hash) { throw "Download or checksum failed for $Name" }
        Move-Item -LiteralPath "$path.partial" -Destination $path -Force
    }
    $dest = Join-Path $deps $Target
    if (!(Test-Path (Join-Path $dest $Check))) {
        New-Item -ItemType Directory -Force $dest | Out-Null
        & tar.exe -xf $path -C $dest
        if ($LASTEXITCODE -ne 0) { throw "Extraction failed for $Name" }
    }
}
$qt = 'https://mirrors.ustc.edu.cn/qtproject/online/qtsdkrepository/windows_x86/desktop/qt6_683/qt6_683'
$suffix = '-Windows-Windows_11_23H2-MSVC2022-Windows-Windows_11_23H2-X86_64.7z'
Get-Archive "qtbase$suffix" "$qt/qt.qt6.683.win64_msvc2022_64/6.8.3-0-202503201308qtbase$suffix" '41688269fac0565db956c66d9eecae777d16197e0c02cd81b88640c1f5d73d3f' '.' 'bin/Qt6Core.dll'
Get-Archive "qtwebsockets$suffix" "$qt/qt.qt6.683.addons.qtwebsockets.win64_msvc2022_64/6.8.3-0-202503201308qtwebsockets$suffix" 'b38bd17e47554c17bf5e85fb087e54c394128e70769f206381247097894ebdbf' '.' 'bin/Qt6WebSockets.dll'
Get-Archive 'brotli.tgz' 'https://codeload.github.com/google/brotli/tar.gz/refs/tags/v1.1.0' 'e720a6ca29428b803f4ad165371771f5398faba397edf6778837a18599ea13ff' '.' 'brotli-1.1.0/c/dec/decode.c'
Get-Archive 'qr.tgz' 'https://codeload.github.com/nayuki/QR-Code-generator/tar.gz/refs/tags/v1.8.0' '2ec0a4d33d6f521c942eeaf473d42d5fe139abcfa57d2beffe10c5cf7d34ae60' '.' 'QR-Code-generator-1.8.0/cpp/qrcodegen.cpp'
Get-Archive 'inno.nupkg' 'https://api.nuget.org/v3-flatcontainer/tools.innosetup/6.6.1/tools.innosetup.6.6.1.nupkg' '9c994256f6fb3ed7f28e9637b97a3a328c2a3d1d5ba57537ac6b7dcc414ddbe2' 'inno' 'tools/ISCC.exe'
$mediaHash=(Get-Content -LiteralPath "$PSScriptRoot/media.sha256" -Raw).Trim()
$bundle=Join-Path $root 'vendor/win64-media.7z'
if($mediaHash -notmatch '^[0-9a-f]{64}$' -or (Get-FileHash -LiteralPath $bundle).Hash -ne $mediaHash){ throw 'Media bundle checksum mismatch' }
$media=Join-Path $deps "media-$mediaHash"
if(!(Test-Path -LiteralPath "$media/verified")){
    New-Item -Type Directory -Path $media -Force | Out-Null
    & tar.exe -xf $bundle -C $media
    if($LASTEXITCODE){ throw 'Media bundle extraction failed' }
    [IO.File]::WriteAllText("$media/verified",$mediaHash)
}

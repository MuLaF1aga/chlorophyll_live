param([string]$OutputDirectory)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
$deps=Join-Path $root '.deps'
$msys=Join-Path $deps 'msys64'
if(!$OutputDirectory){$OutputDirectory=Join-Path $root ('build/rebuilt-media-'+[guid]::NewGuid().ToString('N'))}
New-Item -ItemType Directory -Force $deps|Out-Null
function Get-Verified($Path,$URL,$Hash){
    if((Test-Path -LiteralPath $Path) -and (Get-FileHash -LiteralPath $Path).Hash -eq $Hash){return}
    & curl.exe --fail --location --silent --show-error --retry 2 $URL -o "$Path.partial"
    if($LASTEXITCODE -or (Get-FileHash -LiteralPath "$Path.partial").Hash -ne $Hash){
        throw "Download or checksum failed: $URL"
    }
    Move-Item -LiteralPath "$Path.partial" -Destination $Path -Force
}
function Get-Source($Name,$URL,$Hash,$Check){
    $archive=Join-Path $deps $Name
    Get-Verified $archive $URL $Hash
    if(!(Test-Path -LiteralPath (Join-Path $deps $Check))){
        & tar.exe -xf $archive -C $deps
        if($LASTEXITCODE){throw "Could not extract $Name"}
    }
}
Get-Source 'ffmpeg.tar.xz' 'https://ffmpeg.org/releases/ffmpeg-7.1.tar.xz' '40973d44970dbc83ef302b0609f2e74982be2d85916dd2ee7472d30678a7abe6' 'ffmpeg-7.1/configure'
Get-Source 'mpv-v0.40.0.tar.gz' 'https://codeload.github.com/mpv-player/mpv/tar.gz/refs/tags/v0.40.0' '10a0f4654f62140a6dd4d380dcf0bbdbdcf6e697556863dc499c296182f081a3' 'mpv-0.40.0/meson.build'
Get-Source 'libplacebo-v7.349.0.tar.gz' 'https://codeload.github.com/haasn/libplacebo/tar.gz/refs/tags/v7.349.0' '627e32439a0b3d2b90368ead7e919f470ee7446c87cc0f7841bbe319b23aa8b1' 'libplacebo-7.349.0/meson.build'
$baseArchive=Join-Path $deps 'msys2-base.sfx.exe'
Get-Verified $baseArchive 'https://repo.msys2.org/distrib/x86_64/msys2-base-x86_64-20261120.sfx.exe' '4f6dadfdb2c9be5fc1938e30b635cb72bb4344c35e8b6fd225bc3250fcab5897'
if(!(Test-Path "$msys/usr/bin/bash.exe")){
    & $baseArchive -y "-o$deps"
    if($LASTEXITCODE){throw 'Could not unpack MSYS2'}
}
$pkgs=foreach($line in Get-Content "$PSScriptRoot/media-packages.lock"){
    $hash,$path=$line -split '  ',2
    $name=Split-Path $path -Leaf
    $local=Join-Path "$msys/var/cache/pacman/pkg" $name
    Get-Verified $local "https://repo.msys2.org/$path" $hash
    "/var/cache/pacman/pkg/$name"
}
$initialPath=$env:Path
$initialSystem=$env:MSYSTEM
Push-Location $root
try{
    $env:MSYSTEM='UCRT64'
    $env:Path="$msys/ucrt64/bin;$msys/usr/bin;$initialPath"
    & "$msys/usr/bin/bash.exe" -lc 'true'
    if($LASTEXITCODE){throw 'MSYS2 initialization failed'}
    & "$msys/usr/bin/pacman.exe" -U --needed --noconfirm @pkgs
    if($LASTEXITCODE){throw 'Could not install locked build packages into the local toolchain'}
    foreach($patch in Get-ChildItem "$PSScriptRoot/mpv-*.patch" | Sort-Object Name){
        & git -C "$deps/mpv-0.40.0" apply --reverse --check $patch.FullName 2>$null
        if($LASTEXITCODE){
            & git -C "$deps/mpv-0.40.0" apply $patch.FullName
            if($LASTEXITCODE){throw "Failed to apply $($patch.Name)"}
        }
    }
    & "$msys/usr/bin/bash.exe" scripts/media-stack.sh all
    if($LASTEXITCODE){throw 'Media compilation failed'}
    & "$PSScriptRoot/stage-media.ps1" -Destination $OutputDirectory
} finally {
    $env:Path=$initialPath
    $env:MSYSTEM=$initialSystem
    Pop-Location
}

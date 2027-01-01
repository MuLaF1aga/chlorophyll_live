param([Parameter(Mandatory)][string]$Destination)
$ErrorActionPreference='Stop'
$root=Split-Path $PSScriptRoot -Parent
$deps=Join-Path $root '.deps'
$prefix=Join-Path $deps 'media-stack'
$msys=Join-Path $deps 'msys64'
$toolsRoot=Join-Path $msys 'ucrt64'
$dump=Join-Path $toolsRoot 'bin/objdump.exe'
$dest=[IO.Path]::GetFullPath($Destination)
if(Test-Path -LiteralPath $dest){throw "Media staging directory already exists: $dest"}
$bin=New-Item -Type Directory -Path "$dest/bin" -Force
$license=New-Item -Type Directory -Path "$dest/licenses" -Force
$include=New-Item -Type Directory -Path "$dest/include" -Force
$queue=[Collections.Generic.Queue[string]]::new()
$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$packages=[Collections.Generic.HashSet[string]]::new()
$queue.Enqueue('libmpv-2.dll')
$queue.Enqueue('avformat-61.dll')
$queue.Enqueue('libEGL.dll')
$queue.Enqueue('libGLESv2.dll')
$packageMap=@{}
foreach($db in Get-ChildItem "$msys/var/lib/pacman/local" -Directory -Filter 'mingw-w64-ucrt-x86_64-*'){
    foreach($line in Get-Content -LiteralPath "$($db.FullName)/files"){
        if($line -match '^ucrt64/bin/([^/]+\.dll)$'){ $packageMap[$Matches[1]]=$db }
    }
}
while($queue.Count){
    $name=$queue.Dequeue()
    if(!$seen.Add($name)){continue}
    $source=Join-Path $prefix "bin/$name"
    if(!(Test-Path -LiteralPath $source)){
        $source=Join-Path $toolsRoot "bin/$name"
        if(!(Test-Path -LiteralPath $source)){
            if($name -match '^(api-ms-|ext-ms-)' -or (Test-Path -LiteralPath "$env:SystemRoot/System32/$name")){continue}
            throw "Missing media runtime dependency: $name"
        }
        $owner=$packageMap[$name]
        if(!$owner){throw "Unidentified package for $name"}
        [void]$packages.Add($owner.FullName)
    }
    Copy-Item -LiteralPath $source -Destination $bin
    $imports=& $dump -p $source
    if($LASTEXITCODE){throw "PE import inspection failed for $source"}
    foreach($line in $imports){
        if($line -match 'DLL Name:\s+(\S+)'){ $queue.Enqueue($Matches[1]) }
    }
}
foreach($name in 'mpv','libavformat','libavcodec','libavutil'){
    Copy-Item -LiteralPath "$prefix/include/$name" -Destination $include -Recurse
}
foreach($name in 'EGL','KHR'){
    Copy-Item -LiteralPath "$toolsRoot/include/$name" -Destination $include -Recurse
}
Copy-Item -LiteralPath "$deps/mpv-0.40.0/Copyright" -Destination "$license/mpv-Copyright.txt"
Copy-Item -LiteralPath "$deps/mpv-0.40.0/LICENSE.LGPL" -Destination "$license/mpv-LGPL.txt"
Copy-Item -LiteralPath "$deps/libplacebo-7.349.0/LICENSE" -Destination "$license/libplacebo-LGPL.txt"
Copy-Item -LiteralPath "$deps/ffmpeg-7.1/COPYING.LGPLv2.1" -Destination "$license/FFmpeg-LGPL.txt"
Copy-Item -LiteralPath "$root/licenses/libass-ISC.txt" -Destination $license
foreach($name in 'glad','fast_float'){
    $path=Join-Path $toolsRoot "share/licenses/$name"
    New-Item -Type Directory -Path "$license/packages" -Force|Out-Null
    Copy-Item -LiteralPath $path -Destination "$license/packages" -Recurse
}
Copy-Item "$PSScriptRoot/mpv-*.patch" -Destination $license
Copy-Item -LiteralPath "$PSScriptRoot/media-stack.sh","$PSScriptRoot/media-packages.lock" -Destination $license
$sources=[Collections.Generic.List[string]]::new()
$sources.Add('mpv v0.40.0 https://github.com/mpv-player/mpv/tree/v0.40.0')
$sources.Add('FFmpeg n7.1 https://ffmpeg.org/releases/ffmpeg-7.1.tar.xz')
$sources.Add('libplacebo v7.349.0 https://github.com/haasn/libplacebo/tree/v7.349.0')
$sources.Add('Upstream MSYS2 package recipes https://github.com/msys2/MINGW-packages')
foreach($pkg in $packages | Sort-Object){
    $desc=Get-Content -LiteralPath "$pkg/desc" -Raw
    $pkgName=[regex]::Match($desc,'(?m)^%NAME%\r?\n([^\r\n]+)').Groups[1].Value
    $version=[regex]::Match($desc,'(?m)^%VERSION%\r?\n([^\r\n]+)').Groups[1].Value
    $url=[regex]::Match($desc,'(?m)^%URL%\r?\n([^\r\n]+)').Groups[1].Value
    $sources.Add("$pkgName $version $url")
    foreach($entry in Get-Content -LiteralPath "$pkg/files"){
        if($entry -notmatch '^ucrt64/share/licenses/(.+[^/])$'){continue}
        $file=Join-Path "$license/packages" $Matches[1]
        New-Item -Type Directory -Path (Split-Path $file) -Force|Out-Null
        Copy-Item -LiteralPath "$msys/$entry" -Destination $file
    }
}
[IO.File]::WriteAllLines("$license/MEDIA-SOURCES.txt",$sources)
Get-ChildItem -LiteralPath $bin | Sort-Object Name | Select-Object Name,Length

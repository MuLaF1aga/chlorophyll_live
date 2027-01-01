param([ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version='1.0.0',[ValidateSet('x64')][string]$Arch='x64',[string]$SignCertThumbprint='')
$ErrorActionPreference='Stop'
. "$PSScriptRoot/release-files.ps1"
$root = Split-Path $PSScriptRoot -Parent
$dist = Join-Path $root 'dist'
$scratch = Join-Path $dist ('stage-'+[guid]::NewGuid().ToString('N'))
Assert-ReleaseDirectories $dist
Push-Location $root
try {
    & "$PSScriptRoot/deps.ps1"
    & "$PSScriptRoot/compile.cmd"
    if ($LASTEXITCODE -ne 0) { throw 'Compilation failed' }
    $stage=Join-Path $scratch 'portable'
    $licenses=Join-Path $stage 'THIRD_PARTY_LICENSES'
    New-Item -Type Directory -Force $licenses | Out-Null
    $mediaHash=(Get-Content "$PSScriptRoot/media.sha256" -Raw).Trim()
    $media=Join-Path $root ".deps/media-$mediaHash"
    Copy-Item build/release/chlorophyLive.exe -Destination $stage
    Copy-Item -LiteralPath LICENSE -Destination "$stage/LICENSE.txt"
    Copy-Item "$media/bin/*.dll" -Destination $stage
    Copy-Item "$media/licenses/*" -Destination $licenses -Recurse
    foreach ($module in 'Core','Gui','Widgets','Network','WebSockets','Sql') {
        Copy-Item ".deps/bin/Qt6$module.dll" $stage
    }
    foreach ($plugin in 'platforms/qwindows.dll','tls/qschannelbackend.dll','sqldrivers/qsqlite.dll','imageformats/qjpeg.dll','imageformats/qgif.dll') {
        $folder=Join-Path $stage (Split-Path $plugin)
        New-Item -Type Directory -Force $folder | Out-Null
        Copy-Item ".deps/plugins/$plugin" $folder
    }
    $vs=& "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $crt=Get-ChildItem "$vs/VC/Redist/MSVC" -Directory | Where-Object Name -Match '^14\.' | Sort-Object Name -Descending | Select-Object -First 1
    $crtDir=Get-ChildItem "$($crt.FullName)/x64" -Directory -Filter '*.CRT' | Select-Object -First 1
    Copy-Item "$($crtDir.FullName)/*.dll" $stage
    Copy-Item licenses/* $licenses -Recurse
    Copy-Item .deps/sbom/qtbase-6.8.3.spdx,.deps/sbom/qtwebsockets-6.8.3.spdx,.deps/brotli-1.1.0/LICENSE -Destination $licenses
    $installedBytes=(Get-ChildItem -LiteralPath $stage -Recurse -File|Measure-Object Length -Sum).Sum
    if($installedBytes -gt 105000000){throw "Installed files exceed 105 MB: $installedBytes bytes"}
    $sign={param($file) if($SignCertThumbprint){& signtool sign /sha1 $SignCertThumbprint /fd SHA256 $file;if($LASTEXITCODE){throw 'Signing failed'}}}
    & $sign "$stage/chlorophyLive.exe"
    & .deps/inno/tools/ISCC.exe "/DStage=$stage" "/DRelease=$scratch" "/DAppVersion=$Version" scripts/installer.iss
    if($LASTEXITCODE){throw 'Installer compilation failed'}
    $setup=Join-Path $scratch "chlorophyLive-$Version-win64-setup.exe"
    & $sign $setup
    if((Get-Item -LiteralPath $setup).Length -gt 42000000){throw 'Installer exceeds 42 MB'}
    [IO.File]::WriteAllBytes((Join-Path $stage 'portable.flag'),[byte[]]@())
    $portable=Join-Path $scratch "chlorophyLive-$Version-win64-portable.zip"
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory($stage,$portable,[IO.Compression.CompressionLevel]::Optimal,$false)
    $symbols=Join-Path $scratch "chlorophyLive-$Version-win64-symbols.7z"
    Push-Location build/release
    try {
        & cmake -E tar cf $symbols --format=7zip -- chlorophyLive.pdb
        if($LASTEXITCODE){throw 'Symbol archive failed'}
    } finally {Pop-Location}
    $hashes=foreach($f in $portable,$setup){"$((Get-FileHash $f).Hash.ToLower())  $([IO.Path]::GetFileName($f))"}
    $manifest=Join-Path $scratch 'SHA256SUMS.txt'
    [IO.File]::WriteAllLines($manifest,[string[]]$hashes)
    Publish-ReleaseFiles -Dist $dist -Version $Version -Stage $stage -Packages $portable,$setup -Manifest $manifest -Symbols $symbols
} finally {
    Pop-Location
    if (Test-Path -LiteralPath $scratch) {
        $resolved=(Resolve-Path -LiteralPath $scratch).Path
        if ((Split-Path $resolved -Parent) -eq (Resolve-Path -LiteralPath $dist).Path -and (Split-Path $resolved -Leaf) -match '^stage-[a-f0-9]{32}$') {
            Remove-Item -LiteralPath $resolved -Recurse -Force
        }
    }
}

#requires -Version 7.0
$ErrorActionPreference = 'Stop'
$project = Split-Path $PSScriptRoot -Parent
$build = Join-Path $project 'build'
$fixture = Join-Path $build ('release-test-' + [guid]::NewGuid().ToString('N'))
$dist = Join-Path $fixture 'dist'
$scripts = Join-Path $fixture 'scripts'

function Publish-TestPackage([string]$Version, [string[]]$Libraries) {
    $stage = Join-Path $fixture ('stage-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $stage | Out-Null
    Set-Content -LiteralPath "$stage/chlorophyLive.exe","$stage/portable.flag" -Value $Version
    foreach ($name in $Libraries) { Set-Content -LiteralPath "$stage/$name" -Value 'original' }
    $prefix = "$fixture/chlorophyLive-$Version-win64"
    $zip = "$prefix-portable.zip"
    $setup = "$prefix-setup.exe"
    $symbols = "$prefix-symbols.7z"
    $manifest = "$fixture/SHA256SUMS.txt"
    [IO.Compression.ZipFile]::CreateFromDirectory($stage, $zip)
    Set-Content -LiteralPath $setup,$symbols -Value $Version
    Get-FileHash -LiteralPath $zip,$setup | ForEach-Object {
        "$($_.Hash.ToLower())  $(Split-Path $_.Path -Leaf)"
    } | Set-Content -LiteralPath $manifest
    Publish-ReleaseFiles -Dist $dist -Version $Version -Stage $stage -Packages $zip,$setup -Manifest $manifest -Symbols $symbols | Out-Null
}

try {
    New-Item -ItemType Directory -Path $scripts | Out-Null
    Copy-Item -LiteralPath "$project/scripts/release-files.ps1","$project/scripts/verify-release.ps1" -Destination $scripts
    . "$scripts/release-files.ps1"
    Publish-TestPackage '1.0.0' @('retired.dll','modified.dll','shared.dll')
    New-Item -ItemType Directory -Path "$dist/portable/data" | Out-Null
    $keep = @(
        'portable/data/BiliLiveDesk.exe', 'portable/data/config.toml', 'portable/custom.dll',
        'portable/modified.dll', 'portable/BiliLiveDesk.exe.bak', 'portable/notes.tmp',
        'release/chlorophyLive-1.0.0-win64-backup.zip', 'symbols/other.7z'
    )
    $stale = @(
        'portable/BiliLiveDesk.exe', 'portable/BiliLiveDesk.exe~RF5d39e01.TMP', 'portable/chlorophyLive.exe~RF12345678.TMP',
        'release/BiliLiveDesk-1.0.0-win64-setup.exe', 'release/BiliLiveDesk-1.0.0-win64-portable.zip',
        'symbols/BiliLiveDesk-1.0.0-win64-symbols.7z'
    )
    foreach ($name in $keep + $stale) { Set-Content -LiteralPath "$dist/$name" -Value 'personal' }
    try {
        & "$scripts/verify-release.ps1" | Out-Null
        throw 'Verification accepted stale files'
    } catch {
        if ($_.Exception.Message -notlike 'Obsolete release files:*') { throw }
    }

    Publish-TestPackage '1.2.3' @('shared.dll','temporary.dll')
    Publish-TestPackage '1.2.3' @('shared.dll')
    foreach ($name in $stale + @('portable/retired.dll','portable/temporary.dll',
        'release/chlorophyLive-1.0.0-win64-setup.exe','release/chlorophyLive-1.0.0-win64-portable.zip',
        'symbols/chlorophyLive-1.0.0-win64-symbols.7z')) {
        if (Test-Path -LiteralPath "$dist/$name") { throw "Stale file remains: $name" }
    }
    foreach ($name in $keep) {
        if ((Get-Content -LiteralPath "$dist/$name") -cne 'personal') { throw "User file changed: $name" }
    }
    if (!(Test-Path -LiteralPath "$dist/symbols/chlorophyLive-1.2.3-win64-symbols.7z")) { throw 'Missing current symbols' }
    & "$scripts/verify-release.ps1" -Version '1.2.3' | Out-Null
    Set-Content -LiteralPath "$dist/release/SHA256SUMS.txt" -Value "$('0' * 64)  chlorophyLive-1.2.3-win64-portable.zip"
    Publish-TestPackage '1.2.3' @()
    if (!(Test-Path -LiteralPath "$dist/portable/shared.dll")) { throw 'Removed DLL without a verified baseline' }
    New-Item -ItemType Directory -Path "$fixture/unsafe/data" | Out-Null
    Set-Content -LiteralPath "$fixture/unsafe/data/config.toml" -Value 'unsafe'
    try {
        Publish-ReleaseFiles -Dist $dist -Version '1.2.3' -Stage "$fixture/unsafe"
        throw 'Accepted a release containing user data'
    } catch {
        if ($_.Exception.Message -notlike 'Refusing to publish portable user data*') { throw }
    }
    if ((Get-Content -LiteralPath "$dist/portable/data/config.toml") -cne 'personal') { throw 'Overwrote user data' }
    Write-Host 'Release cleanup checks passed.'
} finally {
    if ((Test-Path -LiteralPath $fixture) -and (Split-Path (Resolve-Path -LiteralPath $fixture).Path -Parent) -eq (Resolve-Path -LiteralPath $build).Path) {
        Remove-Item -LiteralPath $fixture -Recurse -Force
    }
}

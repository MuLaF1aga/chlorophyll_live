# Only inspect the output directories themselves. Never walk portable/data or user subdirectories.
function Assert-ReleaseDirectories([string]$Dist) {
    foreach ($path in $Dist, "$Dist/portable", "$Dist/release", "$Dist/symbols") {
        if (!(Test-Path -LiteralPath $path)) { continue }
        if ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Refusing to follow a redirected release directory: $path"
        }
    }
}

function Get-ObsoleteReleaseFile([string]$Dist, [string]$Version) {
    $prefix = '^(?:BiliLiveDesk|chlorophyLive)-[0-9]+\.[0-9]+\.[0-9]+-win64-'
    $current = "chlorophyLive-$Version-win64-*"
    $patterns = @{
        portable = '^(?:BiliLiveDesk\.exe|(?:BiliLiveDesk|chlorophyLive)\.exe~RF[0-9a-f]{1,8}\.tmp)$'
        release = $prefix + '(?:portable\.zip|setup\.exe)$'
        symbols = $prefix + 'symbols\.7z$'
    }
    foreach ($folder in $patterns.Keys) {
        $dir = Join-Path $Dist $folder
        if (!(Test-Path -LiteralPath $dir)) { continue }
        foreach ($file in Get-ChildItem -LiteralPath $dir -File -Force -Attributes !ReparsePoint) {
            if ($file.Name -match $patterns[$folder] -and $file.Name -notlike $current) {
                $file
            }
        }
    }
}

# The previous ZIP identifies deployed binaries even when a dependency changes name.
# A missing or untrusted baseline must never cause user files to be removed.
function Get-RetiredPortableBinary([string]$Dist, [string]$Stage) {
    $manifest = Join-Path $Dist 'release/SHA256SUMS.txt'
    if (!(Test-Path -LiteralPath $manifest -PathType Leaf)) { return }
    foreach ($line in Get-Content -LiteralPath $manifest) {
        if ($line -notmatch '^([a-f0-9]{64})  (chlorophyLive-[0-9]+\.[0-9]+\.[0-9]+-win64-portable\.zip)$') { continue }
        $path = Join-Path $Dist "release/$($Matches[2])"
        if (!(Test-Path -LiteralPath $path -PathType Leaf) -or (Get-FileHash -LiteralPath $path).Hash -ne $Matches[1]) {
            Write-Warning "Previous ZIP missing or checksum mismatch. Skipping binary comparison: $path"
            return
        }
        $archive = [IO.Compression.ZipFile]::OpenRead($path)
        try {
            foreach ($entry in $archive.Entries) {
                $name = $entry.FullName
                if ($name -notmatch '^[a-z0-9_.+-]+\.(dll|exe)$' -or (Test-Path -LiteralPath (Join-Path $Stage $name))) { continue }
                $old = Join-Path $Dist "portable/$name"
                if (!(Test-Path -LiteralPath $old -PathType Leaf)) { continue }
                $file = Get-Item -LiteralPath $old -Force
                if (($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -or $file.Length -ne $entry.Length) { continue }
                $stream = $entry.Open()
                try {
                    if ((Get-FileHash -InputStream $stream).Hash -eq (Get-FileHash -LiteralPath $old).Hash) { $file }
                } finally { $stream.Dispose() }
            }
        } finally { $archive.Dispose() }
        return
    }
}

function Publish-ReleaseFiles(
    [string]$Dist, [string]$Version, [string]$Stage,
    [string[]]$Packages, [string]$Manifest, [string]$Symbols
) {
    Assert-ReleaseDirectories $Dist
    if (Test-Path -LiteralPath (Join-Path $Stage 'data')) { throw 'Refusing to publish portable user data' }
    $unpacked = Join-Path $Dist 'portable'
    $release = Join-Path $Dist 'release'
    $pdb = Join-Path $Dist 'symbols'
    New-Item -Type Directory -Force $unpacked,$release,$pdb | Out-Null

    # Read the previous release before replacing its ZIP and checksums.
    $retired = @(Get-RetiredPortableBinary $Dist $Stage)
    foreach ($source in Get-ChildItem -LiteralPath $Stage -Recurse -File) {
        $relative = [IO.Path]::GetRelativePath($Stage, $source.FullName)
        $dest = Join-Path $unpacked $relative
        New-Item -Type Directory -Force (Split-Path $dest) | Out-Null
        if (!(Test-Path -LiteralPath $dest) -or (Get-FileHash -LiteralPath $dest).Hash -ne (Get-FileHash -LiteralPath $source.FullName).Hash) {
            Copy-Item -LiteralPath $source.FullName -Destination $dest -Force
        }
    }
    Move-Item -LiteralPath $Symbols -Destination $pdb -Force
    $published = Move-Item -LiteralPath $Packages -Destination $release -Force -PassThru
    Move-Item -LiteralPath $Manifest -Destination $release -Force

    # Remove our prior OpenGL deployment only if it matches the pinned Qt files.
    foreach ($name in 'Qt6OpenGL.dll','Qt6OpenGLWidgets.dll') {
        $old = Join-Path $unpacked $name
        $pinned = Join-Path $PSScriptRoot "../.deps/bin/$name"
        if ((Test-Path -LiteralPath (Join-Path $Stage $name)) -or !(Test-Path -LiteralPath $pinned -PathType Leaf)) { continue }
        if (!(Test-Path -LiteralPath $old -PathType Leaf)) { continue }
        $file = Get-Item -LiteralPath $old -Force
        if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { continue }
        if ((Get-FileHash -LiteralPath $old).Hash -eq (Get-FileHash -LiteralPath $pinned).Hash) { $retired += $file }
    }
    $obsolete = $retired + @(Get-ObsoleteReleaseFile $Dist $Version)
    foreach ($file in $obsolete | Sort-Object FullName -Unique) {
        Remove-Item -LiteralPath $file.FullName
        Write-Host "Removed obsolete file: $([IO.Path]::GetRelativePath($Dist,$file.FullName))"
    }
    $published | Select-Object Name,Length
}

param(
    [ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version = '1.0.0',
    [string]$OutputDirectory,
    [switch]$CheckInstaller,
    [switch]$CheckStartup
)
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/release-files.ps1"
$root = Split-Path $PSScriptRoot -Parent
$dist = Join-Path $root 'dist'
Assert-ReleaseDirectories $dist
$obsolete = @(Get-ObsoleteReleaseFile $dist $Version)
if ($obsolete.Count) { throw "Obsolete release files: $($obsolete.FullName -join ', ')" }
$release = Join-Path $root 'dist/release'
$portable = Join-Path $root 'dist/portable'
if (!$OutputDirectory) {
    $OutputDirectory = Join-Path $root ('build/package-check-' + [guid]::NewGuid().ToString('N'))
}
$dest = [IO.Path]::GetFullPath($OutputDirectory)
if (Test-Path -LiteralPath $dest) { throw "Output directory already exists: $dest" }
$out = New-Item -ItemType Directory -Path $dest
$zip = Get-Item (Join-Path $release "chlorophyLive-$Version-win64-portable.zip")
$setup = Get-Item (Join-Path $release "chlorophyLive-$Version-win64-setup.exe")
$manifest = Get-Content (Join-Path $release 'SHA256SUMS.txt')
foreach ($file in $zip, $setup) {
    $hash = (Get-FileHash -LiteralPath $file.FullName).Hash.ToLower()
    if ("$hash  $($file.Name)" -cnotin $manifest) { throw "Manifest mismatch for $($file.Name)" }
}
$unpacked = Join-Path $out.FullName 'portable'
[IO.Compression.ZipFile]::ExtractToDirectory($zip.FullName, $unpacked)
if (!(Test-Path (Join-Path $unpacked 'chlorophyLive.exe')) -or !(Test-Path (Join-Path $unpacked 'portable.flag'))) {
    throw 'Missing portable entry point or portable marker'
}
$files = @(Get-ChildItem -LiteralPath $unpacked -Recurse -File)
foreach ($file in $files) {
    $name = [IO.Path]::GetRelativePath($unpacked, $file.FullName)
    if ($name -match '^(data|auth|cache)[\\/]' -or $file.Extension -in '.dpapi', '.pdb') {
        throw "Unexpected personal data or debug file in archive: $name"
    }
    $installed = Join-Path $portable $name
    if ((Get-FileHash -LiteralPath $file.FullName).Hash -ne (Get-FileHash -LiteralPath $installed).Hash) {
        throw "Portable binary mismatch: $name"
    }
}
$report = [ordered]@{
    files = $files.Count
    unpacked_bytes = ($files | Measure-Object -Property Length -Sum).Sum
    zip_bytes = $zip.Length
    setup_bytes = $setup.Length
    zip_sha256 = (Get-FileHash $zip.FullName).Hash.ToLower()
    setup_sha256 = (Get-FileHash $setup.FullName).Hash.ToLower()
}
if ($CheckStartup) {
    $exe = Join-Path $unpacked 'chlorophyLive.exe'
    $start = [Diagnostics.ProcessStartInfo]::new($exe)
    $start.UseShellExecute = $false
    # MainWindowHandle ignores hidden windows. Keep the player minimized during the check.
    $start.WindowStyle = 'Minimized'
    $report.startup = @(foreach ($run in 1..4) {
        $timer = [Diagnostics.Stopwatch]::StartNew()
        $process = [Diagnostics.Process]::Start($start)
        try {
            while (!$process.HasExited -and $timer.ElapsedMilliseconds -lt 10000) {
                $process.Refresh()
                if ($process.MainWindowHandle -ne [IntPtr]::Zero) { break }
                [Threading.Thread]::Sleep(2)
            }
            $windowTime = $timer.ElapsedMilliseconds
            if ($process.MainWindowHandle -eq [IntPtr]::Zero) { throw 'Player did not display its main window' }
            Start-Sleep -Milliseconds 1000
            $process.Refresh()
            if ($process.MainWindowTitle -cne 'chlorophyLive') {
                throw "Unexpected player window title: $($process.MainWindowTitle)"
            }
            $memory = $process.WorkingSet64
            if ($run -eq 4) {
                $second = Start-Process $exe -ArgumentList 'bililive://room/22908869' -WindowStyle Hidden -Wait -PassThru
                if ($second.ExitCode) { throw "Second instance failed: $($second.ExitCode)" }
                Start-Sleep -Seconds 4
                # Opening the video surface can recreate the native window.
                $process.Refresh()
            }
            if (!$process.CloseMainWindow()) { throw "Could not close the player window on run $run" }
            if (!$process.WaitForExit(10000) -or $process.ExitCode) { throw "Clean exit failed on run $run" }
            [ordered]@{ run = $run; window_ms = $windowTime; idle_ws = $memory; exit = $process.ExitCode }
        } finally {
            if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
            $process.Dispose()
        }
    })
}
if ($CheckInstaller) {
    $key = 'HKCU:/Software/Microsoft/Windows/CurrentVersion/Uninstall/chlorophyLive_is1'
    if (Test-Path $key) {
        $report.installer_skipped = 'An existing installation is registered for this user'
    } else {
        $install = Join-Path $dest 'installed'
        $flags = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/NOICONS')
        $p = Start-Process $setup.FullName -ArgumentList ($flags + "/DIR=`"$install`"") -WindowStyle Hidden -Wait -PassThru
        if ($p.ExitCode) { throw "Installation failed: $($p.ExitCode)" }
        try {
            $displayName = Get-ItemPropertyValue -LiteralPath $key -Name DisplayName
            if ($displayName -cnotmatch '^chlorophyLive( |$)') { throw "Unexpected installed name: $displayName" }
            $actual = Get-FileHash (Join-Path $install 'chlorophyLive.exe')
            $expected = Get-FileHash (Join-Path $unpacked 'chlorophyLive.exe')
            if ($actual.Hash -ne $expected.Hash -or (Test-Path (Join-Path $install 'portable.flag'))) {
                throw 'Installed files differ from the expected package'
            }
        } finally {
            $u = Start-Process (Join-Path $install 'unins000.exe') -ArgumentList $flags -WindowStyle Hidden -Wait -PassThru
            if ($u.ExitCode -or (Test-Path $key) -or (Test-Path (Join-Path $install 'chlorophyLive.exe'))) {
                throw 'Uninstall did not remove the registered test installation'
            }
        }
        $report.install_exit = $p.ExitCode
        $report.uninstall_exit = $u.ExitCode
    }
}
$report | ConvertTo-Json -Depth 4 | Tee-Object -FilePath (Join-Path $dest 'verification.json')

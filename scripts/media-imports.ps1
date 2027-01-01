$ErrorActionPreference='Stop'
$deps=Join-Path (Split-Path $PSScriptRoot -Parent) '.deps'
$hash=(Get-Content "$PSScriptRoot/media.sha256" -Raw).Trim()
$bin=Join-Path $deps "media-$hash/bin"
foreach($name in 'libmpv-2','libEGL','avformat-61','avcodec-61','avutil-59'){
    $dll=Join-Path $bin "$name.dll"
    $definition=Join-Path $deps "$name.def"
    $library=Join-Path $deps "$name.lib"
    $stamp=Join-Path $deps "$name.source-sha256"
    if((Test-Path $library) -and (Test-Path $stamp) -and (Get-Content $stamp -Raw).Trim() -eq $hash){continue}
    $symbols=& dumpbin /nologo /exports $dll | ForEach-Object {
        if($_ -match '^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]+\s+(\w+)'){ $Matches[1] }
    }
    if($LASTEXITCODE -or !$symbols){throw "Could not read exports from $dll"}
    @("LIBRARY $name.dll",'EXPORTS')+$symbols | Set-Content -Encoding ascii $definition
    & lib /nologo "/def:$definition" /machine:x64 "/out:$library"
    if($LASTEXITCODE){throw "Import library failed for $name"}
    [IO.File]::WriteAllText($stamp,$hash)
}

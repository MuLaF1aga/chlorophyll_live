#requires -Version 7.0
param(
    [Parameter(Mandatory, Position=0)][ValidateSet('start', 'land')][string]$Action,
    [Parameter(Mandatory, Position=1)][ValidatePattern('^[a-z0-9][a-z0-9-]{0,47}$', Options='None')][string]$Task
)
$ErrorActionPreference = 'Stop'

function Invoke-TaskGit {
    & git @args
    if ($LASTEXITCODE -ne 0) { throw "Git 命令失败：git $args" }
}

$common = Invoke-TaskGit -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir
$root = Split-Path -Parent $common
$tree = Join-Path $root ".worktrees/$Task"
$branch = "agent/$Task"
if ($Action -eq 'start') {
    if (Test-Path -LiteralPath $tree) { throw "工作树目录已存在：$tree" }
    Invoke-TaskGit -C $root worktree add --no-track -b $branch $tree main
    Write-Output "工作目录 $tree"
    return
}

# Exclusive handle, released even if the process exits unexpectedly.
$lock = [IO.File]::Open((Join-Path $common 'agent-land.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
try {
    if ((Invoke-TaskGit -C $root branch --show-current) -cne 'main') {
        throw '主目录当前不在 main 分支。'
    }
    if ((Invoke-TaskGit -C $tree branch --show-current) -cne $branch) {
        throw "工作树必须位于 $branch 分支。"
    }
    if (Invoke-TaskGit -C $tree status --porcelain) { throw '请先在任务工作树完成本地提交。' }
    if (Invoke-TaskGit -C $root diff --cached --name-only) { throw '主目录有暂存项，请先协调。' }
    $commit = Invoke-TaskGit -C $tree rev-parse HEAD
    Invoke-TaskGit -C $root merge --ff-only --no-overwrite-ignore $commit
} finally {
    $lock.Dispose()
}

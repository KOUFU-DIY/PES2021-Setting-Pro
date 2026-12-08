# 发布一个新版本到 GitHub:
#   1. 在 src\version.h 里改版本号, 提交
#   2. 运行:  .\release.ps1 -NotesFile 更新说明.md      (或 -Notes "这次改了什么"; 加 -DryRun 只看会做什么)
# 脚本会: 编译 → 核对 exe 里的版本 → 推送提交 → 打 tag vX.Y.Z 并推送 → 创建 Release 并附上 PES2021SettingsPro.exe。
# 连 GitHub 不稳时每一步会自己重试几次; 还是不行就直接再运行一遍, 做完的步骤会跳过。
# 各人手里的工具每天向这个仓库问一次最新的 Release, 比自己新就提示去 Release 页面下载 (README 的"新版本")。
# 标成 pre-release 的不算最新, 不会被提示。
param([string]$Notes = "", [string]$NotesFile = "", [switch]$DryRun)

$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$repo = 'KOUFU-DIY/PES2021-Setting-Pro'
$asset = 'PES2021SettingsPro.exe'

# 运行一条命令, 不成功就等一会儿再试
function Invoke-Retry([string]$what, [scriptblock]$run) {
    foreach ($try in 1..4) {
        & $run
        if ($LASTEXITCODE -eq 0) { return }
        if ($try -lt 4) {
            "  $what 没成功, $(5 * $try) 秒后再试"
            Start-Sleep -Seconds (5 * $try)
        }
    }
    throw "$what 失败 (连不上 GitHub?)。可以直接重新运行这个脚本, 做完的步骤会跳过。"
}

# GitHub 上这个版本的 Release 里已有的附件名; 没有这个 Release (或问不到) 时是 $null
function Get-ReleaseAssets {
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $names = gh release view $tag --repo $repo --json assets --jq '.assets[].name' 2>$null
    $found = $LASTEXITCODE -eq 0
    $ErrorActionPreference = $old
    if ($found) { return ,@($names) }
    return $null
}

if (-not (Get-Command gh -ErrorAction SilentlyContinue)) { throw "没找到 GitHub CLI (gh), 先安装并 gh auth login。" }
if ($NotesFile -and -not (Test-Path $NotesFile)) { throw "没有这个说明文件: $NotesFile" }

# 版本号只写在 src\version.h
$header = Get-Content src\version.h -Raw
$parts = foreach ($name in 'MAJOR', 'MINOR', 'PATCH') {
    if ($header -notmatch "#define\s+APP_VERSION_$name\s+(\d+)") { throw "src\version.h 里没有 APP_VERSION_$name。" }
    $matches[1]
}
$version = $parts -join '.'
$tag = "v$version"
$title = "PES2021 Settings Pro $tag"
"版本: $tag"

if (git status --porcelain) { throw "还有未提交的改动, 先提交再发布。" }
# 上一次没跑完时 tag 可能已经打好了: 它得指着现在这个提交
$head = git rev-parse HEAD
$tagged = git rev-parse -q --verify "refs/tags/$tag^{commit}"
if ($tagged -and $tagged -ne $head) { throw "tag $tag 已存在, 指着另一个提交; 发新版本先改 src\version.h 里的版本号。" }
$existing = Get-ReleaseAssets
if ($existing -contains $asset) { throw "$tag 已经发布过了; 发新版本先改 src\version.h 里的版本号。" }
if (Get-Process PES2021SettingsPro -ErrorAction SilentlyContinue) { throw "工具正在运行 (看看通知区域), 先退出: 它开着时编译不了。" }

cmd /c "`"$PSScriptRoot\build.bat`"" | Out-Host
if ($LASTEXITCODE -ne 0) { throw "编译失败。" }
$exe = Get-Item "dist\$asset"
if ($exe.VersionInfo.ProductVersion -ne "$version.0") { throw "编译出的 exe 是 $($exe.VersionInfo.ProductVersion), 不是 $version.0。" }
"已编译: $($exe.FullName) ($($exe.Length) 字节, SHA-256 $((Get-FileHash $exe.FullName -Algorithm SHA256).Hash))"

if ($DryRun) {
    "试运行, 没有推送也没有发布。会做的事:"
    "  git push origin HEAD;  git tag -a $tag;  git push origin $tag"
    "  gh release create $tag (仓库 $repo, 标题 `"$title`", 附件 $asset)"
    return
}

Invoke-Retry '推送提交' { git push origin HEAD }
if (-not $tagged) { git tag -a $tag -m "Release $tag" }
Invoke-Retry '推送 tag' { git push origin $tag }
Invoke-Retry '创建 Release' {
    if ($null -ne (Get-ReleaseAssets)) {
        # Release 已经建好, 上一次是附件没传上去
        gh release upload $tag $exe.FullName --repo $repo --clobber
    } elseif ($NotesFile) {
        gh release create $tag $exe.FullName --repo $repo --title $title --notes-file $NotesFile
    } else {
        gh release create $tag $exe.FullName --repo $repo --title $title --notes $(if ($Notes) { $Notes } else { $title })
    }
}
"完成: https://github.com/$repo/releases/tag/$tag"

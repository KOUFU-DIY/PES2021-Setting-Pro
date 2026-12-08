# 发布一个新版本到 GitHub:
#   1. 在 src\version.h 里改版本号, 提交
#   2. 运行:  .\release.ps1 -NotesFile 更新说明.md      (或 -Notes "这次改了什么"; 加 -DryRun 只看会做什么)
# 脚本会: 编译 → 核对 exe 里的版本 → 打 tag vX.Y.Z → 推送 → 创建 Release 并附上 PES2021SettingsPro.exe。
# 各人手里的工具每天向这个仓库问一次最新的 Release, 比自己新就提示去 Release 页面下载 (README 的"新版本")。
# 标成 pre-release 的不算最新, 不会被提示。
param([string]$Notes = "", [string]$NotesFile = "", [switch]$DryRun)

$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$repo = 'KOUFU-DIY/PES2021-Setting-Pro'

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
"版本: $tag"

if (git status --porcelain) { throw "还有未提交的改动, 先提交再发布。" }
if (git tag -l $tag) { throw "tag $tag 已存在; 先改 src\version.h 里的版本号。" }
if (Get-Process PES2021SettingsPro -ErrorAction SilentlyContinue) { throw "工具正在运行 (看看通知区域), 先退出: 它开着时编译不了。" }

cmd /c "`"$PSScriptRoot\build.bat`"" | Out-Host
if ($LASTEXITCODE -ne 0) { throw "编译失败。" }
$exe = Get-Item dist\PES2021SettingsPro.exe
if ($exe.VersionInfo.ProductVersion -ne "$version.0") { throw "编译出的 exe 是 $($exe.VersionInfo.ProductVersion), 不是 $version.0。" }
"已编译: $($exe.FullName) ($($exe.Length) 字节, SHA-256 $((Get-FileHash $exe.FullName -Algorithm SHA256).Hash))"

$title = "PES2021 Settings Pro $tag"
if ($DryRun) {
    "试运行, 没有推送也没有发布。会做的事:"
    "  git tag -a $tag;  git push origin HEAD;  git push origin $tag"
    "  gh release create $tag (仓库 $repo, 标题 `"$title`", 附件 $($exe.Name))"
    return
}

git tag -a $tag -m "Release $tag"
git push origin HEAD
if ($LASTEXITCODE -ne 0) { throw "推送失败。" }
git push origin $tag
if ($LASTEXITCODE -ne 0) { throw "推送 tag 失败。" }

if ($NotesFile) { gh release create $tag $exe.FullName --repo $repo --title $title --notes-file $NotesFile }
else { gh release create $tag $exe.FullName --repo $repo --title $title --notes $(if ($Notes) { $Notes } else { $title }) }
if ($LASTEXITCODE -ne 0) { throw "创建 Release 失败 (tag 已经推送, 可以在网页上补建)。" }
"完成: https://github.com/$repo/releases/tag/$tag"

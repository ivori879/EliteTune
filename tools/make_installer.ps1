# Construit dist\EliteTune-<version>-Setup.exe : compilation Release, tests, puis Inno Setup.
#   powershell -ExecutionPolicy Bypass -File tools\make_installer.ps1 -Repo compte/EliteTune
# -Repo : depot GitHub ou sont publiees les mises a jour (sinon variable ELITETUNE_UPDATE_REPO).
# Sans depot, la verification des mises a jour est desactivee dans cette version.
param([string]$Repo = $env:ELITETUNE_UPDATE_REPO)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

$cmake = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $cmake)) { $cmake = (Get-Command cmake -ErrorAction Stop).Source }
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
          "$env:ProgramFiles\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw "Inno Setup 6 introuvable : winget install JRSoftware.InnoSetup" }

$m = Select-String -Path CMakeLists.txt -Pattern 'project\(EliteTune VERSION ([0-9.]+)'
if (-not $m) { throw "Version introuvable dans CMakeLists.txt" }
$version = $m.Matches[0].Groups[1].Value
Write-Host "EliteTune $version"

if ($Repo -and $Repo -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$') { throw "Depot invalide : $Repo (attendu : compte/nom)" }
if ($Repo) { Write-Host "Mises a jour : github.com/$Repo" } else { Write-Warning "Aucun depot : verification des mises a jour desactivee dans cette version." }
& $cmake --preset vs2022 "-DET_UPDATE_REPO=$Repo" | Out-Null
& $cmake --build --preset release -- /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { throw "Compilation en echec" }
& "build\vs2022\bin\Release\et_core_tests.exe"
if ($LASTEXITCODE -ne 0) { throw "Tests en echec : installeur non construit" }

& $iscc "/DAppVersion=$version" /Q "installer\elitetune.iss"
if ($LASTEXITCODE -ne 0) { throw "Inno Setup en echec" }
$out = Join-Path $root "dist\EliteTune-$version-Setup.exe"
$hash = (Get-FileHash $out -Algorithm SHA256).Hash.ToLower()
# Empreinte au format sha256sum, a publier avec l'installeur (secours si GitHub ne fournit pas « digest »).
$shaFile = "$out.sha256"
[IO.File]::WriteAllText($shaFile, "$hash  EliteTune-$version-Setup.exe`n", (New-Object Text.UTF8Encoding $false))
Write-Host "Installeur : $out"
Write-Host "SHA-256    : $hash"
Write-Host "Empreinte  : $shaFile"
if ($Repo) {
    Write-Host ""
    Write-Host "Publication (GitHub CLI) :"
    Write-Host "  gh release create v$version `"$out`" `"$shaFile`" --repo $Repo --title `"EliteTune $version`" --notes-file NOTES.md"
}

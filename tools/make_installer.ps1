# Construit dist\EliteTune-<version>-Setup.exe depuis la version Rust : tests, compilation release,
# puis Inno Setup.
#   powershell -ExecutionPolicy Bypass -File tools\make_installer.ps1 -Repo compte/EliteTune
# -Repo : depot GitHub des mises a jour (sinon variable ELITETUNE_UPDATE_REPO, sinon ivori879/EliteTune).
param([string]$Repo = $(if ($env:ELITETUNE_UPDATE_REPO) { $env:ELITETUNE_UPDATE_REPO } else { "ivori879/EliteTune" }))
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$rust = Join-Path $root "rust"
$env:Path += ";$env:USERPROFILE\.cargo\bin"
$iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
          "$env:ProgramFiles\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw "Inno Setup 6 introuvable : winget install JRSoftware.InnoSetup" }

$m = Select-String -Path "$rust\Cargo.toml" -Pattern '^version = "([0-9.]+)"'
if (-not $m) { throw "Version introuvable dans rust\Cargo.toml" }
$version = $m.Matches[0].Groups[1].Value
Write-Host "EliteTune $version (Rust)"
if ($Repo -notmatch '^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$') { throw "Depot invalide : $Repo (attendu : compte/nom)" }
Write-Host "Mises a jour : github.com/$Repo"

Set-Location $rust
cargo test --release --workspace
if ($LASTEXITCODE -ne 0) { throw "Tests en echec : installeur non construit" }
$env:ET_UPDATE_REPO = $Repo
cargo build --release --workspace
if ($LASTEXITCODE -ne 0) { throw "Compilation en echec" }

Set-Location $root
& $iscc "/DAppVersion=$version" "/DBinDir=..\rust\target\release" /Q "installer\elitetune.iss"
if ($LASTEXITCODE -ne 0) { throw "Inno Setup en echec" }
$out = Join-Path $root "dist\EliteTune-$version-Setup.exe"
$hash = (Get-FileHash $out -Algorithm SHA256).Hash.ToLower()
# Empreinte au format sha256sum, a publier avec l'installeur (secours si GitHub ne fournit pas « digest »).
$shaFile = "$out.sha256"
[IO.File]::WriteAllText($shaFile, "$hash  EliteTune-$version-Setup.exe`n", (New-Object Text.UTF8Encoding $false))
Write-Host "Installeur : $out"
Write-Host "SHA-256    : $hash"

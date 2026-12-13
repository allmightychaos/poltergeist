# Baut das Add-on gw2 (Python samt Bilderkennung in einem eigenen Programm): <Out>\gw2\ und <Out>\gw2.zip
param([string]$Out = "$env:USERPROFILE\poltergeist-build\addons")
$ErrorActionPreference = "Stop"
$work = "$env:USERPROFILE\poltergeist-build\work-gw2"
Set-Location $PSScriptRoot
$ErrorActionPreference = "Continue"   # PyInstaller schreibt sein Protokoll nach stderr
py -m PyInstaller --noconfirm --noconsole --onedir --name gw2 --distpath $Out --workpath $work --specpath $work --paths $PSScriptRoot run_addon.py
if ($LASTEXITCODE) { throw "PyInstaller fehlgeschlagen" }
$ErrorActionPreference = "Stop"
Copy-Item addon.json "$Out\gw2\" -Force
Copy-Item images "$Out\gw2\" -Recurse -Force
Remove-Item "$Out\gw2.zip" -ErrorAction SilentlyContinue
& "$env:SystemRoot\System32\tar.exe" -a -cf "$Out\gw2.zip" -C $Out gw2
if ($LASTEXITCODE) { throw "Packen fehlgeschlagen" }
Write-Host "Fertig: $Out\gw2.zip"

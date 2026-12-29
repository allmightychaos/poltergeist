# Baut das Add-on (C++, braucht Visual Studio 2022 mit C++): <Out>\<name>\ und <Out>\<name>.zip
param([string]$Out = "$env:USERPROFILE\poltergeist-build\addons")
$name = "gw2"
$libs = "user32.lib gdi32.lib advapi32.lib ole32.lib windowscodecs.lib shcore.lib"
$ErrorActionPreference = "Stop"
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "Visual Studio C++-Werkzeuge nicht gefunden" }
$dir = "$Out\$name"; $obj = "$env:USERPROFILE\poltergeist-build\work-$name"
Remove-Item "$dir\_internal", "$dir\images\*.jpg" -Recurse -Force -ErrorAction SilentlyContinue   # Reste der Python-Fassung, sollen nicht in die Zip
New-Item -ItemType Directory $dir, $obj -Force | Out-Null
@"
@echo off
call "$vs\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cl /nologo /utf-8 /std:c++17 /EHsc /W4 /O2 /MT /guard:cf /DUNICODE /D_UNICODE /Fo"$obj\\" /Fe"$dir\$name.exe" "$PSScriptRoot\native\*.cpp" /link /guard:cf /DEPENDENTLOADFLAG:0x800 $libs
"@ | Set-Content "$obj\build.bat" -Encoding Default
cmd /c "`"$obj\build.bat`""
if ($LASTEXITCODE) { throw "Build fehlgeschlagen" }
Copy-Item "$PSScriptRoot\addon.json" $dir -Force
Copy-Item "$PSScriptRoot\images" $dir -Recurse -Force
Remove-Item "$Out\$name.zip" -ErrorAction SilentlyContinue
& "$env:SystemRoot\System32\tar.exe" -a -cf "$Out\$name.zip" -C $Out $name
if ($LASTEXITCODE) { throw "Packen fehlgeschlagen" }
Write-Host "Fertig: $Out\$name.zip"

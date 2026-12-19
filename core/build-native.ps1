# Baut Poltergeist.exe (C++, keine Abhaengigkeiten). Braucht Visual Studio 2022 mit "Desktopentwicklung mit C++".
# Ausgabe bewusst ausserhalb des Sync-Ordners: <Out>\Poltergeist.exe
param([string]$Out = "$env:USERPROFILE\poltergeist-build\native", [string]$TestVersion = "")   # TestVersion nur fuer Tests (die Update-Tests brauchen eine zweite, hoehere exe)
$ErrorActionPreference = "Stop"
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "Visual Studio C++-Werkzeuge nicht gefunden" }
$obj = Join-Path $Out "obj"
Remove-Item "$Out\Poltergeist.exe" -ErrorAction SilentlyContinue
New-Item -ItemType Directory $obj -Force | Out-Null
$src = (Get-ChildItem "$PSScriptRoot\native\*.cpp", "$PSScriptRoot\native\ui\*.cpp" | ForEach-Object { "`"$($_.FullName)`"" }) -join " "
$bat = Join-Path $obj "build.bat"
$vdef = if ($TestVersion) { '/DAPP_VERSION=\"' + $TestVersion + '\"' } else { "" }
@"
@echo off
call "$vs\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
rc /nologo /fo "$obj\app.res" "$PSScriptRoot\native\app.rc"
cl /nologo /utf-8 /std:c++17 /EHsc /W4 /O1 /GL /MT /guard:cf /DUNICODE /D_UNICODE $vdef /Fo"$obj\\" /Fe"$Out\Poltergeist.exe" $src "$obj\app.res" /link /LTCG /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTINPUT:`"$PSScriptRoot\native\app.manifest`" /guard:cf /DEPENDENTLOADFLAG:0x800 /DELAYLOAD:comdlg32.dll /DELAYLOAD:comctl32.dll /DELAYLOAD:httpapi.dll /DELAYLOAD:bcrypt.dll /DELAYLOAD:wtsapi32.dll /DELAYLOAD:userenv.dll /DELAYLOAD:version.dll /DELAYLOAD:iphlpapi.dll /DELAYLOAD:powrprof.dll /DELAYLOAD:winhttp.dll /DELAYLOAD:wevtapi.dll /DELAYLOAD:dwmapi.dll user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib comdlg32.lib httpapi.lib bcrypt.lib ws2_32.lib wtsapi32.lib userenv.lib version.lib iphlpapi.lib powrprof.lib ole32.lib uuid.lib delayimp.lib winhttp.lib wevtapi.lib dwmapi.lib imm32.lib
"@ | Set-Content $bat -Encoding Default
cmd /c "`"$bat`""
if ($LASTEXITCODE) { throw "Build fehlgeschlagen" }
Write-Host "Fertig: $Out\Poltergeist.exe"

# API von Poltergeist lokal pruefen (ohne Home Assistant). ADMIN-PowerShell noetig (liest Token/secret aus der Config).
#   .\test-api.ps1            -> /status
#   .\test-api.ps1 -Unlock    -> zusaetzlich Challenge + /unlock (PC vorher mit Win+L sperren; Tippen nur mit hinterlegter PIN)
#   .\test-api.ps1 -Gw2       -> zusaetzlich GW2 starten und im Launcher klicken (PC muss entsperrt sein)
#   .\test-api.ps1 -Diag      -> Diagnose des Benutzer-Kindprozesses (klickt nichts): Rechte, Desktop, Cursor, Fenster
#   .\test-api.ps1 -Post /powerplan/set -Body '{"plan":"saver"}'   -> beliebige Add-on-Aktion mit Token-Auth
#Requires -RunAsAdministrator
param([switch]$Unlock, [switch]$Gw2, [switch]$Diag, [string]$Post, [string]$Body)
$c = Get-Content "C:\ProgramData\Poltergeist\config.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$h = @{ "X-Token" = $c.token }; $u = "http://127.0.0.1:$($c.port)"
Invoke-RestMethod "$u/status" -Headers $h | ConvertTo-Json -Depth 5
if ($Unlock) {
    $n = (Invoke-RestMethod "$u/challenge" -Headers $h).nonce
    $r = -join ([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::UTF8.GetBytes($c.secret + $n)) | ForEach-Object { $_.ToString("x2") })
    Invoke-RestMethod "$u/unlock" -Method Post -Headers $h -ContentType "application/json" -Body (@{ response = $r } | ConvertTo-Json)
}
if ($Gw2) { Invoke-RestMethod "$u/gw2/start" -Method Post -Headers $h }
if ($Diag) { Invoke-RestMethod "$u/gw2/diag" -Method Post -Headers $h }
if ($Post) { Invoke-RestMethod "$u$Post" -Method Post -Headers $h -ContentType "application/json" -Body $Body }
Start-Sleep 4
Get-Content "C:\ProgramData\Poltergeist\poltergeist.log" -Tail 12 -Encoding UTF8
if ($Gw2 -or $Diag) { "--- Kindprozess:"; Get-Content "C:\ProgramData\Poltergeist\logs\child.log" -Tail 20 -Encoding UTF8 }

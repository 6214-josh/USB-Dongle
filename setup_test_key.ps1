$ErrorActionPreference = 'Stop'
$dir = Join-Path $PSScriptRoot 'bin\Release'
New-Item -ItemType Directory -Force -Path $dir | Out-Null
$p = Join-Path $dir 'secret.txt'
if (Test-Path $p) { Write-Host 'Existing secret.txt preserved'; exit 0 }
$b = New-Object byte[] 32
$r = [System.Security.Cryptography.RandomNumberGenerator]::Create()
try { $r.GetBytes($b) } finally { $r.Dispose() }
[System.IO.File]::WriteAllText($p,[Convert]::ToBase64String($b),[System.Text.Encoding]::ASCII)
Write-Host 'Generated secret.txt; securely copy the same file to both installations.'

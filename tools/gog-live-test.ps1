# Reczny test [.live] na prawdziwym GOG w jednym poleceniu (Windows PowerShell 5.1 i nowszy).
# Otwiera logowanie GOG w przegladarce, czeka na adres z kodem w schowku (Ctrl+C z paska po zalogowaniu),
# uruchamia test i czysci zmienna srodowiska oraz schowek. Kod logowania nie jest wypisywany.
# Uzycie: powershell -ExecutionPolicy Bypass -File tools\gog-live-test.ps1 [-Filter "[.live][sync]"]
param(
    [string]$Filter = '[.live][sync]',
    [string]$Exe = (Join-Path $PSScriptRoot '..\build\windows-msvc-debug\server\gog\es_srv_gog_tests.exe')
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path $Exe)) { throw "Brak programu testow: $Exe (najpierw build windows-msvc-debug)" }

$login = 'https://auth.gog.com/auth?client_id=46899977096215655' +
         '&redirect_uri=https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient' +
         '&response_type=code&layout=client2'
Set-Clipboard -Value ' '
Start-Process $login
Write-Host 'Zaloguj sie w przegladarce, potem skopiuj adres z paska (Ctrl+C). Czekam do 5 minut...'

$deadline = (Get-Date).AddMinutes(5)
$url = $null
while ((Get-Date) -lt $deadline) {
    $clip = (Get-Clipboard -Raw)
    if ($clip -and $clip.Trim() -match '^https://embed\.gog\.com/on_login_success\?\S*code=') {
        $url = $clip.Trim()
        break
    }
    if ($clip -and $clip -match 'error=') { throw 'GOG zwrocil blad zamiast kodu: zaloguj sie jeszcze raz.' }
    Start-Sleep -Milliseconds 500
}
if (-not $url) { throw 'Nie znalazlem adresu z kodem w schowku.' }

Write-Host 'Mam adres z kodem, uruchamiam test.'
$env:ES_GOG_REDIRECT_URL = $url
try {
    & $Exe $Filter
} finally {
    Remove-Item Env:ES_GOG_REDIRECT_URL -ErrorAction SilentlyContinue
    Set-Clipboard -Value ' '
}

# esp32.ps1 - build / flash / monitor the two ESP32 projects with ESP-IDF v5.5.
#
#   .\esp32.ps1 bridge build
#   .\esp32.ps1 bridge flash   -Port COM7
#   .\esp32.ps1 remote flash   -Port COM8
#   .\esp32.ps1 bridge monitor -Port COM7     (Ctrl+] to quit)
param(
    [Parameter(Mandatory)][ValidateSet("bridge", "remote")][string]$Project,
    [ValidateSet("build", "flash", "monitor", "flash-monitor", "clean")][string]$Action = "build",
    [string]$Port
)
$ErrorActionPreference = "Stop"

# Load ESP-IDF (installed by the Espressif Installation Manager).
$eim = Get-Content "C:\Espressif\tools\eim_idf.json" -Raw | ConvertFrom-Json
$idf = $eim.idfInstalled | Where-Object { $_.id -eq $eim.idfSelectedId } | Select-Object -First 1
if (-not $idf) { throw "No ESP-IDF install found in C:\Espressif\tools\eim_idf.json" }
. $idf.activationScript *> $null

$dir = Join-Path $PSScriptRoot "esp32-$Project"
Push-Location $dir
try {
    # sdkconfig is generated from sdkconfig.defaults (+ sdkconfig.local.defaults).
    # Regenerate it whenever those files change, so editing them always takes effect.
    $cfg = Join-Path $dir "sdkconfig"
    $defaults = Get-ChildItem $dir -Filter "sdkconfig*.defaults"
    if ((Test-Path $cfg) -and ($defaults | Where-Object { $_.LastWriteTime -gt (Get-Item $cfg).LastWriteTime })) {
        Remove-Item $cfg
    }

    $portArgs = @(); if ($Port) { $portArgs = @("-p", $Port) }
    switch ($Action) {
        "build"         { idf.py build }
        "flash"         { idf.py @portArgs flash }
        "monitor"       { idf.py @portArgs monitor }
        "flash-monitor" { idf.py @portArgs flash monitor }
        "clean"         { idf.py fullclean }
    }
    if ($LASTEXITCODE -ne 0) { throw "idf.py $Action failed" }
} finally { Pop-Location }

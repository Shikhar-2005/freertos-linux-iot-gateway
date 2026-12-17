# build.ps1 - build (and optionally flash) the hub firmware using the tools bundled with STM32CubeIDE.
#   .\build.ps1          build
#   .\build.ps1 flash    build + program the board
#   .\build.ps1 clean
param([string]$Target = "all")

$ide = Get-ChildItem "C:\ST" -Directory -Filter "STM32CubeIDE*" | Sort-Object Name -Descending | Select-Object -First 1
if (-not $ide) { throw "STM32CubeIDE not found under C:\ST" }
$plugins = Join-Path $ide.FullName "STM32CubeIDE\plugins"

function Find-Tool($pattern, $exe) {
    $dir = Get-ChildItem $plugins -Directory -Filter $pattern | Sort-Object Name -Descending | Select-Object -First 1
    if (-not $dir) { throw "$exe not found in $plugins" }
    return Join-Path $dir.FullName "tools\bin"
}

$gcc  = Find-Tool "*gnu-tools-for-stm32*" "arm-none-eabi-gcc"
$make = Find-Tool "*externaltools.make*" "make"
$prog = Find-Tool "*externaltools.cubeprogrammer*" "STM32_Programmer_CLI"

$env:PATH = "$gcc;$make;$prog;$env:PATH"
Push-Location $PSScriptRoot
try {
    & make -j8 $Target
    if ($LASTEXITCODE -ne 0) { throw "make $Target failed" }
} finally { Pop-Location }

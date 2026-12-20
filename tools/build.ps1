param(
    [string]$BuildDir = "C:\espdroid_build",
    [string]$Target = "esp32s31",
    [string]$IdfPath = "F:\.espressif\esp-idf-s31",
    [string]$ToolsPath = "C:\Espressif",
    [string]$PythonEnv = "C:\Espressif\python_env\idf6.2_py3.11_env",
    [switch]$Merge,
    [switch]$Flash,
    [string]$Port = ""
)

$ErrorActionPreference = "Stop"
$ProjectDir = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)

# Prefer the ESP-IDF S31 installation; override via -IdfPath / -ToolsPath / -PythonEnv.
$env:IDF_PATH = $IdfPath
$env:IDF_TOOLS_PATH = $ToolsPath
$env:IDF_PYTHON_ENV_PATH = $PythonEnv
Remove-Item Env:ESP_IDF_VERSION -ErrorAction SilentlyContinue

if (-not (Test-Path $env:IDF_PATH)) { throw "ESP-IDF not found: $env:IDF_PATH (set IDF_PATH)" }
$Py = Join-Path $env:IDF_PYTHON_ENV_PATH "Scripts\python.exe"
if (-not (Test-Path $Py)) { throw "IDF python env not found: $Py (set IDF_PYTHON_ENV_PATH)" }

# The workspace path contains non-ASCII characters; binutils (objdump/ldgen) fails on such paths.
# Mirror the project into an ASCII directory and build there.
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$excludeDirs = @("build", ".cache", "managed_components", "host_data", "host_run", "host_out", "preview", "firmware", ".git")
$args = @($ProjectDir, $BuildDir, "/E", "/NFL", "/NDL", "/NJH", "/NJS", "/NP", "/XD") + $excludeDirs + @("/XF", "sdkconfig")
robocopy @args | Out-Null

# Keep the previous copy of build outputs intact for incremental builds.
Set-Location $BuildDir
. (Join-Path $env:IDF_PATH "export.ps1") | Out-Null
$idf = Join-Path $env:IDF_PATH "tools\idf.py"

if (-not (Test-Path (Join-Path $BuildDir "sdkconfig"))) {
    & $Py $idf --preview set-target $Target
    if ($LASTEXITCODE -ne 0) { throw "set-target failed" }
}

if ($Flash -and $Port) {
    & $Py $idf --preview -p $Port build flash
} else {
    & $Py $idf --preview build
}
if ($LASTEXITCODE -ne 0) { throw "build failed (see build\log)" }

if ($Merge) {
    & $Py $idf --preview merge-bin
    if ($LASTEXITCODE -ne 0) { throw "merge-bin failed" }
    $outDir = Join-Path $ProjectDir "firmware"
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    $merged = Get-ChildItem (Join-Path $BuildDir "build") -Filter "*merged*.bin" | Select-Object -First 1
    if ($merged) { Copy-Item $merged.FullName (Join-Path $outDir "espdroid-esp32s31-merged.bin") -Force }
    Copy-Item (Join-Path $BuildDir "build\espdroid.bin") (Join-Path $outDir "espdroid.bin") -Force
    Copy-Item (Join-Path $BuildDir "build\bootloader\bootloader.bin") (Join-Path $outDir "bootloader.bin") -Force
    Copy-Item (Join-Path $BuildDir "build\partition_table\partition-table.bin") (Join-Path $outDir "partition-table.bin") -Force
    Write-Host "Firmware copied to $outDir"
}
Write-Host "Build output: $BuildDir\build"

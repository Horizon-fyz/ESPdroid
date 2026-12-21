param(
    [string]$BuildDir = "C:\espdroid_build",
    [string]$Target = "esp32s31",
    [string]$IdfPath = "C:\esp\v6.2\esp-idf",
    [string]$ToolsPath = "C:\Espressif",
    [string]$PythonEnv = "C:\Espressif\python_env\idf6.2_py3.11_env",
    [switch]$Merge,
    [switch]$Idea,
    [switch]$Standalone,
    [switch]$Flash,
    [string]$Port = ""
)

$ErrorActionPreference = "Stop"
$ProjectDir = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if ($Standalone -and $BuildDir -eq "C:\espdroid_build") { $BuildDir = "C:\espdroid_build_standalone" }

# Prefer the ESP-IDF S31 installation; override via -IdfPath / -ToolsPath / -PythonEnv.
$env:IDF_PATH = $IdfPath
$env:IDF_TOOLS_PATH = $ToolsPath
$env:IDF_PYTHON_ENV_PATH = $PythonEnv
Remove-Item Env:ESP_IDF_VERSION -ErrorAction SilentlyContinue

if (-not (Test-Path $env:IDF_PATH)) { throw "ESP-IDF not found: $env:IDF_PATH (set IDF_PATH)" }
$Py = Join-Path $env:IDF_PYTHON_ENV_PATH "Scripts\python.exe"
if (-not (Test-Path $Py)) { throw "IDF python env not found: $Py (set IDF_PYTHON_ENV_PATH)" }

# Mirror the project into an ASCII directory and build there to avoid binutils path issues.
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
$excludeDirs = @("build", ".cache", "managed_components", "host_data", "host_run", "host_out", "preview", "firmware", ".git")
$args = @($ProjectDir, $BuildDir, "/E", "/NFL", "/NDL", "/NJH", "/NJS", "/NP", "/XD") + $excludeDirs + @("/XF", "sdkconfig")
robocopy @args | Out-Null

# Reuse the already-downloaded managed components from the workspace when the mirror has none
# (avoids re-fetching from GitHub on a fresh machine).
$srcManaged = Join-Path $ProjectDir "managed_components"
$dstManaged = Join-Path $BuildDir "managed_components"
if ((Test-Path $srcManaged) -and -not (Test-Path $dstManaged)) {
    Copy-Item -Recurse -Force $srcManaged $dstManaged
}

if ($Standalone) {
    # Legacy standalone image: factory layout @0x20000 with partition table @0x9000.
    Copy-Item (Join-Path $ProjectDir "partitions.standalone.csv") (Join-Path $BuildDir "partitions.csv") -Force
    $defaults = Join-Path $BuildDir "sdkconfig.defaults"
    (Get-Content $defaults -Raw) -replace 'CONFIG_PARTITION_TABLE_OFFSET=0x8000', 'CONFIG_PARTITION_TABLE_OFFSET=0x9000' |
        Set-Content $defaults -Encoding ASCII
    $mirrorSdkconfig = Join-Path $BuildDir "sdkconfig"
    if ((Test-Path $mirrorSdkconfig) -and -not (Select-String -Path $mirrorSdkconfig -Pattern 'CONFIG_PARTITION_TABLE_OFFSET=0x9000' -Quiet)) {
        throw "Standalone build needs a separate BuildDir without an existing official-layout sdkconfig"
    }
}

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

if ($Idea -and -not $Standalone) {
    & $Py $idf --preview system-update-bundle
    if ($LASTEXITCODE -ne 0) { throw "system-update-bundle failed" }
    $outDir = Join-Path $ProjectDir "firmware"
    New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    Copy-Item (Join-Path $BuildDir "build\espdroid-system-update.irisfw") (Join-Path $outDir "espdroid-system-update.irisfw") -Force
    Write-Host "IDEA bundle copied to $outDir"
}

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

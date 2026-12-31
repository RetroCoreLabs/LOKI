<#
  LOKI ESP32 firmware build (WEMOS/LOLIN S3 mini, Arduino ESP32 core 3.3.12).

  The portable C parts are compiled from LOKI's src/ and lib/libxmsg through
  loki_c_parts.c; this script puts their folders on the include path, found
  from this script's own location. Build output goes to the temp folder.

  .\build.ps1                     compile
  .\build.ps1 -Port COM7          compile and upload
  .\build.ps1 -ArduinoCli <path>  use that arduino-cli (default: the one on PATH)
#>
param(
    [string]$Port = "",
    [string]$ArduinoCli = "arduino-cli",
    [string]$BuildPath = (Join-Path $env:TEMP "loki-esp-build")
)
$ErrorActionPreference = "Stop"

$sketch = $PSScriptRoot
$repo   = (Resolve-Path (Join-Path $sketch "..\..")).Path
$inc    = @(
    (Join-Path $repo "src\link"),
    (Join-Path $repo "src\net"),
    (Join-Path $repo "lib\libxmsg\src")
) | ForEach-Object { "-I$($_ -replace '\\','/')" }
$flags  = ($inc -join " ")

$rev = (git -C $repo rev-parse --short HEAD 2>$null)
if (-not $rev) { $rev = "unknown" }
$build = "-DLOKI_ESP_REV=$rev"

# Hardware CDC on boot: Serial is the USB port. Minimal SPIFFS keeps OTA
# room (docs/COMPANION-LINK.md section 11).
$fqbn = "esp32:esp32:lolin_s3_mini:CDCOnBoot=cdc,PartitionScheme=min_spiffs"

# SSH for SFTP; a submodule, so that every build has the same one.
$ssh = Join-Path $repo "lib\LibSSH-ESP32"
if (-not (Test-Path (Join-Path $ssh "library.properties"))) {
    throw "lib/LibSSH-ESP32 is empty. Run: git submodule update --init lib/LibSSH-ESP32"
}

$cliArgs = @(
    "compile", "--fqbn", $fqbn, "--warnings", "all",
    "--build-path", $BuildPath, "--library", $ssh,
    "--build-property", "compiler.c.extra_flags=$flags",
    "--build-property", "compiler.cpp.extra_flags=$flags $build",
    $sketch
)
if ($Port -ne "") { $cliArgs += @("--upload", "--port", $Port) }

& $ArduinoCli @cliArgs
exit $LASTEXITCODE

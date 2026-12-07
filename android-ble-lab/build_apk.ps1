# Builds UCD2Lab-debug.apk with the raw Android SDK tools (no Gradle/AGP needed).
#
#   .\build_apk.ps1
#   .\build_apk.ps1 -Sdk "D:\Android\sdk" -Out "D:\UCD2Lab.apk"
#
param(
    [string]$Sdk = "D:\Android\sdk",
    [string]$Platform = "android-34",
    [string]$BuildTools = "34.0.0",
    [string]$Out = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$proj = Join-Path $root "app\src\main"
$bt = Join-Path $Sdk "build-tools\$BuildTools"
$androidJar = Join-Path $Sdk "platforms\$Platform\android.jar"
$build = Join-Path $root "build"
$classes = Join-Path $build "classes"
$dex = Join-Path $build "dex"
$baseApk = Join-Path $build "base.apk"
$unsigned = Join-Path $build "unsigned.apk"
$aligned = Join-Path $build "aligned.apk"
$keystore = Join-Path $root "debug.keystore"

if (-not $Out) {
    $Out = Join-Path $root "UCD2Lab-debug.apk"
}

foreach ($tool in @("aapt2.exe", "d8.bat", "zipalign.exe", "apksigner.bat")) {
    if (-not (Test-Path (Join-Path $bt $tool))) {
        throw "Missing $tool in $bt. Install with: sdkmanager --sdk_root=$Sdk `"build-tools;$BuildTools`""
    }
}
if (-not (Test-Path $androidJar)) {
    throw "Missing android.jar: $androidJar (sdkmanager `"platforms;$Platform`")"
}

Write-Host "== clean" -ForegroundColor Cyan
if (Test-Path $build) { Remove-Item $build -Recurse -Force }
New-Item -ItemType Directory -Path $classes, $dex | Out-Null

Write-Host "== javac" -ForegroundColor Cyan
$javaFiles = Get-ChildItem (Join-Path $proj "java") -Recurse -Filter *.java | ForEach-Object { $_.FullName }
& javac -encoding UTF-8 --release 11 -classpath $androidJar -d $classes $javaFiles
if ($LASTEXITCODE -ne 0) { throw "javac failed" }

Write-Host "== d8" -ForegroundColor Cyan
$classFiles = Get-ChildItem $classes -Recurse -Filter *.class | ForEach-Object { $_.FullName }
& (Join-Path $bt "d8.bat") --lib $androidJar --min-api 26 --output $dex $classFiles
if ($LASTEXITCODE -ne 0) { throw "d8 failed" }

Write-Host "== aapt2 link" -ForegroundColor Cyan
$linkArgs = @(
    "link",
    "-o", $baseApk,
    "-I", $androidJar,
    "--manifest", (Join-Path $proj "AndroidManifest.xml"),
    "--min-sdk-version", "26",
    "--target-sdk-version", "34",
    "--version-code", "1",
    "--version-name", "1.0"
)
$resDir = Join-Path $proj "res"
if (Test-Path $resDir) {
    $resZip = Join-Path $build "res.zip"
    & (Join-Path $bt "aapt2.exe") compile --dir $resDir -o $resZip
    if ($LASTEXITCODE -ne 0) { throw "aapt2 compile failed" }
    $linkArgs += @("-R", $resZip)
}
& (Join-Path $bt "aapt2.exe") @linkArgs
if ($LASTEXITCODE -ne 0) { throw "aapt2 link failed" }

Write-Host "== add classes.dex" -ForegroundColor Cyan
Copy-Item $baseApk $unsigned
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::Open($unsigned,
    [System.IO.Compression.ZipArchiveMode]::Update)
[System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
    $zip, (Join-Path $dex "classes.dex"), "classes.dex",
    [System.IO.Compression.CompressionLevel]::Optimal) | Out-Null
$zip.Dispose()

Write-Host "== zipalign" -ForegroundColor Cyan
& (Join-Path $bt "zipalign.exe") -f 4 $unsigned $aligned
if ($LASTEXITCODE -ne 0) { throw "zipalign failed" }

if (-not (Test-Path $keystore)) {
    Write-Host "== create debug keystore" -ForegroundColor Cyan
    & keytool -genkeypair -v -keystore $keystore -storepass android -keypass android `
        -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 `
        -dname "CN=Android Debug,O=Android,C=US" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "keytool failed" }
}

Write-Host "== sign" -ForegroundColor Cyan
& (Join-Path $bt "apksigner.bat") sign `
    --ks $keystore --ks-pass pass:android --key-pass pass:android `
    --ks-key-alias androiddebugkey --out $Out $aligned
if ($LASTEXITCODE -ne 0) { throw "apksigner sign failed" }

Write-Host "== verify" -ForegroundColor Cyan
& (Join-Path $bt "apksigner.bat") verify --print-certs $Out
if ($LASTEXITCODE -ne 0) { throw "apksigner verify failed" }

Write-Host "== badging" -ForegroundColor Cyan
& (Join-Path $bt "aapt2.exe") dump badging $Out | Select-Object -First 8

Write-Host ""
Write-Host "APK: $Out" -ForegroundColor Green
Write-Host ("Size: {0:N0} bytes" -f (Get-Item $Out).Length) -ForegroundColor Green

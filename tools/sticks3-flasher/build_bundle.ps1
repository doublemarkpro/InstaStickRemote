param(
    [Parameter(Mandatory = $true)][string]$EsptoolDirectory,
    [Parameter(Mandatory = $true)][string]$EsptoolSourceZip,
    [Parameter(Mandatory = $true)][string]$OutputZip
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$firmwareBuild = Join-Path $repo '.pio/build/m5stack-sticks3'
$metadata = Get-Content -Raw -LiteralPath (Join-Path $firmwareBuild 'idedata.json') | ConvertFrom-Json
$runtime = (Resolve-Path -LiteralPath $EsptoolDirectory).Path
$sourceZip = (Resolve-Path -LiteralPath $EsptoolSourceZip).Path
$destination = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputZip)
if (Test-Path -LiteralPath $destination) {
    throw "Output ZIP already exists: $destination"
}

$imageOffsets = [ordered]@{
    'bootloader.bin' = '0x0000'
    'partitions.bin' = '0x8000'
    'boot_app0.bin' = '0xe000'
}
$work = Join-Path ([IO.Path]::GetTempPath()) ('StickS3Flasher-' + [Guid]::NewGuid().ToString('N'))
$bundle = Join-Path $work 'StickS3-Flasher'
New-Item -ItemType Directory -Path $work | Out-Null
try {
    foreach ($directory in @('images', 'runtime', 'third-party')) {
        New-Item -ItemType Directory -Path (Join-Path $bundle $directory) | Out-Null
    }
    foreach ($name in $imageOffsets.Keys) {
        $image = @($metadata.extra.flash_images | Where-Object { $_.offset -eq $imageOffsets[$name] })
        if ($image.Count -ne 1 -or [IO.Path]::GetFileName($image[0].path) -ne $name) {
            throw "Unexpected PlatformIO flash metadata for $name"
        }
        Copy-Item -LiteralPath $image[0].path -Destination (Join-Path $bundle "images/$name")
    }
    Copy-Item -LiteralPath (Join-Path $firmwareBuild 'firmware.bin') -Destination (Join-Path $bundle 'images/firmware.bin')
    Copy-Item -LiteralPath (Join-Path $runtime 'esptool.exe') -Destination (Join-Path $bundle 'runtime/esptool.exe')
    Copy-Item -LiteralPath (Join-Path $runtime 'LICENSE') -Destination (Join-Path $bundle 'third-party/esptool-LICENSE.txt')
    Copy-Item -LiteralPath $sourceZip -Destination (Join-Path $bundle 'third-party/esptool-v4.9.0-source.zip')
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'README.txt') -Destination $bundle
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'esptool-NOTICE.txt') -Destination (Join-Path $bundle 'third-party')

    $hashFiles = @('runtime/esptool.exe', 'images/firmware.bin')
    $hashFiles += @($imageOffsets.Keys | ForEach-Object { "images/$_" })
    $checksums = foreach ($file in $hashFiles) {
        $hash = (Get-FileHash -LiteralPath (Join-Path $bundle $file) -Algorithm SHA256).Hash
        "$hash  $file"
    }
    Set-Content -LiteralPath (Join-Path $bundle 'SHA256SUMS.txt') -Value $checksums -Encoding Ascii

    $csc = Join-Path $env:WINDIR 'Microsoft.NET/Framework64/v4.0.30319/csc.exe'
    $gui = Join-Path $bundle 'StickS3Flasher.exe'
    & $csc /nologo /target:winexe /platform:x64 /langversion:5 /codepage:65001 /optimize+ "/out:$gui" `
        /reference:System.Windows.Forms.dll /reference:System.Drawing.dll /reference:System.Management.dll `
        (Join-Path $PSScriptRoot 'StickS3Flasher.cs')
    if ($LASTEXITCODE -ne 0) { throw 'Compilation failed.' }
    $check = Start-Process -FilePath $gui -ArgumentList '--check' -WindowStyle Hidden -Wait -PassThru
    if ($check.ExitCode -ne 0) { throw 'Package self-check failed.' }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $archive = Join-Path $work 'bundle.zip'
    [IO.Compression.ZipFile]::CreateFromDirectory($bundle, $archive, [IO.Compression.CompressionLevel]::Optimal, $true)
    Move-Item -LiteralPath $archive -Destination $destination
    Write-Output $destination
} finally {
    $resolvedWork = (Resolve-Path -LiteralPath $work).Path
    $temporaryRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd([IO.Path]::DirectorySeparatorChar)
    if ((Split-Path -Parent $resolvedWork) -eq $temporaryRoot -and (Split-Path -Leaf $resolvedWork) -like 'StickS3Flasher-*') {
        Remove-Item -LiteralPath $resolvedWork -Recurse -Force
    }
}

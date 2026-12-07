# Build Deskflow, pack the portable 7z, and update an existing portable directory.
# Settings in the destination are left untouched.
param(
    [string]$Destination = 'D:\deskflow-continuous-win-x64-portable',
    [string]$QtBin = 'D:\Qt\6.12.0\msvc2022_64\bin',
    [string]$Qt6Dir = 'D:\Qt\6.12.0\msvc2022_64\lib\cmake\Qt6',
    [string]$OpenSslRoot = 'D:\OpenSSL'
)

$ErrorActionPreference = 'Stop'
$Root = $PSScriptRoot
$BuildDir = Join-Path $Root 'build'

$running = Get-Process deskflow, deskflow-core -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -like "$Destination\*" }
if ($running) {
    throw "Quit Deskflow before updating $Destination"
}

$env:PATH = "$QtBin;" + $env:PATH

cmake -S $Root -B $BuildDir -G "Visual Studio 18 2026" -A x64 `
    "-DQt6_DIR=$Qt6Dir" `
    "-DOPENSSL_ROOT_DIR=$OpenSslRoot" `
    -DSKIP_BUILD_TESTS=ON
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build $BuildDir --config Release
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# Package only the 7z. The package target also runs WiX, which is not installed.
# cpack writes the archive into the working directory.
Push-Location $BuildDir
try {
    cpack -C Release -G 7Z --config .\CPackConfig.cmake
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} finally {
    Pop-Location
}

$archive = Get-ChildItem $Root, $BuildDir -Filter '*-portable.7z' -File |
    Sort-Object LastWriteTime -Descending |
    Select-Object -First 1
if (-not $archive) {
    throw "No portable 7z found in $Root or $BuildDir"
}

$sevenZip = 'C:\Users\k\scoop\shims\7z.exe'
if (-not (Test-Path $sevenZip)) {
    $sevenZip = (Get-Command 7z.exe -ErrorAction Stop).Source
}

$tmp = Join-Path $env:TEMP 'deskflow-upgrade'
if (Test-Path $tmp) {
    Remove-Item $tmp -Recurse -Force
}
& $sevenZip x -y "-o$tmp" $archive.FullName
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$extracted = Get-ChildItem $tmp -Directory | Select-Object -First 1
if (-not $extracted) {
    throw "Portable archive has no top-level directory: $($archive.Name)"
}

$keepSettings = Test-Path (Join-Path $Destination 'settings')
$robocopyArgs = @($extracted.FullName, $Destination, '/E')
if ($keepSettings) {
    $robocopyArgs += @('/XD', 'settings')
}
& robocopy.exe @robocopyArgs
if ($LASTEXITCODE -ge 8) { exit $LASTEXITCODE }

$packageName = $archive.Name
Get-ChildItem $Root, $BuildDir -Filter '*-portable.7z' -File | Remove-Item -Force
Remove-Item $tmp -Recurse -Force
foreach ($dir in @($Root, $BuildDir)) {
    $cpackStage = Join-Path $dir '_CPack_Packages'
    if (Test-Path $cpackStage) {
        Remove-Item $cpackStage -Recurse -Force
    }
}

Write-Host "Updated $Destination from $packageName"
if ($keepSettings) {
    Write-Host 'Existing settings were kept.'
}
Write-Host "Removed $packageName"
exit 0

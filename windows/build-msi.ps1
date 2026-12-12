# Package an x64 CMake build with WiX 3. Use the suite's actual file version
# for the product, wizard and MSI filename.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$BuildDir,
    [string]$WixBin = "$env:WIX\bin",
    [string]$OutputDir = $BuildDir
)
$ErrorActionPreference = 'Stop'
$build = (Resolve-Path -LiteralPath $BuildDir).Path
$wix = (Resolve-Path -LiteralPath $WixBin).Path
$output = (New-Item -ItemType Directory -Path $OutputDir -Force).FullName
function Get-SuiteVersion([string]$file) {
    $info = (Get-Item -LiteralPath $file).VersionInfo
    return ($info.FileMajorPart, $info.FileMinorPart, $info.FileBuildPart) -join '.'
}
$version = Get-SuiteVersion "$build\kiduputty.exe"
$files = Get-Content -LiteralPath "$build\shipped.txt"
foreach ($name in $files) {
    if ((Get-SuiteVersion "$build\$name") -ne $version) {
        throw "$name does not match KiduPuTTY $version."
    }
}
$defines = @('-dRealPlatform=x64', '-dDllOk=yes', "-dBuilddir=$build/", "-dWinver=$version")
if ($files -notcontains 'kiduputty-mcp.exe') {
    $defines += '-dKiduNoMCP=yes'
}
$msi = Join-Path $output "KiduPuTTY-v$version-Setup-x64.msi"
Push-Location $PSScriptRoot
try {
    & "$wix\candle.exe" -nologo -arch x64 @defines -out "$build\installer.wixobj" installer.wxs
    if ($LASTEXITCODE) { throw 'WiX compilation failed.' }
    & "$wix\light.exe" -nologo -ext WixUIExtension -ext WixUtilExtension -spdb -out $msi "$build\installer.wixobj"
    if ($LASTEXITCODE) { throw 'WiX linking or validation failed.' }
    Get-Item -LiteralPath $msi
} finally {
    Pop-Location
}

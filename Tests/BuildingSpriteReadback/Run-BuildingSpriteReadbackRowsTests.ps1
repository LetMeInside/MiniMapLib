[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug'
)

$ErrorActionPreference = 'Stop'
$testDirectory = $PSScriptRoot
$solutionDirectory = (Resolve-Path (Join-Path $testDirectory '..\..')).Path
$msbuild = Join-Path ${env:ProgramFiles} 'Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $msbuild)) {
    if (-not (Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio MSBuild was not found.' }
    $installation = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -property installationPath
    $msbuild = Join-Path $installation 'MSBuild\Current\Bin\MSBuild.exe'
}
if (-not (Test-Path -LiteralPath $msbuild)) { throw 'Visual Studio MSBuild was not found.' }

$project = Join-Path $testDirectory 'BuildingSpriteReadbackRowsTests.vcxproj'
& $msbuild $project '/nologo' '/m' "/p:Configuration=$Configuration" '/p:Platform=x64'
if ($LASTEXITCODE -ne 0) { throw 'Building the standalone Building sprite row tests failed.' }

$executable = Join-Path $solutionDirectory "bin\x64\$Configuration\Tests\BuildingSpriteReadback\BuildingSpriteReadbackRowsTests.exe"
if (-not (Test-Path -LiteralPath $executable)) { throw 'The Building sprite row test executable was not produced.' }
& $executable
if ($LASTEXITCODE -ne 0) { throw 'The Building sprite row tests failed.' }

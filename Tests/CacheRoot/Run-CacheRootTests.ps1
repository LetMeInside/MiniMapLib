[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug',
    [switch]$CompareReference,
    [string]$OriginalSourceDirectory = 'C:\Modding\StarRupture\MiniMap\Research\CacheRoot-M4-Original'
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

$libraryArchive = Join-Path $solutionDirectory "bin\x64\$Configuration\MiniMapLib.lib"
if (-not (Test-Path -LiteralPath $libraryArchive)) {
    throw "Build MiniMapLib $Configuration|x64 first; archive not found: $libraryArchive"
}
$cacheRootSource = Join-Path $solutionDirectory 'Src\MiniMapLib\Services\CacheRoot\CacheRoot.cpp'
if ((Get-Item -LiteralPath $libraryArchive).LastWriteTime -lt (Get-Item -LiteralPath $cacheRootSource).LastWriteTime) {
    throw "The $Configuration MiniMapLib archive predates CacheRoot.cpp; rebuild MiniMapLib first."
}
$project = Join-Path $testDirectory 'CacheRootTests.vcxproj'
$fixtureProject = Join-Path $testDirectory 'FingerprintHost.vcxproj'
$buildArguments = @('/nologo', '/m', "/p:Configuration=$Configuration", '/p:Platform=x64')

& $msbuild $fixtureProject @buildArguments
if ($LASTEXITCODE -ne 0) { throw 'Building the VERSIONINFO fingerprint fixture failed.' }
& $msbuild $project @buildArguments '/p:CacheRootTestVariant=Library'
if ($LASTEXITCODE -ne 0) { throw 'Building the MiniMapLib-linked CacheRoot suite failed.' }

$referenceExecutable = $null
if ($CompareReference) {
    if (-not (Test-Path -LiteralPath (Join-Path $OriginalSourceDirectory 'CacheRoot.h')) -or
        -not (Test-Path -LiteralPath (Join-Path $OriginalSourceDirectory 'CacheRoot.cpp'))) {
        throw "Original CacheRoot source files were not found: $OriginalSourceDirectory"
    }
    & $msbuild $project @buildArguments "/p:CacheRootTestVariant=Reference" "/p:CacheRootReferenceDirectory=$OriginalSourceDirectory"
    if ($LASTEXITCODE -ne 0) { throw 'Building the original-source reference executable failed.' }
    $referenceExecutable = Join-Path $solutionDirectory "bin\x64\$Configuration\Tests\CacheRoot\Reference\CacheRootTests.exe"
}

$fixtureExecutable = Join-Path $solutionDirectory "bin\x64\$Configuration\Tests\CacheRoot\Fixtures\FingerprintHost.exe"
$libraryExecutable = Join-Path $solutionDirectory "bin\x64\$Configuration\Tests\CacheRoot\Library\CacheRootTests.exe"
if (-not (Test-Path -LiteralPath $fixtureExecutable) -or -not (Test-Path -LiteralPath $libraryExecutable)) {
    throw 'One or more test executables were not produced.'
}
$fixtureParent = Join-Path $env:TEMP 'MiniMapLib-CacheRoot-Tests'
New-Item -ItemType Directory -Path $fixtureParent -Force | Out-Null
$runRoot = Join-Path $fixtureParent ([guid]::NewGuid().ToString('N'))
$runRoot = [System.IO.Path]::GetFullPath($runRoot)
$parentFull = [System.IO.Path]::GetFullPath($fixtureParent).TrimEnd('\') + '\'
if (-not $runRoot.StartsWith($parentFull, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "Temporary test path escaped its dedicated parent: $runRoot"
}
New-Item -ItemType Directory -Path $runRoot | Out-Null
$testFailed = $false

function Invoke-CacheRootProcess {
    param([string]$Executable, [string[]]$Arguments, [string]$LogPath)
    $output = & $Executable @Arguments 2>&1
    $exitCode = $LASTEXITCODE
    $output | Set-Content -LiteralPath $LogPath -Encoding utf8
    $output | ForEach-Object { Write-Host $_ }
    if ($exitCode -ne 0) { throw "Test process failed with exit code ${exitCode}: $Executable" }
}

try {
    $libraryRoot = Join-Path $runRoot 'Library-Suite'
    $libraryResults = Join-Path $runRoot 'Library-Suite\results.txt'
    Invoke-CacheRootProcess $libraryExecutable @('--suite', $libraryRoot, $fixtureExecutable, $libraryExecutable, $libraryResults) (Join-Path $runRoot 'Library-Suite.stdout.txt')

    $libraryRestartRoot = Join-Path $runRoot 'Library-Restart'
    Invoke-CacheRootProcess $libraryExecutable @('--restart-create', $libraryRestartRoot, $fixtureExecutable) (Join-Path $runRoot 'Library-Restart-Create.stdout.txt')
    $libraryRestartResults = Join-Path $runRoot 'Library-Restart\results.txt'
    Invoke-CacheRootProcess $libraryExecutable @('--restart-verify', $libraryRestartRoot, $fixtureExecutable, $libraryRestartResults) (Join-Path $runRoot 'Library-Restart-Verify.stdout.txt')

    if ($CompareReference) {
        $referenceRoot = Join-Path $runRoot 'Original-Reference-Suite'
        $referenceResults = Join-Path $runRoot 'Original-Reference-Suite\results.txt'
        Invoke-CacheRootProcess $referenceExecutable @('--suite', $referenceRoot, $fixtureExecutable, $referenceExecutable, $referenceResults) (Join-Path $runRoot 'Original-Reference-Suite.stdout.txt')
        $referenceRestartRoot = Join-Path $runRoot 'Original-Reference-Restart'
        Invoke-CacheRootProcess $referenceExecutable @('--restart-create', $referenceRestartRoot, $fixtureExecutable) (Join-Path $runRoot 'Original-Restart-Create.stdout.txt')
        $referenceRestartResults = Join-Path $runRoot 'Original-Reference-Restart\results.txt'
        Invoke-CacheRootProcess $referenceExecutable @('--restart-verify', $referenceRestartRoot, $fixtureExecutable, $referenceRestartResults) (Join-Path $runRoot 'Original-Restart-Verify.stdout.txt')
        if (-not [System.Linq.Enumerable]::SequenceEqual([byte[]][System.IO.File]::ReadAllBytes($libraryResults), [byte[]][System.IO.File]::ReadAllBytes($referenceResults))) {
            throw 'Original and relocated suite transcripts differ.'
        }
        if (-not [System.Linq.Enumerable]::SequenceEqual([byte[]][System.IO.File]::ReadAllBytes($libraryRestartResults), [byte[]][System.IO.File]::ReadAllBytes($referenceRestartResults))) {
            throw 'Original and relocated process-restart results differ.'
        }
        Write-Host 'Original-versus-relocated comparison|PASS|suite and separate-process restart results match byte-for-byte'
    }
    Write-Host "CacheRoot $Configuration acceptance|PASS|fixtures=$runRoot"
}
catch {
    $testFailed = $true
    Write-Host "Test run failed: $_" -ForegroundColor Red
    Write-Host "Failure evidence retained at: $runRoot"
}
finally {
    if (-not $testFailed) {
        Remove-Item -LiteralPath $runRoot -Recurse -Force
    }
}
if ($testFailed) { exit 1 }
exit 0

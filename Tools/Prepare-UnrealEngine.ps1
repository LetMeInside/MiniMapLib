[CmdletBinding()]
param(
  [Parameter(Mandatory = $true)][string]$UnrealRoot,
  [Parameter(Mandatory = $true)][string]$ExpectedCommit,
  [Parameter(Mandatory = $true)][string]$CheckoutCommit
)

$ErrorActionPreference = 'Stop'
$ueRoot = [System.IO.Path]::GetFullPath($UnrealRoot)
if ($CheckoutCommit -ne $ExpectedCommit) {
  throw "Unreal source revision mismatch: expected pinned UE 5.6.1 commit $ExpectedCommit."
}

$buildVersionPath = Join-Path $ueRoot 'Engine/Build/Build.version'
if (-not (Test-Path -LiteralPath $buildVersionPath -PathType Leaf)) {
  throw "Pinned Unreal source is missing Engine/Build/Build.version: $buildVersionPath"
}

try {
  $buildVersion = Get-Content -LiteralPath $buildVersionPath -Raw -ErrorAction Stop | ConvertFrom-Json -ErrorAction Stop
}
catch {
  throw "Pinned Unreal source Build.version could not be read or parsed: $buildVersionPath. $($_.Exception.Message)"
}

if ($buildVersion.MajorVersion -ne 5 -or $buildVersion.MinorVersion -ne 6 -or $buildVersion.PatchVersion -ne 1) {
  throw 'Pinned Unreal source Build.version does not identify UE 5.6.1.'
}

Write-Host "Validated pinned UE 5.6.1 source at $ueRoot."
"MINIMAP_UNREAL_ENGINE_ROOT=$ueRoot\" | Out-File -FilePath $env:GITHUB_ENV -Append -Encoding utf8

$gitDependencies = Join-Path $ueRoot 'Engine/Binaries/DotNET/GitDependencies/win-x64/GitDependencies.exe'
if (-not (Test-Path -LiteralPath $gitDependencies -PathType Leaf)) {
  throw "Pinned GitDependencies executable is missing: $gitDependencies"
}

$ignorePath = Join-Path $ueRoot '.gitdepsignore'
$ignoreRules = @(
  '**',
  '!/Engine/Source/Programs/Shared/UnrealEngine.csproj.props',
  '!/Engine/Source/Programs/Shared/UnrealEngine.CSharp.targets',
  '!/Engine/Source/Programs/Shared/EpicGames.UBA/Library.props',
  '!/Engine/Source/Programs/Shared/EpicGames.Oodle/Sdk/2.9.10/win/redist/oo2core_9_win64.dll',
  '!/Engine/Source/Programs/Shared/EpicGames.Oodle/Sdk/2.9.10/win/redist/oo2core_9_win32.dll',
  '!/Engine/Source/Programs/Shared/EpicGames.Oodle/Sdk/2.9.10/winuwp/redist/oo2core_9_winuwparm64.dll',
  '!/Engine/Source/Programs/Shared/EpicGames.Horde/Protos/horde/log_rpc.proto',
  '!/Engine/Source/Programs/Shared/EpicGames.Horde/Protos/horde/log_rpc_messages.proto',
  '!/Engine/Binaries/DotNET/Ionic.Zip.Reduced.dll',
  '!/Engine/Plugins/Interchange/Runtime/Source/ThirdParty/Draco/lib/Win64/draco.lib'
)
[System.IO.File]::WriteAllText($ignorePath, (($ignoreRules -join "`n") + "`n"), [System.Text.UTF8Encoding]::new($false))

$expectedPaths = @(
  'Engine/Source/Programs/Shared/UnrealEngine.csproj.props',
  'Engine/Source/Programs/Shared/UnrealEngine.CSharp.targets',
  'Engine/Source/Programs/Shared/EpicGames.UBA/Library.props',
  'Engine/Source/Programs/Shared/EpicGames.Oodle/Sdk/2.9.10/win/redist/oo2core_9_win64.dll',
  'Engine/Source/Programs/Shared/EpicGames.Oodle/Sdk/2.9.10/win/redist/oo2core_9_win32.dll',
  'Engine/Source/Programs/Shared/EpicGames.Oodle/Sdk/2.9.10/winuwp/redist/oo2core_9_winuwparm64.dll',
  'Engine/Source/Programs/Shared/EpicGames.Horde/Protos/horde/log_rpc.proto',
  'Engine/Source/Programs/Shared/EpicGames.Horde/Protos/horde/log_rpc_messages.proto',
  'Engine/Binaries/DotNET/Ionic.Zip.Reduced.dll',
  'Engine/Plugins/Interchange/Runtime/Source/ThirdParty/Draco/lib/Win64/draco.lib'
)
$dryRunOutput = @(& $gitDependencies "--root=$ueRoot" '--dry-run' '--no-cache' 2>&1)
$dryRunExitCode = $LASTEXITCODE
foreach ($line in $dryRunOutput) { Write-Host "$line" }
if ($dryRunExitCode -ne 0) { throw "GitDependencies dry-run failed with exit code $dryRunExitCode." }
$plannedActions = @(
  foreach ($line in $dryRunOutput) {
    $match = [regex]::Match("$line", '^(Add|Update|Remove) (.+)$')
    if ($match.Success) { [pscustomobject]@{ Action = $match.Groups[1].Value; Path = $match.Groups[2].Value } }
  }
)
$actualPaths = @($plannedActions | ForEach-Object { $_.Path } | Sort-Object -CaseSensitive)
$sortedExpectedPaths = @($expectedPaths | Sort-Object -CaseSensitive)
$plannedSummary = @($plannedActions | ForEach-Object { "$($_.Action) $($_.Path)" }) -join '; '
if ($plannedActions.Count -ne $expectedPaths.Count -or @($plannedActions | Where-Object { $_.Action -cne 'Add' }).Count -ne 0 -or (@($actualPaths) -join "`n") -cne (@($sortedExpectedPaths) -join "`n")) {
  throw "GitDependencies dry-run did not unambiguously select exactly the expected files. Planned actions: $plannedSummary"
}

$checkoutVolume = [System.IO.Path]::GetPathRoot($ueRoot)
$availableBytes = ([System.IO.DriveInfo]::new($checkoutVolume)).AvailableFreeSpace
$minimumFreeBytes = 4GB
Write-Host "Available space on Unreal checkout volume $checkoutVolume`: $availableBytes bytes"
if ($availableBytes -lt $minimumFreeBytes) { throw "Insufficient free space for bounded GitDependencies installation: require at least $minimumFreeBytes bytes." }
& $gitDependencies "--root=$ueRoot" '--no-cache'
$installExitCode = $LASTEXITCODE
if ($installExitCode -ne 0) { throw "GitDependencies installation failed with exit code $installExitCode." }
foreach ($relativePath in $expectedPaths) {
  $dependencyPath = Join-Path $ueRoot $relativePath
  if (-not (Test-Path -LiteralPath $dependencyPath -PathType Leaf)) { throw "GitDependencies did not install required file: $dependencyPath" }
  $dependency = Get-Item -LiteralPath $dependencyPath
  if ($dependency.Length -eq 0) { throw "GitDependencies installed an empty file: $dependencyPath" }
  Write-Host "$($dependency.FullName) - $($dependency.Length) bytes"
}

$buildScript = Join-Path $ueRoot 'Engine/Build/BatchFiles/Build.bat'
if (-not (Test-Path -LiteralPath $buildScript -PathType Leaf)) { throw "UnrealBuildTool entry point is missing: $buildScript" }
Push-Location $ueRoot
try {
  & $buildScript '-Mode=UnrealHeaderTool' '-Target=UnrealGame Win64 Shipping'
  $uhtExitCode = $LASTEXITCODE
  if ($uhtExitCode -ne 0) {
    $uhtLogPath = Join-Path $ueRoot 'Engine/Programs/UnrealHeaderTool/Saved/Logs/UnrealHeaderTool.log'
    if (Test-Path -LiteralPath $uhtLogPath -PathType Leaf) {
      Write-Host "UnrealHeaderTool diagnostic log: $uhtLogPath"
      try { Write-Host (Get-Content -LiteralPath $uhtLogPath -Raw -ErrorAction Stop) }
      catch { Write-Warning "Could not read UnrealHeaderTool diagnostic log: $($_.Exception.Message)" }
    }
    else { Write-Warning "UnrealHeaderTool diagnostic log was not found: $uhtLogPath" }
    throw "UnrealHeaderTool development mode failed with exit code $uhtExitCode."
  }
}
finally { Pop-Location }

$requiredGeneratedHeaders = @(
  'Engine/Intermediate/Build/Win64/UnrealGame/Inc/CoreUObject/UHT/InstancedStruct.generated.h',
  'Engine/Intermediate/Build/Win64/UnrealGame/Inc/InputCore/UHT/InputCoreTypes.generated.h',
  'Engine/Intermediate/Build/Win64/UnrealGame/Inc/CoreOnline/UHT/CoreOnline.generated.h',
  'Engine/Intermediate/Build/Win64/UnrealGame/Inc/StateStream/UHT/StateStreamHandle.generated.h',
  'Engine/Intermediate/Build/Win64/UnrealGame/Inc/PhysicsCore/UHT/ChaosEngineInterface.generated.h',
  'Engine/Intermediate/Build/Win64/UnrealGame/Inc/NetCore/UHT/NetEnums.generated.h',
  'Engine/Intermediate/Build/Win64/UnrealGame/Inc/SlateCore/UHT/SlateEnums.generated.h'
)
foreach ($relativePath in $requiredGeneratedHeaders) {
  $headerPath = Join-Path $ueRoot $relativePath
  if (-not (Test-Path -LiteralPath $headerPath -PathType Leaf)) { throw "UnrealHeaderTool did not produce required shared generated header: $headerPath" }
}
Write-Host 'Verified required shared UnrealGame generated headers.'

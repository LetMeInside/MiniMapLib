# Building sprite pixel-row test

This permanent standalone test exercises `BuildingSpriteReadbackPixelRows::CopyPackedRows`, including row pitch and packed pixel copying. It does not initialize Unreal, execute native readback, verify GPU retirement, or establish rendered-pixel equivalence.

From the MiniMapLib solution directory, run the existing PowerShell runner in either configuration:

```powershell
Unblock-File .\Tests\BuildingSpriteReadback\Run-BuildingSpriteReadbackRowsTests.ps1
.\Tests\BuildingSpriteReadback\Run-BuildingSpriteReadbackRowsTests.ps1 -Configuration Debug
```

```powershell
Unblock-File .\Tests\BuildingSpriteReadback\Run-BuildingSpriteReadbackRowsTests.ps1
.\Tests\BuildingSpriteReadback\Run-BuildingSpriteReadbackRowsTests.ps1 -Configuration Release
```

The runner builds `BuildingSpriteReadbackRowsTests.vcxproj`, executes the resulting test binary, and returns a failing exit code if either step fails. The project uses the existing MSVC v143 toolset and C++20. CI runs both configurations after the Release library build and before the MiniMap host build.

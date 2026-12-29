# Building sprite readback and presentation contract tests

This permanent standalone test exercises `BuildingSpriteReadbackPixelRows::CopyPackedRows`, including row pitch and packed pixel copying. It also checks that stable readback binding availability remains valid from a worker/render thread without invoking game-thread initialization, that unavailable or incomplete bindings are rejected, and that exact texture identities and all three textured batch acknowledgment values remain distinct.

The portable test does not initialize Unreal or execute native readback. It cannot verify the exact immutable Building snapshot preflight, CSS upload-fence readiness, Slate element insertion versus culling, GPU retirement, or rendered-pixel equivalence. Owner runtime qualification must cover those native behaviors.

From the MiniMapLib solution directory, run the existing PowerShell runner in either configuration:

```powershell
Unblock-File .\Tests\BuildingSpriteReadback\Run-BuildingSpriteReadbackRowsTests.ps1
.\Tests\BuildingSpriteReadback\Run-BuildingSpriteReadbackRowsTests.ps1 -Configuration Debug
```

```powershell
Unblock-File .\Tests\BuildingSpriteReadback\Run-BuildingSpriteReadbackRowsTests.ps1
.\Tests\BuildingSpriteReadback\Run-BuildingSpriteReadbackRowsTests.ps1 -Configuration Release
```

The runner builds `BuildingSpriteReadbackRowsTests.vcxproj`, executes the resulting test binary, and returns a failing exit code if either step fails. The project uses the existing MSVC v143 toolset and C++20. CI runs both configurations after the Release library build and before the consumer build.

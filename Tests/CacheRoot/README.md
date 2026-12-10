# CacheRoot automated tests

This standalone test project exercises the Windows CacheRoot implementation without adding it to MiniMapLib or consumer builds. It uses a small C++ harness, Windows filesystem APIs, and controlled PE executables containing valid VERSIONINFO resources. No third-party test framework is used.

## Run the permanent suite

The matching MiniMapLib static archive must already exist at `bin\x64\Debug\MiniMapLib.lib` or `bin\x64\Release\MiniMapLib.lib`. The runner builds the VERSIONINFO fixture and test executable, runs the suite, and performs a persistent-restart check using two separate test process invocations.

```powershell
Unblock-File .\Run-CacheRootTests.ps1
.\Run-CacheRootTests.ps1 -Configuration Debug

Unblock-File .\Run-CacheRootTests.ps1
.\Run-CacheRootTests.ps1 -Configuration Release
```

The runner exits nonzero when a build, required case, process-restart check or optional reference comparison fails. Successful temporary test roots are removed. A failed run keeps the unique fixture root and captured process output under `%TEMP%\MiniMapLib-CacheRoot-Tests` for diagnosis.

## Compare with the preserved M4 source

The reference build is optional. It compiles the original `CacheRoot.cpp` and original header into a separate executable, with `MODLOADER_CLIENT_BUILD`, and never links that executable to MiniMapLib. The normal permanent suite links the actual `MiniMapLib.lib` archive. The executables use separate object and output directories to avoid duplicate symbols.

```powershell
Unblock-File .\Run-CacheRootTests.ps1
.\Run-CacheRootTests.ps1 -Configuration Debug -CompareReference -OriginalSourceDirectory 'C:\Modding\StarRupture\MiniMap\Research\CacheRoot-M4-Original'
```

The permanent suite itself needs only MiniMapLib source and the selected prebuilt library archive. It does not depend on the original MiniMap source tree; only `-CompareReference` does.

## Coverage

Named cases cover cold and warm initialization, separate-process persistent restart, malformed size/truncation/magic/version metadata, graphics and executable identity mismatch, real repeatable BCrypt/PE VERSIONINFO fingerprints, missing and invalid executable fingerprint handling, configured startup clearing, disabled/enabled/failed one-shot exit clearing, callback order and observations, failed owner clearing, deterministic publication/removal failures, preexisting `CacheInfo.tmp`, relative-root rejection, and extended drive/UNC/device path behavior.

The mock owner callback creates Terrain and Buildings sentinel files, records its invocation count, requested clear policy, CacheInfo visibility, admission state, Terrain-before-Buildings order and result, and removes both isolated owner directories. It never uses the live MiniMap cache.

ACL-denied path behavior is reported as skipped because it depends on machine policy; the suite does not change ACLs or require administrator access. Failures requiring injected Win32/BCrypt errors or memory exhaustion are not deterministically inducible without production hooks and are not simulated. The suite does cover reproducible owner callback, metadata publication and stale metadata removal failures.

The controlled VERSIONINFO fixtures make identity generation repeatable. Each CacheInfo record is checked as 48 bytes with `MMCACHE1`, format version 1 and graphics revision 2. Original and relocated executable transcripts include exact metadata bytes and callback observations and must match byte-for-byte in reference mode.

## Limits

The tests exercise CacheRoot and its callback contract. They do not execute MiniMap's real TerrainService or BuildingMapService, StarRupture shutdown quiescence, Unreal rendering, or map presentation. Those host-level behaviors remain source-reviewed and require in-game acceptance if runtime validation is needed.

# ZenRenderLang Reproducible Handoff Guide

Reproducible build, packaging, external-consumer, and verification guide for **ZenRenderLang (ZRL) `0.2.0`** in `E:/Dev/ZenRenderLang` (branch `codex/zenrenderlang-v1`, no remotes).

- **Authoritative plan:** [ZenRenderLangPlan.md](ZenRenderLangPlan.md)
- **Independent manager review log & recorded hashes:** [Review.md](Review.md)
- **Language specification:** [LanguageSpec.md](LanguageSpec.md) · **Usage guide:** [UsageGuide.md](UsageGuide.md)

Final milestone acceptance, tree/artifact hashes, and signoff are recorded exclusively by the manager in [Review.md](Review.md) and [ZenRenderLangPlan.md](ZenRenderLangPlan.md).

---

## 1. Toolchain and Environment

| Component | Tested setup | Compatibility notes |
| --- | --- | --- |
| OS & Shell | Windows 11 x64, MSVC x64 Developer PowerShell | `.gitattributes` pins `*.zrl` and shader fixtures (`*.comp`, `*.vert`, `*.frag`, `*.glsl`) to `eol=lf` so `core.autocrlf=true` checkouts preserve multiline `.zrl` fixtures spliced by stock tests. |
| C++ Compiler | MSVC `19.51.36256` x64 (VS 18 2026), C++20 | Compiled with `/W4 /permissive- /utf-8` (non-MSVC: `-Wall -Wextra`). |
| CMake | `4.4.2` | **Manual configure** (`CMakeLists.txt`, `Examples/InstalledConsumer/CMakeLists.txt`) is **CMake 3.24+ compatible**. **VS 18 presets** in `CMakePresets.json` require **CMake 4.2+** (`Visual Studio 18 2026` generator). |
| Ninja (optional) | Bundled VS Ninja (`C:/Program Files/Microsoft Visual Studio/18/Professional/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe`) | Pass `-DCMAKE_MAKE_PROGRAM=<ninja.exe>` if `ninja` is not on `PATH`. |
| Vulkan SDK | `1.4.357.0` (`C:\VulkanSDK\1.4.357.0`) | Required at configure/build time for **all** builds (including `zrl-minimal`) because `ZenRHI::Core` links `Vulkan::SPIRV-Tools`. `zrl-minimal` and `ZenRenderLang::Compiler` do not link `ZenRHI::Vulkan` and do not open a GPU device at runtime. |
| GPU (tested) | NVIDIA RTX 5080 (driver `621.47`) | Offscreen Vulkan execution with validation layers; no visible window required. |

---

## 2. Local Dependencies and Working Tree Drift

Sibling `E:/Dev/ZenEngine` checkouts (`0.2.0` release series) are strictly **read-only**; zero files in `ZenEngine` or its submodules were modified by `ZenRenderLang`. Full 40-character commit hashes and binary diff digests are recorded in [Review.md](Review.md#dependency-baseline).

| Repository | Baseline | Working tree state & drift | Used by ZRL |
| --- | --- | --- | --- |
| `E:/Dev/ZenEngine` | `aa8359e0` | Dirty: `Docs/HybridGI/HWRTMaterialAndGICleanupPlan.md`, `Docs/ZenRenderGIRefinementPlan.md` (also edited outside ZRL during M0), dirty submodules `ZenRender` & `ZenTest`, untracked `Tools/prepare_transmissive_gltf.py`. | Sibling layout & `External/`. |
| `E:/Dev/ZenEngine/ZenFoundation` | `e634082` | Clean at baseline. | Transitive (`ZenFoundation::Foundation`, ABI `0.2`). |
| `E:/Dev/ZenEngine/ZenRHI` | `8d21fd0` | Clean at baseline. | `ZenRHI::Core` transitive; `ZenRHI::Vulkan` in GPU examples/tests only. |
| `E:/Dev/ZenEngine/ZenRender` | `2b44b2f` | Dirty: uncommitted local GI work (`Include/ZenRender/Features/{GI/GlossyReflections.h,Shared/ScreenProbeGI.h}`, `Shaders/VoxelGI/*`, `Source/Features/GI/*`, `Source/Renderer/ShaderPrograms.cpp`); external GI shader/test diffs drifted between M0 and M3. Stock C++ vs ZRL parity tests always run against the same local binary/shader snapshot. | `Renderer` (compiler), `Features` (CLI/tests), `RenderCore` (optional stock validation). |
| `E:/Dev/ZenEngine/ZenAssetProcessor` | `3998523` | Clean at baseline. | Not linked. |
| `E:/Dev/ZenEngine/ZenTest` | `2800e8a` | Dirty (`Playgrounds/PG06_DynamicTemporal/wall_flicker.py`, `RenderCore/GPU/Modules/HybridGIPassListTests.inl`). | Not linked. |
| `E:/Dev/ZenEngine/ZenSample` | `4bbb2df` | Clean at baseline. | Not linked. |
| `E:/Dev/ZenEngine/External` | Local read-only | Provides `spdlog`, `vma`, `volk`, `spirv-reflect`, `glm` offline. | `CMake/LocalDependencies.cmake` / `FETCHCONTENT_SOURCE_DIR_*`. |

---

## 3. Builds from Source Checkout

Keep all build directories, logs, and temporary outputs inside ignored `build/`.

### 3.1 Visual Studio 18 2026 Presets (CMake 4.2+)

Minimal CPU-only (no Editor, RenderCore, `ZenRHI::Vulkan`, or GPU device at runtime; Vulkan SDK still required at build time for `ZenRHI::Core`):

```powershell
cmake --preset zrl-minimal
cmake --build --preset zrl-minimal
ctest --preset zrl-minimal -L unit --output-on-failure --no-tests=error

cmake --build --preset zrl-minimal-debug
ctest --preset zrl-minimal-debug -L unit --output-on-failure --no-tests=error
```

Full validation (adds optional `ZenRender::RenderCore` stock profile and offscreen Vulkan GPU tests while keeping `ZenRenderLang::Compiler` CPU-only):

```powershell
cmake --preset zrl-validation
cmake --build --preset zrl-validation
ctest --preset zrl-validation -L unit --output-on-failure --no-tests=error
ctest --preset zrl-validation -L gpu --output-on-failure --no-tests=error
```

### 3.2 Ninja Multi-Config & Manual CMake 3.24+ Configure

Preset override with `Ninja Multi-Config` (CMake 4.2+; in Windows PowerShell 5.1 pass `-A '""'` so the empty argument is preserved):

```powershell
cmake --preset zrl-validation -B build/zrl-ninja-full -G "Ninja Multi-Config" -A '""' -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build build/zrl-ninja-full --config Release --parallel 12
ctest --test-dir build/zrl-ninja-full -C Release -L unit --output-on-failure --no-tests=error
ctest --test-dir build/zrl-ninja-full -C Release -L gpu --output-on-failure --no-tests=error
```

Direct manual configure (CMake 3.24+ compatible, no presets required):

```powershell
cmake -S E:/Dev/ZenRenderLang -B build/manual-minimal -G "Ninja Multi-Config" `
      -DZEN_RENDER_SOURCE_DIR=E:/Dev/ZenEngine/ZenRender `
      -DZEN_RHI_SOURCE_DIR=E:/Dev/ZenEngine/ZenRHI `
      -DZEN_FOUNDATION_SOURCE_DIR=E:/Dev/ZenEngine/ZenFoundation `
      -DZEN_EXTERNAL_DIR=E:/Dev/ZenEngine/External `
      -DFETCHCONTENT_FULLY_DISCONNECTED=ON `
      -DZRL_BUILD_CLI=ON -DZRL_BUILD_TESTS=ON -DZRL_BUILD_EXAMPLES=ON `
      -DZRL_BUILD_STOCK_PROFILE=OFF -DZRL_BUILD_GPU_TESTS=OFF -DZRL_INSTALL=OFF `
      -DZENRENDER_BUILD_RENDERER=ON -DZENRENDER_BUILD_FEATURES=ON `
      -DZENRENDER_BUILD_RENDERCORE=OFF -DZENRENDER_BUILD_RUNTIME=OFF -DZENRENDER_BUILD_SCENE=OFF
cmake --build build/manual-minimal --config Release --parallel 12
ctest --test-dir build/manual-minimal -C Release -L unit --output-on-failure --no-tests=error
```

---

## 4. Offline Dependency Release SDK, Clean ZRL Package, and External Client

### 4.1 Build and Install the Dependency Release SDK Offline

Installing `ZenRender` with `-DZENRENDER_INSTALL=ON` cascades installation of `ZenFoundation` (`spdlog`) and `ZenRHI` (`Core` + `Vulkan`), embedding `spirv-reflect`, `volk`, and `vma` privately from local `E:/Dev/ZenEngine/External`:

```powershell
$sdkBuild  = "E:/Dev/ZenRenderLang/build/sdk-deps"
$sdkPrefix = "E:/Dev/ZenRenderLang/build/sdk-prefix"

cmake -S E:/Dev/ZenEngine/ZenRender -B $sdkBuild -G Ninja `
      -DCMAKE_BUILD_TYPE=Release `
      "-DCMAKE_INSTALL_PREFIX=$sdkPrefix" `
      -DZENRENDER_INSTALL=ON `
      -DZENRENDER_BUILD_RENDERER=ON `
      -DZENRENDER_BUILD_FEATURES=ON `
      -DZENRENDER_BUILD_TESTS=OFF `
      -DZENRENDER_BUILD_EXAMPLES=OFF `
      -DZENRHI_BUILD_TESTS=OFF `
      -DZENRHI_BUILD_EXAMPLES=OFF `
      -DZENFOUNDATION_BUILD_TESTS=OFF `
      -DZEN_FOUNDATION_SOURCE_DIR=E:/Dev/ZenEngine/ZenFoundation `
      -DZEN_RHI_SOURCE_DIR=E:/Dev/ZenEngine/ZenRHI `
      -DFETCHCONTENT_SOURCE_DIR_SPDLOG=E:/Dev/ZenEngine/External/spdlog `
      -DFETCHCONTENT_SOURCE_DIR_VMA=E:/Dev/ZenEngine/External/vma `
      -DFETCHCONTENT_SOURCE_DIR_VOLK=E:/Dev/ZenEngine/External/volk `
      -DFETCHCONTENT_SOURCE_DIR_SPIRV_REFLECT=E:/Dev/ZenEngine/External/spirv-reflect `
      -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build $sdkBuild --parallel 12
cmake --install $sdkBuild
```

### 4.2 Build and Install Clean `ZenRenderLang` Package (No Source Paths)

Omit all `ZEN_*_SOURCE_DIR` and `ZEN_EXTERNAL_DIR` flags so `ZenRender` resolves exclusively from `$sdkPrefix` (`-DZRL_BUILD_CLI=OFF` requires only `ZenRender` component `Renderer`):

```powershell
$zrlPkgBuild  = "E:/Dev/ZenRenderLang/build/zrl-pkg"
$zrlPkgPrefix = "E:/Dev/ZenRenderLang/build/zrl-prefix"

cmake -S E:/Dev/ZenRenderLang -B $zrlPkgBuild -G Ninja `
      -DCMAKE_BUILD_TYPE=Release `
      "-DCMAKE_PREFIX_PATH=$sdkPrefix" `
      "-DCMAKE_INSTALL_PREFIX=$zrlPkgPrefix" `
      -DZRL_INSTALL=ON `
      -DZRL_BUILD_CLI=ON `
      -DZRL_BUILD_TESTS=OFF `
      -DZRL_BUILD_EXAMPLES=OFF
cmake --build $zrlPkgBuild --parallel 12
cmake --install $zrlPkgBuild
```

Installed layout: `lib/cmake/ZenRenderLang/`, `include/ZenRenderLang/`, `bin/zrlc.exe`, `share/doc/ZenRenderLang/{LanguageSpec.md,UsageGuide.md}`, and `share/ZenRenderLang/examples/`.

### 4.3 External Client Outside Both Source Trees (Zero Source Paths)

Copy `InstalledConsumer` into a fresh GUID-named directory under `$env:TEMP`, clear source-override environment variables, and quote the entire `-DCMAKE_PREFIX_PATH` argument so PowerShell preserves the semicolon list:

```powershell
$workRoot    = Join-Path $env:TEMP ("zrl-client-" + [Guid]::NewGuid().ToString("N"))
$clientSrc   = Join-Path $workRoot "src"
$clientBuild = Join-Path $workRoot "build"
New-Item -ItemType Directory -Path $workRoot | Out-Null

Copy-Item -Recurse "$zrlPkgPrefix/share/ZenRenderLang/examples/InstalledConsumer" $clientSrc

Remove-Item Env:ZEN_RENDER_SOURCE_DIR,Env:ZEN_RHI_SOURCE_DIR,Env:ZEN_FOUNDATION_SOURCE_DIR,Env:ZEN_EXTERNAL_DIR -ErrorAction SilentlyContinue

cmake -S $clientSrc -B $clientBuild -G Ninja `
      -DCMAKE_BUILD_TYPE=Release `
      "-DCMAKE_PREFIX_PATH=$zrlPkgPrefix;$sdkPrefix" `
      -DBUILD_TESTING=ON
cmake --build $clientBuild --parallel 12
ctest --test-dir $clientBuild -L unit --output-on-failure --no-tests=error
ctest --test-dir $clientBuild -L gpu --output-on-failure --no-tests=error
```

Inspect `$clientBuild/CMakeCache.txt` and `$clientBuild/build.ninja` to confirm zero paths reference `E:/Dev/ZenEngine` or `E:/Dev/ZenRenderLang/{Include,Source}`.

---

## 5. CTest Labels and Verification Matrix

### 5.1 CTest Labels

| Label | Configuration | Count | Tests |
| --- | --- | --- | --- |
| `unit` | `zrl-minimal` (Release & Debug) | 25 | `ZenRenderLangMinimalConsumer`, `ZenRenderLangSkeletonTests`, `ZenRenderLangFrontendTests`, `ZenRenderLangCompositionTests`, `ZenRenderLangAuthoredComputeTransferTests`, `ZenRenderLangAuthoredRasterTests`, `ZenRenderLangTemporalUnitTests`, `ZenRenderLangReloadUnitTests`, and 17 `ZenRenderLangCli*` checks/inspections. |
| `unit` | `zrl-validation` (Release & Debug) | 29 | All 25 minimal `unit` tests plus `ZenRenderLangStockProfileTests`, `ZenRenderLangCliCheckStockFlat`, `ZenRenderLangCliCheckStockGroupedGI`, and `ZenRenderLangCliInspectStockGroupedGI`. |
| `gpu` | `zrl-validation` (Release) | 20 (`RUN_SERIAL`) | 4 modes (`inline`/`threaded` x `async off`/`on`) each for `ZenRenderLangTwoViewsGpu.*` (4), `ZenRenderLangComputeTransferGpu.*` (4), `ZenRenderLangRasterMixedGpu.*` (4), `ZenRenderLangTemporalGpu.*` (4), and `ZenRenderLangStockSceneGpu.*` (4). |
| `unit`, `gpu` | External `InstalledConsumer` | 1 `unit`, 4 `gpu` | `InstalledConsumer.cpu` (`unit`) and `InstalledConsumer.gpu.{inline,threaded}.async_{off,on}` (`gpu`). |

### 5.2 Verification Matrix (Independent Results in [Review.md](Review.md))

| Plan area ([Plan §1 & §6](ZenRenderLangPlan.md)) | CTest / target coverage | Review record |
| --- | --- | --- |
| CPU-only compiler isolation | `zrl-minimal` (`ZenRenderLangMinimalConsumer`, `zrlc`, 25/25 `unit`); links only `ZenRender::Renderer` (no GPU device, `ZenRHI::Vulkan`, RenderCore, or Editor) | [Review.md (M0–M1, M7)](Review.md) |
| Diagnostics, bounds & ASan | `ZenRenderLangFrontendTests`, `ZenRenderLangReloadUnitTests`, MSVC ASan Release probes | [Review.md (M1, M7)](Review.md) |
| Two-view composition & export | `ZenRenderLangCompositionTests`, `ZenRenderLangTwoViewsGpu.*` | [Review.md (M2)](Review.md) |
| Stock scene parity & server policy | `ZenRenderLangStockProfileTests`, `ZenRenderLangStockSceneGpu.*` (10 inputs, 18 features, flat + GI subgraph, PBR & settled GI, `RendererServer` negatives) | [Review.md (M3, M7)](Review.md) |
| Authored compute/transfer & fixed host | `ZenRenderLangComputeHost`, `ZenRenderLangAuthoredComputeTransferTests`, `ZenRenderLangComputeTransferGpu.*` | [Review.md (M4)](Review.md) |
| Authored fullscreen raster & mixed graph | `ZenRenderLangRasterHost`, `ZenRenderLangAuthoredRasterTests`, `ZenRenderLangRasterMixedGpu.*` | [Review.md (M5)](Review.md) |
| Temporal resources & error recovery | `ZenRenderLangTemporalUnitTests`, `ZenRenderLangTemporalGpu.*` | [Review.md (M6)](Review.md) |
| Live reload & editor interoperability | `ZenRenderLangReloadUnitTests`, `ZenRenderLangStockProfileTests` (headless `FeatureGraphDocument` probe in [Review.md](Review.md)) | [Review.md (M7)](Review.md) |
| Third-party installed consumer | `Examples/InstalledConsumer` (`InstalledConsumer.cpu`, `InstalledConsumer.gpu.*`) outside both trees | [Review.md (M7)](Review.md) |

---

## 6. Known Limitations

- **External shaders only:** `.zrl` does not compile GPU shader source; shaders stay in GLSL/SPIR-V via `HostContract`.
- **Single feature body kind:** A feature body is either a composition of steps or a list of passes (compositions may call pass-defined features).
- **No `.zenpipeline` export of pass-defined features:** `.zenpipeline` stores graph references only (`ZRL7xxx` rejects exporting authored pass factories). Ship `.zrl` + SPIR-V and compile on load; composition-only pipelines export and load with the native registry alone.
- **No source-preserving visual round-trip editing:** `.zrl` is source of truth; ZenEditor stores layout in `.zenpipeline.layout` and exports visual edits to a separate `.zenpipeline`. ZenEditor's GUI is an ImGui application rather than a headless library.
- **Trusted stock server boundary:** `RendererServer::ConfigureScenePipeline` enforces the native `CreateScenePipeline` registry and rejects unknown external pass features safely; run authored pass features on generic `zen::rc::Renderer`.
- **Fullscreen raster scope:** Authored raster passes support fullscreen draws with an explicit host coverage guarantee and SPIR-V discard rejection; scene draw-list construction stays in native features.
- **No built-in file watcher daemon:** Host tooling owns file watching and calls `SourceSnapshot` + `ReloadCoordinator`.
- **Process-local registry hashing & opt-in history reuse:** `ComputeRegistryHash` is process-local; bump `HostContract::contractRevision` (plus `ProgramContract::revision` / `policyRevision`) on host-type or callback swaps. History reuse across `Renderer::Configure` defaults to off (`allowHistoryReuse = false`).
- **Hardware coverage note:** On RTX 5080, hardware-RT screen-probe GI was exercised for the stock scene; compute-fallback GI was not selected by this GPU. Vulkan validation layers emit two benign instance-extension availability warnings on driver `621.47` with zero VUID errors (see [Review.md](Review.md)).

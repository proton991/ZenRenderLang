# ZenRenderLang Usage Guide

This guide explains how to author `.zrl` effects with the fixed compute host, configure shaders and host contracts, interpret diagnostics, reload graphs safely at runtime, interoperate with stock scene assets and ZenEditor, migrate C++ code to ZRL, and consume an installed `ZenRenderLang` SDK package.

For formal syntax, lexical rules, and ZenRender API mappings, see [LanguageSpec.md](LanguageSpec.md).

---

## 1. Authoring a new effect with the fixed compute host

`ZenRenderLangComputeHost` (`Examples/ComputeHost/Main.cpp`) is a fixed GPU application binary with zero hardcoded `.zrl` feature or pipeline names. You can author and run new compute/transfer effects purely in `.zrl` without recompiling the application.

### Fixed host interface

**Registered host input types:**

| ZRL input type | C++ host type | Bound automatically by `ZenRenderLangComputeHost` |
| --- | --- | --- |
| `ReadbackBuffer` | `zen::RHIResourcePtr<zen::RHIBuffer>` | CPU-readable transfer-destination buffer (`--elements N` uint32s) |
| `RawBuffer` | `zen::RHIBuffer*` | CPU-write / GPU-read storage + transfer-src buffer (`--elements N` uint32s) |
| `image` | `zen::RHIResourcePtr<zen::RHITexture>` | `RGBA8_UNORM` 2D texture (`--width W --height H`) |
| `RawTexture` | `zen::RHITexture*` | Raw pointer to the same 2D texture |
| `Color` | `zen::Color` | Host clear/tint color |
| `uint32` | `uint32_t` | `--elements N` |
| `float` | `float` | `--float F` |
| `bool` | `bool` | `--flag 0\|1` |

**Preloaded shader programs and binding contracts:**

| Program name | Workgroup | Domain / Bounds | Bindings (`set = 1`) |
| --- | --- | --- | --- |
| `"WritePattern"` | `(64, 1, 1)` | 1D, **unguarded** (exact multiple of 64 required) | `storage_buffer("Pattern")` (write, 4 B stride; writes `17*i + 3`) |
| `"WritePatternGuarded"` | `(64, 1, 1)` | 1D, bounds-checked via `"Params"` | `storage_buffer("Pattern")` (write, 4 B), `value("Params")` (`uint32` count) |
| `"AddOffsetGuarded"` | `(64, 1, 1)` | 1D, bounds-checked via `"Params"` | `storage_buffer("InputPattern")` (read, 4 B), `storage_buffer("OutputPattern")` (write, 4 B), `value("Params")` (`uint32`), `value("OffsetParams")` (`uint32` added to each element) |
| `"FillImageGuarded"` | `(8, 8, 1)` | 2D, bounds-checked | `storage_image("OutImage")` (`RGBA8_UNORM`, write), `value("BiasParams")` (`uint32`) |

### Worked example: two-pass offset effect

Save this as `MyOffsetEffect.zrl` (no C++ edits required):

```zrl
feature PatternPlusOffset
{
    input  readback: ReadbackBuffer;
    input  count:    uint32;
    output data:     buffer;

    setting addOffset: uint32 = 100 range 0 .. 10000;

    transient baseBuf: buffer
    {
        size:  count * 4;
        usage: [StorageBuffer];
    };

    transient shiftedBuf: buffer
    {
        size:  count * 4;
        usage: [StorageBuffer, TransferSrcBuffer];
    };

    import dst = buffer(readback, contents: undefined);

    version baseWritten    = next(baseBuf);
    version shiftedWritten = next(shiftedBuf);
    version dstWritten     = next(dst);

    pass GenerateBase: compute
    {
        program: "WritePatternGuarded";
        allow_culling;
        bind storage_buffer("Pattern") = baseWritten full_write;
        bind value("Params")           = count;
        dispatch(ceil_div(count, 64), 1, 1) workgroup(64, 1, 1);
    }

    pass ApplyOffset: compute
    {
        program: "AddOffsetGuarded";
        allow_culling;
        bind storage_buffer("InputPattern")  = baseWritten;
        bind storage_buffer("OutputPattern") = shiftedWritten full_write;
        bind value("Params")                 = count;
        bind value("OffsetParams")           = setting.addOffset;
        dispatch(ceil_div(count, 64), 1, 1) workgroup(64, 1, 1);
    }

    pass CopyOut: transfer
    {
        copy_buffer(shiftedWritten -> dstWritten,
                    src_offset: 0,
                    dst_offset: 0,
                    size:       count * 4);
    }

    output data = dstWritten;
}

pipeline MyOffsetPipeline
{
    input readback: ReadbackBuffer;
    input count:    uint32;

    step Effect: PatternPlusOffset
    {
        readback = readback;
        count    = count;
    }

    result Effect.data;
}
```

### Offline check, inspection, and GPU run

```powershell
# 1. Offline CPU check against the fixed compute profile (no GPU device required)
zrlc check --profile compute MyOffsetEffect.zrl

# 2. Offline feature-graph inspection (lists required programs, authored features, dependencies)
zrlc inspect --profile compute MyOffsetEffect.zrl

# 3. Execute on Vulkan with odd element count and verify 17*i + 3 + 100
ZenRenderLangComputeHost MyOffsetEffect.zrl --elements 133 --verify-offset 100 --threaded --async on
```

### Raster host visual output (Windows)

`ZenRenderLangRasterHost` (`Examples/RasterHost/Main.cpp`) runs raster and mixed compute+raster `.zrl` pipelines and reuses the single RGBA8 readback per target for optional Windows visual output (releasing GPU resources before opening any preview window):

- **Interactive default:** When run on Windows with `stdout` connected to an interactive console, a native Win32 preview window opens automatically showing all rendered targets side by side at their true aspect ratio (resizable; close window or press `Esc` to exit).
- **Nonblocking automation:** Preview is disabled automatically when `stdout` is redirected/piped or when `--expect-fail`, `--no-show`, or `--output` is passed.
- **`--show` / `--no-show`:** Force preview on (even when `stdout` is redirected or combined with `--output`) or explicitly disable it.
- **`--output <file.png>`:** Save RGBA8 output(s) as PNG via WIC (`file.png` for a single target; `file.png`, `file-1.png`, ... for multiple targets) and print actual output paths and FNV-1a hashes. Output paths must end in `.png` and cannot overwrite the input `.zrl`.
- **Platform support:** `--show` and `--output` are Windows-only and are rejected on other platforms.

```powershell
# Interactive preview window on Windows (shows targetA and targetB side by side)
ZenRenderLangRasterHost Examples/RasterHost/MixedComputeRaster.zrl --width 320 --height 180 --flag 1

# Nonblocking PNG export (writes out.png and out-1.png)
ZenRenderLangRasterHost Examples/RasterHost/MixedComputeRaster.zrl --width 320 --height 180 --flag 1 --output out.png
```

---

## 2. Shader setup and `ProgramContract`

ZRL keeps shader source in existing GPU languages (GLSL compiled to Vulkan 1.2 SPIR-V).

1. **Compile GLSL to SPIR-V:**
   ```powershell
   glslangValidator --target-env vulkan1.2 -V MyShader.comp -o MyShader.comp.spv
   ```
   Author bindings in `set = 1` (RDG pass descriptor set). Scalar `bind value("Name")` uniforms map to 4-byte uniform blocks (`bool` / `uint32` / `float`).

2. **Reflect and merge host constraints:**
   Use `zen::zrl::ExtractProgramContractFromShader` (declared in `ZenRenderLang/HostContracts.h`):
   ```cpp
   zen::zrl::ProgramConstraints constraints;
   constraints.dispatchDomain      = zen::zrl::DispatchDomain::e1D;
   constraints.boundsChecked       = true;
   constraints.elementCountBinding = "Params";
   constraints.revision            = 1u; // Bump whenever shader semantics or bindings change.
   constraints.bindings.push_back({"Pattern", zen::zrl::ProgramValueScalarKind::eAny, 4u, DataFormat::eUndefined});
   constraints.bindings.push_back({"Params", zen::zrl::ProgramValueScalarKind::eUInt32, 0u, DataFormat::eUndefined});

   zen::zrl::ProgramContract contract;
   zen::zrl::ExtractProgramContractFromShader("WritePatternGuarded", *shader, constraints, contract);
   compileOptions.host.programs.push_back(std::move(contract));
   compileOptions.host.requireProgramContracts = true;
   ```
   For fullscreen raster shaders, `ExtractProgramContractFromShader` inspects fragment SPIR-V to reject shaders containing `discard`/kill/demote/terminate instructions; setting `constraints.guaranteesFullRasterCoverage = true` is an explicit host guarantee that the fullscreen fragment shader writes every pixel (full coverage is not proven automatically beyond that host guarantee and discard-instruction rejection).

3. **Bind runtime resolvers and limits:**
   Provide `host.deviceLimits = DeviceLimits::FromGPUInfo(gpuInfo)`, `host.queryGpuInfo`, `host.resolveShader`, and `host.resolveSampler` (for raster passes). Always bump `ProgramContract::revision` and `HostContract::contractRevision` when changing shaders or host contracts so reload fingerprinting and `historyKey` compatibility detect the change.

---

## 3. Diagnostics guide

Every diagnostic (`zen::zrl::Diagnostic`) reports:
- `phase`: `input`, `lex`, `parse`, `import`, `resolve`, `lower`, `validate`, or `emit`
- `severity`: `error`, `warning`, or `note`
- `id`: stable code (`ZRLxxxx`)
- `location`: canonical file, 1-based line and column, and byte span
- `featurePath` and `pin`: populated for graph/port/pass validation errors
- `notes`: related declarations, import chains, or nested subgraph call sites

### Diagnostic ID ranges

| Range | Phase | Typical causes & remedies |
| --- | --- | --- |
| `ZRL0001`–`ZRL0018` | `input` | Invalid UTF-8, file/aggregate byte limit exceeded (`ZRL0002`/`ZRL0003`), import count/nesting budget exceeded (`ZRL0005`/`ZRL0008`), missing file (`ZRL0013`), invalid path (`ZRL0014`), concurrent/partial write detected during snapshot (`ZRL0015`), `syntaxOnly=true` rejected for reload (`ZRL0016`), conflicting snapshot canonical paths (`ZRL0017`), drifted `importRoots` (`ZRL0018`). |
| `ZRL1xxx` | `lex` | Unterminated string/comment, invalid literal or token, token budget exceeded. |
| `ZRL2xxx` | `parse` | Syntax error, unexpected token, missing `;` or `}`, excessive nesting depth. |
| `ZRL3xxx` | `import` | Import cycle (`ZRL3001`), invalid relative path (`ZRL3005`), path escaping configured import roots (`ZRL3006`), missing import (`ZRL3007`). |
| `ZRL4xxx` | `resolve` | Duplicate declarations, shadowing a native feature, unresolved feature/type/entry pipeline, mixed composition+pass body. |
| `ZRL5xxx` | `lower` | Pass/resource contract violations: missing or mismatched shader binding, unguarded over-dispatch, out-of-range copy, unwritten read, load from undefined contents, invalid extent/format, missing sampler, history contract errors. |
| `ZRL6001` | `validate` | `RenderPipeline::Validate` error mapped back to `.zrl` source span, `featurePath`, and `pin` (e.g., incompatible port type, cycle, missing bypass, capability mismatch). |
| `ZRL7xxx` | `emit` | Atomic `.zenpipeline` write failure or attempting to export a graph containing ZRL pass-defined authored features as a composition-only `.zenpipeline` binary. |

### `zrlc` exit codes

- `0`: Command succeeded (`check`, `build`, or `inspect`).
- `1`: Compilation, validation, or emission error (formatted diagnostics printed to `stderr`).
- `2`: Invalid CLI arguments or unknown host profile.

---

## 4. Reload concurrency, frame boundaries, history, and ownership

Use `ZenRenderLang/Reload.h` (`SourceSnapshot`, `BuildReloadCandidate`, `ReloadCoordinator`) for live reloads. File watching remains in host tooling; the compiler never spawns OS watcher threads.

### Concurrency contract

| Operation | Allowed thread | Notes |
| --- | --- | --- |
| `SourceSnapshot::CaptureFromFile` / `CreateFromMemory` | Host tooling / watcher / owner | Performs bounded reads storing each file once. With `verifyStableRead = true`, re-reads each file to detect torn/concurrent partial writes (`ZRL0015`). Pins `importRoots` (`ZRL0018` on drift) and enforces `maxFileBytes`, `maxTotalBytes`, `maxImportedFiles`, and `maxNestingDepth`. |
| `ReloadCoordinator::BeginRequest` | **Render owner thread ONLY** | Not reentrant during `Install*`. Mints a monotonic revision stamped with `coordinatorId`, copies `hostRegistry` + `options`, clears any older pending candidate (destroying old factories outside locks), and updates the expected `hostContractHash`. |
| `ReloadCoordinator::NotifyHostContractChanged` | **Render owner thread ONLY** | Not reentrant during `Install*`. Updates expected `hostContractHash` immediately and discards any incompatible pending candidate outside locks. |
| `BuildReloadCandidate(request)` | **Any worker thread** (parallelizable) | Pure CPU, stateless, reads strictly from `request.snapshot`. Rejects `syntaxOnly=true` (`ZRL0016`). Never touches active `Renderer`, active graph, active registry, or live disk. Releases temporary parse trees before returning. |
| `ReloadCoordinator::SubmitCandidate` | **Any worker thread** (or owner) | Thread-safe. Requires exact `(coordinatorId, revision, fingerprint)`. Rejects foreign-coordinator, unrequested/future, mismatched-fingerprint, duplicate, and syntax-only deliveries without poisoning state. Discards stale older revisions and contract mismatches; destroys discarded factories outside locks. |
| `ReloadCoordinator::InstallAtFrameBoundary` / `InstallWithCustomApplier` | **Render owner thread ONLY** | Not reentrant. Must run at a safe frame boundary after current frame recording finishes and pending handoffs settle, before recording the next frame. Never executes external callbacks or destroys factories while holding internal locks. |
| `ReloadCoordinator::CopyActivePipeline` | **Render owner thread ONLY** | Copies the active pipeline without holding internal mutexes or copying factories under locks. |

### Change detection, staleness, and failure retention guarantees

- **Compile limits & registry hashing:** `ComputeReloadFingerprint` and `HasInputsChanged` cover source bytes, `entryPipeline`, `importRoots`, all `CompileLimits` fields, `HostContract`, `RenderFeatureRegistry`, and `availableCapabilities`. `ComputeRegistryHash` is **process-local** (it mixes `std::type_index::hash_code()` and registered feature signatures). Host-type-only registrations and runtime callback swaps (`resolveShader`, `resolveSampler`, `queryGpuInfo`, `historyPolicy`) cannot be introspected by value; callers must bump `HostContract::contractRevision` (and `ProgramContract::revision` / `policyRevision`) when changing them.
- **Stale success discarded even after newer failure:** If revision 1 is active, revision 2 (valid) and revision 3 (broken) are requested, and revision 3 finishes first and fails, revision 2 is **still discarded** (`ReloadSubmitStatus::eDiscardedStale`) when it arrives later. Active revision 1 remains live until a newer valid revision (revision 4+) succeeds.
- **Retained active graph and registry on failure:** Compile failures, partial/torn writes (`ZRL0015`), contract mismatches, rejected foreign/duplicate deliveries, and `Renderer::Configure` failures at the frame boundary never mutate active views, the active `RenderPipeline`, or the active `RenderFeatureRegistry`.

### History reuse and retirement

- History reuse across `Renderer::Configure` is **disabled by default** (empty `historyKey` creates fresh state).
- Opt in only by setting `HostContract::allowHistoryReuse = true`, a non-empty `serviceIdentity`, nonzero `contractRevision`, nonzero `ProgramContract::revision` on every shader pass, and nonzero `HistoryStoragePolicy::policyRevision`. The compiled `historyKey` hashes all pass semantics, bindings, limits, and revisions; any incompatible edit changes the key and resets history safely.
- In `HistoryExecutionMode::eStandalone`, authored features call `RenderBuild::TrackHistory` on explicit final imported writes; preparation and bypass never advance history.
- In `HistoryExecutionMode::eHostManaged` (embedded `Renderer::Build`), the host owns submission and retirement via `HistoryStoragePolicy::registerHostManagedUpdate`, delivering `eDiscarded`, `eQueued`, `eAccepted`, and `eRejected` in order and merging `ResourceRetirement`.

### Resource ownership across reloads

- Compiled descriptions copy scalar/contract metadata by value and own their immutable pass IR.
- Borrowed host objects (`RHIShader*`, `RHISampler*`, `RHIGPUInfo*`, host history textures) remain owned by the application.
- When reloading with a new shader version, keep the previous `RHIShader` alive until the old `Renderer` configuration is replaced and all in-flight GPU submissions referencing it have retired. Bind each `HostContract::resolveShader` to its matching shader revision so the active pipeline continues rendering cleanly if a candidate fails.

---

## 5. Stock scene policy and ZenEditor interoperability

- **Composition-only `.zenpipeline` assets:** Pipelines composed strictly of native features (including the 18-feature stock scene in `Examples/Stock/StockScene.zrl` and `StockSceneGroupedGI.zrl`) export to versioned `.zenpipeline` files via `zrlc build` or `SavePipelineAtomic`. They load via `RenderPipeline::Load` / `LoadPipelineBinary` using the **native registry alone** (`CreateScenePipeline`), round-trip byte-identically through `Save -> Load -> Save`, and match the normalized C++ graph.
- **Layout separation & source of truth:** Keep `.zrl` as the source of truth. ZenEditor stores visual positions, notes, and zoom in a separate `.zenpipeline.layout` sidecar file. Export any visual edits made in the editor to a separate `.zenpipeline` asset until source-preserving editing is designed.
- **Editor preview path:** Headless verification exercises the exact public underlying preview path (`RenderPipeline::Save`/`Load` + `RendererServer::ConfigureScenePipeline`). Note that ZenEditor's GUI window (`FeatureGraphView` / `RenderGraphWindow`) is an ImGui application target and is not packaged as a headless library.
- **Trusted stock registry protection:** `RendererServer::ConfigureScenePipeline` reconstructs its trusted native registry via `CreateScenePipeline` and validates the candidate against native types only. A stock candidate referencing an external ZRL pass-defined feature is rejected safely while leaving the active stock pipeline intact. To run authored ZRL pass features, host them on the generic `zen::rc::Renderer` with your application's `RenderFeatureRegistry` and `HostContract`.

---

## 6. Migration example: C++ to ZRL

### Migrating a C++ composition pipeline

The example below matches the `two-views` / `minimal` host profile (`ClearTarget` + `CopyTexture` from `ZenRender/Example/TwoViews.cpp`, with `RawTexture` registered for `RHITexture*`, `Color` registered for `zen::Color`, and built-in `image` for `RHIResourcePtr<RHITexture>`):

**Before (C++):**
```cpp
zen::rc::RenderPipeline pipe;
pipe.registry.RegisterHost<zen::RHITexture*>("RawTexture");
pipe.registry.RegisterHost<zen::Color>("Color");

const zen::rc::RenderSource source  = pipe.AddInput<zen::RHITexture*>("source");
const zen::rc::RenderSource tint    = pipe.AddInput<zen::Color>("tint");
const zen::rc::RenderSource target  = pipe.AddInput<zen::RHIResourcePtr<zen::RHITexture>>("target");
const zen::rc::RenderSource extra   = pipe.AddInput<zen::RHIResourcePtr<zen::RHITexture>>("extra");
const zen::rc::RenderSource enabled = pipe.AddInput<bool>("enabled");

const zen::rc::RenderSource first{"First", "color"};
pipe.AddFeature<ClearTarget>("Seed", {{"target", source}, {"tint", tint}});
pipe.AddFeature<zen::rc::features::CopyTexture>("First", {{"source", {"Seed", "color"}}, {"target", target}});
pipe.AddFeature<zen::rc::features::CopyTexture>(
    "Second", {{"source", first}, {"target", extra}}, {}, enabled.port, {{"color", first}});
pipe.results = {{"Second", "color"}};
```

**After (`.zrl`):**
```zrl
pipeline SimpleCopy
{
    input source:  RawTexture;
    input tint:    Color;
    input target:  image;
    input extra:   image;
    input enabled: bool;

    step Seed: ClearTarget
    {
        target = source;
        tint   = tint;
    }

    step First: CopyTexture
    {
        source = Seed.color;
        target = target;
    }

    step Second: CopyTexture when enabled
    {
        source = First.color;
        target = extra;

        bypass
        {
            color = First.color;
        }
    }

    result Second.color;
}
```
Validate with `zrlc check --profile two-views SimpleCopy.zrl`, export with `zrlc build --profile two-views SimpleCopy.zrl -o SimpleCopy.zenpipeline` for native-only deployment, or compile directly with `zen::zrl::Compiler::CompileFile`.

### Migrating a C++ compute feature

Instead of writing a `RenderFeature` subclass that allocates transient buffers, binds descriptors, dispatches compute, and copies to a readback buffer, declare a pass-defined `feature` in `.zrl` (see Section 1) and compile it with `Compiler::Compile` or `Compiler::CompileFeatureLibrary`. Ship the `.zrl` files alongside your compiled SPIR-V shaders and compile once at load (or reload via `ReloadCoordinator`); do not attempt to serialize pass-defined authored features into `.zenpipeline` binaries.

---

## 7. Installing and consuming the SDK package

Install `ZenRenderLang` against an installed `ZenRender` / `ZenRHI` / `ZenFoundation` (`0.2.x`) prefix:

```powershell
cmake -S E:/Dev/ZenRenderLang -B build/zrl-pkg -G Ninja -DCMAKE_BUILD_TYPE=Release `
      -DCMAKE_PREFIX_PATH=E:/Dev/ZenRenderLang/build/sdk-prefix `
      -DCMAKE_INSTALL_PREFIX=E:/Dev/ZenRenderLang/build/zrl-prefix `
      -DZRL_INSTALL=ON -DZRL_BUILD_TESTS=OFF -DZRL_BUILD_CLI=ON
cmake --build build/zrl-pkg --parallel 12
cmake --install build/zrl-pkg
```

Installed layout:
- `lib/cmake/ZenRenderLang/` — CMake package config (`COMPONENTS Compiler`, optional `CLI`)
- `include/ZenRenderLang/` — public C++20 headers
- `bin/zrlc.exe` — CLI driver (`ZenRenderLang::zrlc`)
- `share/doc/ZenRenderLang/` — `LanguageSpec.md`, `UsageGuide.md`
- `share/ZenRenderLang/examples/` — example sources, including standalone CMake projects `MinimalConsumer` and `InstalledConsumer`; full validation targets (including `ComputeHost` and `RasterHost`) require the `ZenRender` source checkout for its example shaders

### Consuming from an independent project

```cmake
cmake_minimum_required(VERSION 3.24)
project(MyRenderClient LANGUAGES CXX)

find_package(ZenRenderLang 0.2 CONFIG REQUIRED COMPONENTS Compiler)
add_executable(MyRenderClient Main.cpp)
target_link_libraries(MyRenderClient PRIVATE ZenRenderLang::Compiler)
```

See `<prefix>/share/ZenRenderLang/examples/InstalledConsumer/` for a complete standalone consumer that registers its own host type and native feature, imports `.zrl` files, runs Vulkan render/readback, and exercises live reload (broken import, stale discard after newer failure, recovery, and shader program contract change) without any source-tree overrides.

---

## 8. Known v1 limitations

- **No shader language inside `.zrl`:** Shaders remain in GLSL/SPIR-V compiled externally and supplied via `HostContract`.
- **Single feature body kind:** A feature body is either a composition of steps or a list of passes, not mixed in one feature (a composition can instantiate pass-defined features).
- **No binary serialization of authored pass factories:** `.zenpipeline` stores graph references only; ship `.zrl` sources + SPIR-V shaders for pass-defined features.
- **No source-preserving visual round-trip editing:** Treat `.zrl` as source of truth and save visual graph edits to a separate `.zenpipeline` asset.
- **No built-in file watcher daemon:** Host applications own file watching and call `SourceSnapshot` + `ReloadCoordinator`.
- **Raster scope:** Authored raster passes support fullscreen draws; scene draw-list construction remains in native features.
- **No stock server external factories:** `RendererServer::ConfigureScenePipeline` enforces the trusted native scene registry; use generic `zen::rc::Renderer` for authored pass features.

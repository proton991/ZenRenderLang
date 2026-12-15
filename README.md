# ZenRenderLang (ZRL)

**Zen Rendering Language (ZRL)** is a C++20 textual authoring language and compiler for `ZenRender` (`0.2.0` release series). Developers compose render pipelines from native and reusable features and author multi-pass GPU features in `.zrl` files using existing shader programs, running through the public `ZenRender` API without modifying `ZenEngine`.

## Documentation

- **Implementation & review plan (authoritative):** [Docs/ZenRenderLangPlan.md](Docs/ZenRenderLangPlan.md)
- **Language specification, grammar & API mapping:** [Docs/LanguageSpec.md](Docs/LanguageSpec.md)
- **Usage, shader setup, reload, interop & packaging guide:** [Docs/UsageGuide.md](Docs/UsageGuide.md)
- **Contributor & C++ engineering rules:** [AGENTS.md](AGENTS.md)

## Repository layout

| Path | Responsibility |
| --- | --- |
| `Include/ZenRenderLang/` | Public C++20 headers for `ZenRenderLang::Compiler` (`zen::zrl`), including `Compiler.h`, `HostContracts.h`, `HistoryStorage.h`, and `Reload.h` |
| `Source/` | Handwritten compiler and reload coordinator implementation (links only `ZenRender::Renderer`) |
| `Tools/Profiles/` | Shared host profiles (`minimal`/`two-views`, `compute`, `raster`, `temporal`, optional `stock`) for CLI and tests |
| `Tools/zrlc/` | Command-line driver `zrlc` (`check`, `build`, `inspect`) |
| `Examples/Spec/` | Four worked `.zrl` design examples from the specification |
| `Examples/Stock/` | Handwritten flat and GI-grouped stock scene `.zrl` pipelines |
| `Examples/ComputeHost/` | Fixed GPU compute/transfer host (`ZenRenderLangComputeHost`) loading arbitrary `.zrl` files at runtime |
| `Examples/RasterHost/` | Fixed GPU raster/mixed host (`ZenRenderLangRasterHost`) loading offscreen fullscreen raster & mixed `.zrl` files |
| `Examples/TemporalHost/` | Deterministic temporal effect example and shaders |
| `Examples/MinimalConsumer/` | CPU-only consumer proving public header linkage without Editor or RenderCore |
| `Examples/InstalledConsumer/` | Standalone installed-package consumer (`find_package(ZenRenderLang 0.2 CONFIG REQUIRED COMPONENTS Compiler)`) with custom feature, custom host type, imports, Vulkan render/readback, and live reload |
| `Tests/` | Unit tests (`unit`) and GPU tests (`gpu`) via CTest |
| `CMake/` | CMake package configuration templates |
| `Docs/` | Authoritative plan, language specification, and usage guide |

## Dependencies and isolation

`ZenRenderLang` requires C++20, CMake 3.24+ and matching `ZenRender` / `ZenRHI` / `ZenFoundation` (`0.2.x`).

- **Installed packages:** Omit source override paths and supply `CMAKE_PREFIX_PATH` so `find_package(ZenRender 0.2 CONFIG REQUIRED COMPONENTS Renderer)` resolves installed targets for the compiler library alone (add `Features` when building CLI/tests, and `RenderCore` when `ZRL_BUILD_STOCK_PROFILE=ON`). Consumers find the installed package with `find_package(ZenRenderLang 0.2 CONFIG REQUIRED COMPONENTS Compiler)`.
- **Parent build:** Reuse existing `ZenRender::Renderer`, `ZenRHI::Core` and `ZenFoundation::Foundation` targets automatically.
- **Local sibling development:** Set `ZEN_RENDER_SOURCE_DIR`, `ZEN_RHI_SOURCE_DIR`, `ZEN_FOUNDATION_SOURCE_DIR`, and optionally `ZEN_EXTERNAL_DIR` (read-only local third-party sources such as `../ZenEngine/External`) so no network fetches occur and sibling repositories stay strictly read-only.

## Quick start (MSVC Visual Studio 18 2026)

Minimal CPU-only build (no Editor, RenderCore, Vulkan backend or GPU device):

```powershell
cmake --preset zrl-minimal
cmake --build --preset zrl-minimal
ctest --preset zrl-minimal -L unit --output-on-failure --no-tests=error

cmake --build --preset zrl-minimal-debug
ctest --preset zrl-minimal-debug -L unit --output-on-failure --no-tests=error
```

Validation build (adds optional `ZenRender::RenderCore` stock profile checks and GPU tests while keeping `ZenRenderLang::Compiler` isolated):

```powershell
cmake --preset zrl-validation
cmake --build --preset zrl-validation
ctest --preset zrl-validation -L unit --output-on-failure --no-tests=error
ctest --preset zrl-validation -L gpu --output-on-failure --no-tests=error
```

## Contributing

Follow [AGENTS.md](AGENTS.md) and format all C++ edits with `.clang-format` before review. Keep all builds, logs and temporary artifacts inside ignored `build/`.

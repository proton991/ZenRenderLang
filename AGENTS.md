# ZenRenderLang contributor and agent rules

Authoritative plan: [Docs/ZenRenderLangPlan.md](Docs/ZenRenderLangPlan.md).
Language specification: [Docs/LanguageSpec.md](Docs/LanguageSpec.md).

## C++ preferences

1. Use one `return` statement per function, at the end. Void functions may omit it.
2. Use explicit types; `auto` is allowed only for iterator types.
3. Use lambdas only when necessary and keep them short. Use named functions for long logic.
4. Prefer Zen project containers, including `zen::HeapVector`, over standard-library equivalents where suitable.
5. Format all C++ headers and source files with the repository `.clang-format`.
6. Reuse existing code or extract shared logic to reduce duplication.
7. Do not throw exceptions for error handling. Use explicit status results, structured diagnostics, logs and assertions, and stop invalid execution paths explicitly.
8. Keep tests focused on observable behavior, important invariants, and concrete regressions. Skip trivial assertions that only restate the implementation.

## Architecture and isolation

- Handwritten C++20 compiler in namespace `zen::zrl`. Do not introduce LLVM or a second graph scheduler or VM.
- Primary library target `ZenRenderLang::Compiler` links only `ZenRender::Renderer` (and its transitive `ZenRender::RDG` / `ZenRHI::Core` / `ZenFoundation::Foundation`).
- Compiler compilation, checking and inspection must work purely on CPU without a GPU device, window, Vulkan backend, `ZenRender::RenderCore`, scene runtime or `ZenEditor`.
- Link optional `ZenRender::RenderCore`, `ZenRender::Features`, `ZenRender::Scene`, `ZenRHI::Vulkan` or shader tools only in validation clients, examples or tests that explicitly require them.
- Keep all build outputs, logs and temporary test artifacts inside ignored `build/`.
- Treat sibling `../ZenEngine` checkouts (including `ZenFoundation`, `ZenRHI`, `ZenRender` and `External`) as strictly read-only. Never modify shared checkouts, submodule pins, remotes or shared Zen version numbers from this repository.
- Use public `ZenRender` APIs only. Never expose or depend on private `detail::RenderPlan` or `ZenRender/Source` internals.
- Do not modify manager review records or mark plan checkboxes; only the manager accepts milestones.

## Verification workflow

Use the CMake presets defined in `CMakePresets.json`:

- Minimal CPU (Release):
  - `cmake --preset zrl-minimal`
  - `cmake --build --preset zrl-minimal`
  - `ctest --preset zrl-minimal -L unit --output-on-failure --no-tests=error`
- Minimal CPU (Debug):
  - `cmake --build --preset zrl-minimal-debug`
  - `ctest --preset zrl-minimal-debug -L unit --output-on-failure --no-tests=error`
- Full validation (Release / Debug):
  - `cmake --preset zrl-validation`
  - `cmake --build --preset zrl-validation`
  - `ctest --preset zrl-validation -L unit --output-on-failure --no-tests=error`
  - `ctest --preset zrl-validation -L gpu --output-on-failure --no-tests=error` (active once GPU milestones begin in M2)

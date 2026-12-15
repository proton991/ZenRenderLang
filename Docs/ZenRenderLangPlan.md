# ZenRenderLang implementation and review plan

**15 December 2026 · v1 implementation and acceptance record**

Build **Zen Rendering Language (ZRL)** in a separate local repository at `E:/Dev/ZenRenderLang`. A developer should be able to compose a renderer, then implement a new multi-pass rendering feature in a `.zrl` file using existing shader programs. They should be able to run both with the public ZenRender API, without modifying ZenEngine or writing a C++ class for each new feature.

The user chose the name, the separate local repository and both authoring capabilities. Shader programming remains in existing shader languages. The original plan is preserved outside this checkout. See [Review.md](Review.md) for the decisions, evidence and scope of acceptance, and [Handoff.md](Handoff.md) for the build and verification commands.

## 1. What counts as finished

| Demonstration | Observable result |
| --- | --- |
| A small application with two views | One source graph, two instances of a feature, enabled and bypassed paths, correct pixels in each view. A bad edit identifies its source location and the old views still render. |
| ZenRender's stock renderer | A hand-authored ZRL pipeline describes all 18 current features and ten host inputs. It passes the stock server's policy and produces the same live work, image and history behavior as C++ under matched conditions. |
| A new feature written in ZRL | Source declares transient resources, compute, copy and raster work, shader bindings and outputs. An application with a fixed host interface can load a second feature without recompiling the application. |
| A temporal feature | Two views advance independently. Bypass, preparation, rejected work, resize, camera cuts and incompatible reloads have defined, tested outcomes. |
| A third-party consumer | An installed-package client checks, loads, configures and runs a pipeline using its own registered feature and host type. No ZenEngine checkout is required by the client. |

The first useful delivery is the two-view example. Stock scene parity closes **composition**. Authored passes, temporal behavior, reload and installation close **feature implementation**. Do not declare the project finished after the first half.

## 2. Repository and ownership

- Repository `ZenRenderLang`, C++ namespace `zen::zrl`, source extension `.zrl`, compiler driver `zrlc`, primary CMake target `ZenRenderLang::Compiler`. Use C++20, CMake 3.24 or newer and the matching Zen release series. The current checkout is 0.2.0.
- Start as a local sibling of ZenEngine. Keep build trees, test output and review evidence outside tracked source. Do not add a remote, change submodule pins, publish, tag, or change the shared Zen version in this project.
- Use public installed packages or existing CMake targets. For local development, support `ZEN_RENDER_SOURCE_DIR`, `ZEN_RHI_SOURCE_DIR` and `ZEN_FOUNDATION_SOURCE_DIR` pointing at the corresponding ZenEngine checkouts. Reuse targets already supplied by a parent build. Avoid fetching or updating another checkout.
- Link the compiler against `ZenRender::Renderer`. It already depends on RDG. A compiler process must work without a GPU device, window, engine, editor, Vulkan backend or scene. Link optional features, RenderCore, shader tools and the backend only in clients that need them. Preserve the existing RDG-only and C++-only builds.
- Keep public headers under `Include/ZenRenderLang`, implementation under `Source`, CLI under `Tools`, and examples, tests and documentation in their own directories. Create further targets only around demonstrated dependency or deployment needs.
- Follow the user's C++ rules and the applicable repository instructions. Use explicit types, project containers, single returns, RAII, status results, short necessary lambdas and the project formatter. Document the conventions in the new checkout for subsequent sessions.

### One path from source to the GPU

```mermaid
flowchart TD
    Text[".zrl source and host contracts"] --> Compiler["ZenRenderLang compiler"]
    Compiler -->|Composition| Graph["RenderPipeline and RenderSubgraph"]
    Compiler -->|Pass definitions| Registry["RenderFeatureRegistry"]
    Native["Native feature factories"] --> Registry
    Builder["C++ builder and visual graph"] --> Graph
    Registry --> Configure["Validate and configure"]
    Graph --> Configure
    Configure --> View["Build feature instances per view"]
    View --> RDG["One open ZenRender RDG"]
    RDG --> RHI["ZenRHI"]
```

| Owner | Decisions and state |
| --- | --- |
| ZenRenderLang | Syntax, imports, names, source locations, language-specific checks and translation to public renderer definitions. Authored feature factories retain immutable pass descriptions. |
| Application | Registers feature and host types, supplies borrowed inputs, shader programs, samplers, capabilities, limits and resource services. Chooses when to install a candidate and owns external resource lifetime. |
| ZenRender Renderer | Validates graph contracts, expands groups, resolves settings, orders features, determines liveness, manages views and reports submission events. |
| ZenRender RDG and ZenRHI | Actual accesses, versions, resource lifetime, barriers, queues, PSO preparation, recording, submission and completion. |
| RenderCore and ZenEditor | Stock scene policy and trusted services stay in RenderCore. The editor remains a consumer of the same graph definition. |

Do not expose private `detail::RenderPlan`, introduce a second graph scheduler, or compile ZRL into a general-purpose virtual machine. Per-frame work binds the current view's values and declares ordinary RDG work. Parsing, import lookup, symbol resolution and graph configuration happen at load or reload.

## 3. Language contract

Publish a short grammar and worked examples before implementing the parser. Keep three author-visible concepts. A **pipeline** supplies the application entry point. A **feature** exposes typed inputs, outputs and settings. A **pass** declares GPU work within a feature. A feature assembled from other features lowers to an existing subgraph. A feature built from passes becomes a registered implementation. A pipeline can use either alongside native features.

### Composition

| Construct | v1 meaning |
| --- | --- |
| File and imports | UTF-8, case-sensitive identifiers, comments, named imports relative to the declaring file within configured roots. One selected root pipeline. A library may supply only features. Resolve canonical paths, deduplicate imports, diagnose cycles and ambiguous names, and track dependencies for reload. |
| Inputs and ports | Use the registry's stable names. Current built-ins are `bool`, `uint32`, `float`, `name`, `image`, `texture` and `buffer`. An image is a host-owned texture reference. Texture and buffer pins carry build-scoped handles. Custom host bundles are opaque and may be forwarded only through compatible ports. |
| Settings | Setup parameters use the existing four scalar kinds, defaults, numeric ranges and exposed subgraph settings. Keep these separate from per-frame inputs. Reject nonfinite values, overflow, narrowing and ambiguous binding. |
| Connections | Named instances and pins, explicit sources, fan-out, forward references and multiple instances. Dependencies follow connections. Preserve declaration order for deterministic output. Reserve slash for nested instance paths. |
| Conditions | A boolean boundary input may enable an instance. A disabled instance must supply a compatible bypass for every output. Validate both paths. Device capability requirements are resolved against the host's supplied capabilities. |
| Results | A nested feature may return intermediate resources or typed values. Root results select texture or buffer outputs. Standalone rendering requires the final explicit write of an imported resource. Embedded rendering follows the host graph's writer rules. |
| Reuse | Resolve reusable feature definitions and child overrides through `RenderSubgraph`. Diagnose recursion, conflicting names and invalid exposure. Preserve native side effects and history behavior. |

For v1, keep the body of one feature either a composition or a list of passes. A composition can call a pass-defined feature. This avoids another set of ordering rules for mixed bodies. Leave grammar spelling open until the first design review. Require examples for a gate with a bypass, a reused subgraph, a typed GI bundle and a two-pass effect.

### Implementing a feature

| Facility | Required behavior |
| --- | --- |
| Resources | Accept existing logical pins, import host-owned targets with declared initial contents and create transient textures and buffers. Declare extents, formats, usage, byte lengths and supported views. Track explicit write versions and publish the actual final handle. |
| Expressions | Start with typed literals, setup values, frame scalars, extent queries, component selection and checked size arithmetic including ceiling division. Reject zero divisors, overflow, invalid dimensions and unsupported device limits before recording. |
| Compute | Reference an external program, bind named resources and supported scalar values, validate binding kinds, use direct dispatch and check workgroup contracts. Never assume safe rounding for a shader without bounds checks. |
| Transfer | Support checked buffer and texture copies, including offsets, ranges, matching layouts and usage. Cover a real intermediate producer and observable output. |
| Raster | Begin with a full-screen draw using supplied vertex and fragment programs, explicit color attachment, format, load/store operations, viewport, sampled texture and sampler. Keep scene draw-list construction in native features. |
| Temporal data | Expose a previous valid input, a distinct next write and an explicit invalid-history path. A separate frame's input must never form a same-frame cycle. The host supplies the persistent resource policy. |
| Control and effects | Use feature gates for conditional work. Preserve observable writes. Opt into culling only when the implementation can account for all effects. A group or feature boundary introduces no automatic copy, pass, barrier, wait or submission. |

GPU source, arbitrary CPU scripting, reflection over C++ object fields, recursive execution, direct queue commands, backend-specific barriers, general mesh or ray-tracing command syntax, an IDE and a replacement visual editor are outside v1. Existing native features that do such work remain callable.

## 4. Compiler, assets and runtime

### Compilation and diagnostics

1. Read bounded sources through a file resolver or in-memory input. Tokenize with byte ranges, then use a small handwritten parser. Keep the syntax tree and symbol tables private and short-lived. Avoid interning incomplete editor text into the process-wide `NameID` table.
2. Resolve imports and collect declarations before binding references. Use the caller's `RenderFeatureRegistry` for native types, stable host IDs, defaults and factory contracts. Keep a candidate registry separate from the active one. Reject attempts to shadow a native feature.
3. Resolve each author-defined pass feature into immutable, typed resource and pass descriptions with pre-bound slots. Register its factory in the candidate. Use one shared implementation to build these descriptions through public `RenderBuild` and RDG methods. No generated per-effect C++ is required.
4. Lower the root and groups into `RenderPipeline`. Delegate graph compatibility, cycles, capability checks, expansion, liveness and final ordering to `RenderPipeline::Validate` and the existing renderer. Retain a mapping from instance path, port and pass to file range. Do not duplicate graph validation just to improve error messages.
5. Return a self-contained candidate that owns its definitions and any factory captures it must retain. State the lifetime of borrowed services. Release source buffers after compilation and prove the result still runs. Configuration is an explicit host operation.
6. Report phase, stable diagnostic ID, file, line, column, span, relevant feature path and pin, and an actionable message. Include related declaration sites or import paths when helpful. Preserve native diagnostics. If an error has no unique source location, point to the containing declaration and explain the limitation.

Set explicit budgets for bytes, files, tokens, nesting, expansion, name length, diagnostics and resource declarations. Respect current ZenRender limits, including 32 nested groups, 4,096 expanded steps, 65,536 slots and 8 MiB binary assets. Test boundary values, malformed UTF-8, truncated inputs, import traversal and cycles. Recovery must always consume input or stop.

### Source, binaries and tooling

| Operation | Contract |
| --- | --- |
| Library compilation | A host supplies its registry, capabilities, import roots and any program contracts. The result carries a candidate graph, diagnostics and source dependencies. Preserve the original graph and registry on failure. |
| `zrlc check` | Select an entry and a known host profile. Resolve and validate everything available offline. Report missing contracts or checks deferred to device binding. Distinguish syntax-only results from a fully checked graph. |
| `zrlc build` | For composition over host-provided factories, emit the existing versioned `.zenpipeline` through `RenderPipeline::Save`. Write atomically after validation. Reopen with the matching registry and validate again in tests. |
| `zrlc inspect` | List required host types, programs, capabilities, instances, connections, results and source dependencies. Distinguish a feature graph from an RDG capture. No device is required. |

The CLI needs real contracts. Supply a minimal example profile and an optional stock profile that obtains its registry from `CreateScenePipeline`. A custom application can link the same compiler and supply its own registry. Avoid a second hand-maintained table of ZenRender features or a dynamic plugin loader. Document exit statuses and keep diagnostics usable from a build system.

**Deployment decision for v1.** A `.zenpipeline` stores graph references, never executable factories, borrowed pointers, histories or shaders. For graphs containing ZRL pass implementations, ship the source and its imports plus the host's shader assets. Compile once on load and attach the resulting factories before configuration. Reject a request to export those graphs as a self-contained `.zenpipeline` with a clear remedy. A separate cooked format can be evaluated later. Keep the existing binary schema unchanged.

### Runtime invariants

- Resolve shader program names through host services. Use existing reflection and public binding validation for stages, resource types, access, counts and value layouts. Validate dimensions and group sizes against actual device capabilities. Missing offline metadata must be checked before execution. A change in a shader contract invalidates affected candidates. Keep shader compilation and PSO caching in their owners.
- Build into the caller's graph. Import persistent resources afresh, never cache handles across builds, and keep external state, visibility and ownership explicit. Use a single versioning style for one allocation. Reject undeclared reads, incompatible aliases and unsupported views. Claim full writes only when coverage is guaranteed, including partial dispatches and raster coverage.
- Keep descriptions immutable after publication. Give each live feature instance and view its own mutable state. Capture handles and small values safely for recording and replay. Borrowed data must outlive every recording that uses it. Do not capture pointers into temporary parse trees or setup parameter spans.
- For standalone history, use `TrackHistory` on a final explicit imported write. Handle discarded, queued, accepted and rejected submission events in order. Preparation and bypass never advance history. Keep queued state provisional and use completion requirements before reusing storage. Prove correctness with multiple frames in flight.
- For embedded `Renderer::Build`, the host owns submission and history. Bind previous and next resources through the host and report the outcome there. Reject an unsupported automatic history request before recording. Never call standalone history tracking in this mode.
- Install a fully validated candidate on the render owner at a safe frame boundary. Settle pending handoffs and retain old resources through their last recording and GPU use. A failed compile or configuration leaves the last working views intact. A failed graph build invalidates that recording and requires a fresh build. Do not replay partially accepted work.
- Reuse history only through the renderer's existing compatibility mechanism. A host-generated `historyKey` must account for changed factory captures, program versions, pass semantics and services. Default to a fresh state when compatibility is uncertain. Test both compatible and incompatible edits, plus resize and camera cuts.

## 5. Implementation milestones

Execute in order. Each milestone is a reviewable change. Commit or otherwise identify the reviewed baseline before moving to dependent work. Only the manager marks a checkbox complete after verifying the evidence.

| Checkpoint | What the manager should be able to do |
| --- | --- |
| M0–M1 | Build the standalone project and point to errors in a multi-file source. |
| M2–M3 | Run a pipeline written in text, export it and compare the stock scene to C++. |
| M4–M5 | Author compute, transfer and raster work using a fixed application and existing shaders. |
| M6–M7 | Change the effect while it runs and verify history, failure recovery and packaging. |
| M8 | Reproduce every required demonstration independently. |

### M0 · Establish the local project and specification

- [x] Inventory the actual checkout revisions and local changes. Initialize the separate local repository only in the approved execution session. Use a dedicated `codex/zenrenderlang-v1` development branch and isolated build directories. Preserve any existing files.
- [x] Add the package skeleton, public target, CLI entry, test labels, build presets, formatter settings and short contributor instructions. Prove a consumer links through public headers with the editor and RenderCore absent.
- [x] Write the grammar, input and output contract, diagnostics and four example designs from section 3. Document where each construct maps to a public ZenRender API. Agree on the minimal pass forms before implementing them.

**Review gate** — Inspect dependencies, proposed syntax and scope. Configure and build from a clean directory. The CPU-only consumer must run without opening a device. No ZenEngine or submodule diff may be required.

### M1 · Parse source and diagnose mistakes

- [x] Implement bounded input, tokens, locations, imports, declarations, named connections, settings, results and error recovery. Add the first `zrlc check` mode, explicitly identifying syntax-only validation.
- [x] Test comments, CRLF, UTF-8, duplicate symbols, ambiguous imports, missing files, excessive nesting, malformed literals, cycles and multiple useful diagnostics. Include memory-backed sources and Windows paths.

**Review gate** — The manager supplies a malformed imported file. Verify the precise line and column, deterministic failure, no output replacement and clean recovery on the next invocation.

### M2 · Run the first renderer from text

- [x] Lower typed host inputs, named native features, settings, gates, bypasses and root results. Map errors back to source. Add compilation against a host-supplied registry and implement composition export and inspection.
- [x] Recreate [TwoViews](../../ZenEngine/ZenRender/Example/TwoViews.cpp). Register its custom raw texture pointer and tint host types under stable IDs when serializing. Distinguish these from the built-in `image` type.
- [x] Run two views with distinct colors. Enable the second copy in one and bypass it in the other. Read the selected destinations. Give the second copy a boolean source in a failed edit and render again.

**Review gate** — With the existing test setup the enabled path has three passes and the bypass path two. Verify both view IDs, final producers, pixel values, a diagnostic at `Second.source` and recovery of the previous configuration. Reopen the exported binary in a fresh process with the same registry.

### M3 · Complete composition and prove stock scene parity

- [x] Add imported and reusable features, typed boundaries, exposed parameters, nested diagnostics, capabilities and disabled steps. Test repeated instances, side effects, fan-out, bad formats, recursion and an unused branch.
- [x] Author the full stock pipeline in ZRL using [ScenePipeline.cpp](../../ZenEngine/ZenRender/Source/Renderer/ScenePipeline.cpp) as the reference. Use its registry and host IDs. Construct the ZRL steps, inputs, connections, gates and results entirely from source. Never seed the candidate with the C++ graph under test.
- [x] Compare a normalized graph with the C++ reference. Include all ten named input types, all 18 feature instances, port sources, settings, Skybox bypasses, capabilities and the single `Presentation.color` result. Test the flat graph first, then factor the GI stages into a subgraph and compare expanded behavior.
- [x] Exercise the actual [scene server](../../ZenEngine/ZenRender/Source/Renderer/RendererServer.cpp). It reconstructs the trusted registry, permits one instance per scene service, permits conditional Skybox, and requires Skybox, ToneMapping and Debug on the path to Presentation. Verify rejection of a missing writer, a duplicate service and a result that bypasses Presentation.
- [x] Repeat the [stock scene](../../ZenEngine/ZenRender/Example/StockScene.cpp) offscreen with matched C++ and ZRL configurations. Include PBR and settled screen-probe GI, verify selected path, view, pixels and probe age. Check sky on and off. Compare at equivalent settled frame indices.

**Review gate** — The [scene pipeline regression](../../ZenEngine/ZenRender/Tests/ScenePipeline/ScenePipelineTest.cpp) must reject wiring `ScreenProbeGather.probeSources` straight to `Lighting.sources`. The valid graph uses `PixelGather.sources`. Mutating one source connection must change the comparison. Confirm no extra passes or submissions. Use matched captures to establish the expected count for each workload. The historical 65-pass frame included editor work.

### M4 · Implement features with compute and transfer passes

- [x] Add pass-body parsing, typed resources, transient allocation, host import, checked extents, bindings, explicit writes, direct dispatch and copy operations. Start with a narrow host contract for borrowed program metadata and device-backed objects.
- [x] Register ordinary feature factories that retain immutable descriptions. Make a new source-defined feature callable from another file and a native pipeline. Use the generic Renderer for these tests. The stock server does not accept arbitrary external factories.
- [x] Reproduce [ComputeReadback](../../ZenEngine/ZenRender/Example/ComputeReadback.cpp) using the existing [WritePattern shader](../../ZenEngine/ZenRender/Example/WritePattern.comp). Register a stable host buffer type for the readback destination. Supply four groups of 64 threads for exactly 256 elements. Publish the final imported copy version.
- [x] Try a missing binding, a wrong storage type, an out-of-range copy, an unwritten read, a stale handle, a transient root result and an over-dispatch of the unguarded shader. Use a separately bounds-checked fixture for odd sizes.

**Review gate** — Verify all 256 values equal `17 * i + 3` after GPU completion. Inspect the producer, copy, accesses and versions. Change the source-defined effect and rerun with the same application binary. Confirm that invalid descriptions fail safely without publishing output.

### M5 · Implement raster and mixed workloads

- [x] Support a full-screen draw, external shaders, sampler binding and checked attachment state. Exercise the gradient and composite stages from [Presentation](../../ZenEngine/ZenRender/Example/Presentation.cpp) against an offscreen imported image.
- [x] Compose an authored compute producer, a sampled raster consumer and a native feature in a single graph. Exercise a non-square, odd-sized target, resize, an optional bypass and two independent instances. Check actual resource formats and read/write coverage.
- [x] Reject invalid load from undefined contents, incompatible extent or format, missing sampler and disagreement with reflection. Ensure a transient with no live consumer is culled when all effects allow it.

**Review gate** — Compare the entire image with a native reference and inspect resource dependencies across pass kinds. Verify there is no extra frame submission, staging copy or global wait introduced by composition. A test-only readback may follow the measured workload.

### M6 · Temporal resources and error recovery

- [x] Build a small deterministic temporal effect using externally compiled shaders. Choose a predictable recurrence with an exact expected sequence and explicit initialization. Exercise standalone and host-managed submission paths.
- [x] Cover two views, repeated instances, bypass, preparation, invalid graphs, cancellation, rejected provisional work, resize, camera cuts, view destruction and resource retirement. Use controlled test doubles for rejection cases unsafe to induce on hardware.
- [x] Test a live edit with queued work. Check that incompatible state is reset, unrelated views stay isolated and teardown leaves no borrowed resources dangling.

**Review gate** — Record the expected and observed values after every frame and outcome. The manager checks that rejected work never becomes accepted history and that acceptance alone never frees in-flight storage.

### M7 · Reload, editor interoperability and packaging

- [x] Track root and imported source dependencies, host contract changes and program revisions. Compile candidates independently, discard stale results and install only the newest valid revision between frames. Keep file watching in host tooling. Test partial writes and edits to imported files.
- [x] Export the stock graph, load and save it through the existing graph asset path, then compare normalized semantics. Exercise editor preview when available. Keep layout metadata separate. Treat `.zrl` as the source of truth and export visual edits to a separate asset until source-preserving editing is designed.
- [x] Verify that a stock scene candidate referencing an unknown pass-defined type fails safely. Document how an application supplies their factories with the generic Renderer. No production editor changes or weakening of the trusted registry are necessary for v1.
- [x] Install the public CMake package, headers, CLI and examples. Build a clean out-of-tree consumer against installed dependencies. Include a usage guide, language reference, API ownership notes, diagnostics guide, shader setup, limitations and migration example.

**Review gate** — Run the installed client outside both source trees. Break an imported feature, recover it, change a program contract and reload. Verify no stale result replaces a newer one. A composition-only asset must load with the native registry alone.

### M8 · Independent acceptance and handoff

- [x] Rebuild the agreed release configuration from an empty build directory. Run the verification matrix below. Resolve defects, rerun affected tests and record any unsupported hardware cases honestly.
- [x] Give the manager a new small effect to author from the public guide using existing shaders. Require no changes to the language implementation, demo dispatch logic or application binary.
- [x] Record dependency revisions, local changes, exact commands, results, differences, remaining limitations and a reproducible handoff. Verify the working tree and changed paths against M0.

**Review gate** — The manager reruns the representative CPU, GPU and installed-consumer cases, checks failures as well as successful output and signs off each demonstration in section 1. An unverified required case stays open.

## 6. Verification matrix and evidence

Define matching configure, build and test presets at M0. The intended commands below are contracts for the new project. They become runnable during implementation.

| Preset | Configure, build and verify |
| --- | --- |
| Minimal CPU | `cmake --preset zrl-minimal` → `cmake --build --preset zrl-minimal` → `ctest --preset zrl-minimal -L unit --output-on-failure --no-tests=error` |
| Full validation | `cmake --preset zrl-validation` → `cmake --build --preset zrl-validation` → `ctest --preset zrl-validation -L unit --output-on-failure --no-tests=error` and `ctest --preset zrl-validation -L gpu --output-on-failure --no-tests=error` |

Configure the installed consumer separately against a clean prefix. Exclude source override paths from its environment so local checkouts cannot hide missing package dependencies.

| Area | Method and pass condition |
| --- | --- |
| Build and CPU | Provide reproducible CMake presets for the minimal package, optional stock client and GPU examples. Run CTest labels `unit` and `gpu` with `--output-on-failure --no-tests=error` and the selected configuration. Include Debug and Release CPU checks. Record executed, failed and skipped counts. |
| Compiler | Test source ranges, deterministic outputs, bad inputs, resource limits, moved source buffers, stale dependencies and failed atomic writes. Exercise the public CLI in a separate process. Run bounded malformed-input and lifetime checks with available sanitizers. |
| Graph equivalence | Compare actual validated and expanded instances, pin types and values, gates, bypasses, results, side effects and capabilities. Verify deterministic save/load/save with the matching registry. Distinguish stable identifiers from process-local object IDs. |
| GPU execution | Use offscreen Vulkan on the RTX 5080, inline and threaded, with async compute on and off where supported. Record requested and actual modes, backend, driver, extents, shader and input hashes, view and frame IDs. Include validation-layer checks. No visible test window is needed. |
| RDG | Compare `RDGDebugSnapshot` live pass identity, feature path, view, type, logical access, versions, dependencies and submission groups on matched inputs. Normalize allocation IDs and explain grouping differences when factoring subgraphs. Investigate any additional work. |
| Output | Integer readbacks and deterministic byte fixtures must match exactly. Compare full buffers for small tests. For floating point and GI, establish native repeatability before comparison, preserve existing oracle thresholds and record maximum error, affected pixels and frame. Inspect localized differences even when aggregate results look good. |
| Regression scope | The default project is standalone. If a genuine public API gap requires an upstream rendering change, isolate that change, run the owner's tests and follow ZenEngine's `pr` and `visual --playground all` gates before landing. Never silently modify shared checkouts or relax thresholds. |

The stock scene comparison is a correctness test. Defer performance tuning and GI algorithm changes. Any later application profiling must follow the ZenEngine ZenApp workflow. Keep compact logs, hashes and representative failing evidence. Avoid large redundant captures.

## 7. Management of the agy-cli implementation session

**Start only when the user opens the execution session.** Codex acts as manager and independent reviewer. The agy-cli worker implements a bounded milestone and fixes review findings. The plan and review log are the shared record. The manager owns acceptance and carries the work through M8.

1. At startup, verify the installed CLI executable and its supported invocation locally. During planning, PowerShell resolved `agy.exe` at `C:/Users/cxy/AppData/Local/agy/bin/agy.exe`. Record the workspace, base revision and dirty files. Keep the baseline plan at `E:/Dev/ZenRenderLangPlan.md` until the repository exists. Adopt it under `Docs` at M0 and identify the authoritative copy in the project README.
2. Give the worker one milestone, named files or permitted directories, the relevant reference paths, acceptance tests and known constraints. Use the local ZenRenderLang checkout as the write scope. Keep engine dependencies read-only and build output isolated. Do not give the worker authorization to publish or change shared repositories.
3. Require a report with the changed paths, design decisions, exact build and test commands, actual results, artifacts and unresolved issues. Review the real diff, including new files and test assertions. Confirm the sample compiled its source and did not silently use a hard-coded reference graph.
4. Independently rerun the key positive case and an adversarial case. For rendering milestones inspect the relevant output and RDG capture. Identify any discrepancy by file, behavior, reproduction and expected result. Give the worker a focused repair task, then inspect the revised diff and rerun failed tests.
5. Mark an accepted milestone in a progress log with its baseline, reviewed revision or diff digest, evidence paths, findings and disposition. Record blocked cases separately. Continue autonomously through the next milestone once prerequisites pass. Escalate decisions that change agreed scope, require publishing or require invasive upstream API changes.
6. At handoff report exactly which demonstrations passed, which were skipped, what changed outside the new repository, and the commands a fresh session can run. Keep the work local.

### First work order for the manager

> Read this plan and the linked ZenRender contracts. Implement M0 only in the new local ZenRenderLang repository. Return the proposed grammar, four small examples, dependency choices, current checkout revisions, changed files and clean consumer build evidence. Explain how an authored pass will retain its resources and how the stock scene remains protected. Wait for the manager's review before M1.

## 8. Reference checkout

At planning time ZenEngine was at `aa8359e0`, ZenRender at `2b44b2f`, ZenRHI at `8d21fd0` and ZenFoundation at `e634082`. Local GI work was present. Recheck the actual state at execution time and compare both paths against the same dependency snapshot. Links below are relative to `Docs/ZenRenderLangPlan.md` inside the `ZenRenderLang` repository.

- [Original language direction](../../ZenEngine/Docs/ZenRenderPlan.md#L270) and [shared authoring model](../../ZenEngine/Docs/ZenRenderFeatureGraphPlan.md#L43)
- [Public graph types and registry](../../ZenEngine/ZenRender/Include/ZenRender/Renderer/RenderPipeline.h), [renderer and feature build interface](../../ZenEngine/ZenRender/Include/ZenRender/Renderer/Renderer.h) and [binary asset implementation](../../ZenEngine/ZenRender/Source/Renderer/RenderPipelineAsset.cpp)
- [Renderer lifecycle](../../ZenEngine/ZenRender/Docs/Renderer.md), [RDG ownership and submission](../../ZenEngine/ZenRender/Docs/RDG.md) and [stock scene contracts](../../ZenEngine/ZenRender/Docs/RenderCore.md)
- [Package options and standalone examples](../../ZenEngine/ZenRender/README.md), [visual graph workflow](../../ZenEngine/ZenEditor/README.md#feature-graph-and-rdg-viewer) and [ZenEngine engineering rules](../../ZenEngine/AGENTS.md)

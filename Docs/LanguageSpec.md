# Zen Rendering Language (ZRL) v1 Specification

**Status:** v1 language specification (implemented through M7).
**Authoritative plan:** [Docs/ZenRenderLangPlan.md](ZenRenderLangPlan.md).
**Usage & operations guide:** [Docs/UsageGuide.md](UsageGuide.md).

## 1. Design goals and scope

ZRL defines three author-visible concepts:

1. **`pipeline`** — the application entry point. Declares host boundary inputs, required capabilities, named feature instances (`step`), connections, gates/bypasses, and requested `result` outputs. Lowers to `zen::rc::RenderPipeline`.
2. **`feature`** — a reusable typed unit exposing `input`, `output`, `setting`, and `requires` contracts. Its body is **either**:
   - a **composition body** (named `step` instances and `result` mappings) that lowers to `zen::rc::RenderSubgraph`, **or**
   - a **pass body** (resource declarations and `pass` declarations) that compiles to an immutable pass description and registers a `zen::rc::RenderFeatureType` factory in the candidate `RenderFeatureRegistry`.
   Mixing composition steps and GPU passes inside a single `feature` body is invalid in v1; a composition may instantiate pass-defined features alongside native C++ features.
3. **`pass`** — a unit of GPU work inside a pass-defined `feature`: `compute`, `transfer`, or full-screen `raster`.

Out of scope for v1: embedded GPU shader source, arbitrary CPU scripting, reflection over C++ host struct fields, recursive features/subgraphs, direct queue commands, backend-specific barriers, general mesh/ray-tracing command syntax, and binary serialization of pass-defined factories.

## 2. Lexical structure, imports and compilation budgets

- **Encoding & BOM:** Valid UTF-8. A single UTF-8 BOM (`0xEF 0xBB 0xBF`) is permitted **only at byte offset 0** of a source file and is skipped before tokenization (the first character after the leading BOM is at line 1, column 1, byte offset 3). Any UTF-8 BOM occurring after byte 0, invalid UTF-8 byte sequences, and embedded NUL (`\0`) bytes are lexical errors.
- **Line endings & source coordinates:** Both LF (`\n`) and CRLF (`\r\n`) are supported. `SourceSpan::line` is 1-based, `SourceSpan::column` is a **1-based UTF-8 byte offset from the start of the current line** (after any leading BOM on line 1), and `SourceSpan::byteOffset` / `SourceSpan::byteLength` record 0-based byte ranges in the raw input buffer.
- **Comments:** `//` line comments and non-nested `/* ... */` block comments.
- **Identifiers:** Case-sensitive `[A-Za-z_][A-Za-z0-9_]*`. Slash (`/`) is never valid inside an identifier; ZenRender reserves `/` to join nested instance paths (for example `GI/PixelGather` in `RDGDebugPass::featureInstance`).
- **Literals:**
  - `bool`: `true` | `false`
  - `uint32`: decimal (`0`..`4294967295`) or hex (`0x...`), checked for unsigned 32-bit overflow.
  - `float`: finite decimal floating-point literal (no NaN/Inf, no silent narrowing/overflow).
  - `string` / `name`: double-quoted UTF-8 string with escapes (`\"`, `\\`, `\n`, `\t`), used for import paths, shader/sampler program names, and `name` setting literals.
- **Reserved keywords** (never valid as ordinary user identifiers, including pin, step, setting, resource, pass, feature, or pipeline names):
  `import`, `as`, `pipeline`, `feature`, `input`, `output`, `setting`, `range`, `expose`, `requires`, `allow_culling`, `step`, `when`, `disabled`, `bypass`, `result`, `transient`, `history`, `version`, `next`, `pass`, `compute`, `transfer`, `raster`, `program`, `bind`, `dispatch`, `workgroup`, `copy_buffer`, `copy_texture`, `color_attachment`, `viewport`, `draw_fullscreen`, `never_cull`, `full_write`, `true`, `false`.
- **Contextual keywords** (recognized only in their grammar-specific positions and otherwise valid as ordinary identifiers such as pin names like `target`, `format`, `size`, or `sampler`):
  - Built-in type names in `PortType` / `ScalarType`: `bool`, `uint32`, `float`, `name`, `image`, `texture`, `buffer`.
  - Pass/resource field keys & qualifiers: `contents`, `format`, `extent`, `usage`, `size`, `invalid`, `slot`, `target`, `load`, `store`, `src_offset`, `dst_offset`, `prev`, `valid`, `width`, `height`.
  - Binding kinds in `BindStmt`: `sampled_texture`, `storage_image`, `storage_buffer`, `uniform_buffer`, `sampler`, `value`.
  - Built-in expression functions in `BuiltinCall`: `ceil_div`, `min`, `max`.
  - Mode/option enumerants in resource & attachment clauses: `preserve`, `undefined`, `unknown`, `host_written`, `clear`, `load`, `store`, `none`.

### Import resolution, names and alias rules

- **Path resolution & containment:** Import strings use UTF-8 relative paths with `/` separators (rejecting absolute paths, drive prefixes, NUL bytes, and `..` traversal escaping configured import roots). Resolution checks relative to the declaring file's directory first, then configured `CompileOptions::importRoots` in declaration order. Resolved paths are canonicalized, deduplicated so each canonical module is parsed once, tracked in `CompileResult::dependencies`, and checked for import cycles (`ZRL3xxx`).
- **Unaliased import (`import "lib.zrl";`):** Brings all top-level `feature` declarations from `lib.zrl` into the importing file's unqualified feature namespace. If two unaliased imports—or an unaliased import and a local `feature` declaration—define the same feature name, any unqualified reference (or conflicting unqualified import) is diagnosed as ambiguous (`ZRL3xxx`). Use an aliased import to disambiguate.
- **Aliased import (`import "lib.zrl" as Lib;`):** Binds the module to the local alias `Lib` without adding its features to unqualified scope. Features from that module must be referenced via qualified syntax `Lib::FeatureName`. Duplicate alias names within the same file are rejected (`ZRL3xxx`). An alias may not collide with a local or imported unqualified feature name if referenced ambiguously.
- **No transitive re-export:** Imports are file-local. Importing `a.zrl` does not expose features that `a.zrl` imported from `b.zrl`; a file must explicitly import any module whose features it names directly.
- **Libraries vs entry pipelines:** A module may define only `feature` declarations (a feature library). Importing a module that also defines a `pipeline` imports only its `feature` declarations; the active entry `pipeline` is always chosen from the root compilation unit.
- **No native shadowing:** Neither a local nor an imported `.zrl` `feature` may shadow a feature name already registered in the host's `RenderFeatureRegistry` (`ZRL3002`).

### Budgets and limits

All budgets align with `zen::rc::RenderPipeline` and `RenderPipelineAsset.cpp`:

| Budget | v1 default limit | ZenRender alignment |
| --- | --- | --- |
| Max single source file | 8 MiB (`8 * 1024 * 1024`) | `RenderPipeline::kMaxAssetBytes` |
| Max aggregate source bytes per compile | 16 MiB | Bounded compilation |
| Max imported files per compile | 256 | Bounded import graph |
| Max tokens per file | 262,144 | Bounded lexing |
| Max identifier / name length | 4,096 bytes | `kMaxName` in `RenderPipelineAsset.cpp` |
| Max parse/import nesting depth (`maxNestingDepth`) | 32 | Bounded recursive parsing & imports |
| Max nested subgraph depth (`maxSubgraphDepth`) | 32 | ZenRender subgraph expansion limit |
| Max expanded native steps | 4,096 | ZenRender expanded step limit |
| Max aggregate list entries / slots | 65,536 | `kMaxItems` in `RenderPipelineAsset.cpp` |
| Max resource declarations per pass feature | 256 | Bounded pass IR |
| Max diagnostics per compile | 256 | Bounded recovery |

## 3. Formal grammar (EBNF)

```ebnf
Module          = { ImportDecl } { TopLevelDecl } EOF ;

ImportDecl      = "import" StringLit [ "as" Ident ] ";" ;

TopLevelDecl    = PipelineDecl | FeatureDecl ;

PipelineDecl    = "pipeline" Ident "{" { PipelineItem } "}" ;

PipelineItem    = InputDecl
                | RequiresDecl
                | StepDecl
                | PipelineResult ;

FeatureDecl     = "feature" Ident "{" { FeatureHeader } FeatureBody "}" ;

FeatureHeader   = InputDecl
                | OutputDecl
                | SettingDecl
                | RequiresDecl
                | "allow_culling" ";" ;

FeatureBody     = CompositionBody | PassBody ;

(* --- Boundary & contract declarations --- *)

InputDecl       = "input" Ident ":" PortType ";" ;
OutputDecl      = "output" Ident ":" PortType ";" ;

PortType        = "bool"
                | "uint32"
                | "float"
                | "name"
                | "image"
                | "texture" [ "<" Ident ">" ]
                | "buffer"
                | Ident ;                      (* Registered opaque host type name *)

SettingDecl     = "setting" Ident ":" ScalarType "=" Literal [ RangeClause ] ";" ;
ScalarType      = "bool" | "uint32" | "float" | "name" ;
RangeClause     = "range" NumberLit ".." NumberLit ;

RequiresDecl    = "requires" Ident { "," Ident } ";" ;

(* --- Composition body (lowers to RenderPipeline / RenderSubgraph) --- *)

CompositionBody = { StepDecl | SubgraphResult } ;

StepDecl        = "step" Ident ":" QualifiedName [ StepGate ] "{" { StepItem } "}" ;
QualifiedName   = Ident [ "::" Ident ] ;       (* Optional import alias qualifier *)
StepGate        = "when" Ident                 (* Bool boundary input *)
                | "disabled" ;                 (* Static bypass: RenderStep::disabled = true *)

StepItem        = PinBinding
                | SettingAssign
                | BypassBlock ;

PinBinding      = Ident "=" SourceExpr ";" ;
SettingAssign   = "setting" Ident "=" ( Literal | "expose" Ident ) ";" ;
BypassBlock     = "bypass" "{" { PinBinding } "}" ;

SourceExpr      = Ident [ "." Ident ] ;        (* BoundaryInput or StepInstance.OutputPin *)

PipelineResult  = "result" Ident "." Ident ";" ;
SubgraphResult  = "result" Ident "=" SourceExpr ";" ;

(* --- Pass body (compiles to immutable pass IR + registered RenderFeatureType) --- *)

PassBody        = { ResourceDecl | VersionDecl | PassDecl | PassOutput } ;

ResourceDecl    = ImportResDecl
                | TransientResDecl
                | HistoryResDecl ;

ImportResDecl   = "import" Ident "=" ( "texture" | "buffer" )
                  "(" Ident "," "contents" ":" Ident ")" ";" ;

TransientResDecl = "transient" Ident ":" "texture" "{" { TexField } "}" ";"
                 | "transient" Ident ":" "buffer"  "{" { BufField } "}" ";" ;

TexField        = "format" ":" FormatExpr ";"
                | "extent" ":" "(" Expr "," Expr ")" ";"
                | "usage"  ":" "[" Ident { "," Ident } "]" ";" ;

BufField        = "size"  ":" Expr ";"
                | "usage" ":" "[" Ident { "," Ident } "]" ";" ;

HistoryResDecl  = "history" Ident ":" "texture" "{" { HistoryField } "}" ";" ;
HistoryField    = TexField
                | "invalid" ":" SourceExpr ";" ;

VersionDecl     = "version" Ident "=" "next" "(" ResourceRef ")" ";" ;
ResourceRef     = Ident [ "." ( "prev" | "next" ) ] ;

PassDecl        = "pass" Ident ":" PassKind "{" { PassStmt } "}" ;
PassKind        = "compute" | "transfer" | "raster" ;

PassStmt        = "program" ":" StringLit ";"
                | "allow_culling" ";"
                | "never_cull" ";"
                | BindStmt
                | DispatchStmt
                | CopyBufferStmt
                | CopyTextureStmt
                | ColorAttachStmt
                | ViewportStmt
                | "draw_fullscreen" ";" ;

BindStmt        = "bind" BindingKind "(" StringLit ")" "=" BindingValue
                  [ "full_write" ] ";" ;
BindingKind     = "sampled_texture" | "storage_image" | "storage_buffer"
                | "uniform_buffer"  | "sampler"       | "value" ;
BindingValue    = ResourceRef
                | StringLit                    (* Named host sampler *)
                | "(" StringLit "," ResourceRef ")" (* Combined sampler + texture *)
                | Expr ;

DispatchStmt    = "dispatch" "(" Expr "," Expr "," Expr ")"
                  [ "workgroup" "(" Expr "," Expr "," Expr ")" ] ";" ;

CopyBufferStmt  = "copy_buffer" "(" ResourceRef "->" ResourceRef
                  "," "src_offset" ":" Expr
                  "," "dst_offset" ":" Expr
                  "," "size" ":" Expr ")" ";" ;

CopyTextureStmt = "copy_texture" "(" ResourceRef "->" ResourceRef ")" ";" ;

ColorAttachStmt = "color_attachment" "("
                  "slot" ":" UIntLit ","
                  "target" ":" ResourceRef ","
                  "load" ":" Ident ","
                  "store" ":" Ident
                  [ "," "full_write" ] ")" ";" ;

ViewportStmt    = "viewport" "(" Expr "," Expr "," Expr "," Expr ")" ";" ;

PassOutput      = "output" Ident "=" ResourceRef ";" ;

(* --- Checked size and scalar expressions --- *)

FormatExpr      = Ident | ResourceRef "." "format" ;

Expr            = AddExpr ;
AddExpr         = MulExpr { ( "+" | "-" ) MulExpr } ;
MulExpr         = PrimaryExpr { ( "*" | "/" ) PrimaryExpr } ;
PrimaryExpr     = Literal
                | "setting" "." Ident
                | Ident [ "." Ident ]          (* Frame scalar, res.width/height/size, hist.valid, .x/.y/.z/.w *)
                | BuiltinCall
                | "(" Expr ")" ;
BuiltinCall     = ( "ceil_div" | "min" | "max" ) "(" Expr "," Expr ")" ;

Literal         = BoolLit | NumberLit | StringLit ;
NumberLit       = UIntLit | FloatLit ;
```

## 4. Input and output contract

### Built-in and host boundary types

Built-in names match `RenderFeatureRegistry::HostName` / `HostType` in `ZenRender/Source/Renderer/RenderPipelineAsset.cpp`:

| ZRL type | `RenderPort` constructor | Meaning |
| --- | --- | --- |
| `bool` | `RenderPort::Host<bool>(name)` | Per-frame host boolean scalar; valid as `when` gate input |
| `uint32` | `RenderPort::Host<uint32_t>(name)` | Per-frame host unsigned 32-bit scalar |
| `float` | `RenderPort::Host<float>(name)` | Per-frame host 32-bit float scalar |
| `name` | `RenderPort::Host<NameID>(name)` | Per-frame host `NameID` |
| `image` | `RenderPort::Host<RHIResourcePtr<RHITexture>>(name)` | Host-owned texture reference (imported inside a feature via `ImportTexture`) |
| `texture` / `texture<Fmt>` | `RenderPort::Texture(name, fmt)` | Build-scoped `RDGTexture` handle (`DataFormat::eUndefined` if `<Fmt>` omitted) |
| `buffer` | `RenderPort::Buffer(name)` | Build-scoped `RDGBuffer` handle |
| `<HostTypeName>` | `registry.HostType(NameID)` | Application-registered opaque host type (e.g. `SceneView`, `LightingSources`, `ReadbackBuffer`). Forwardable only across identical compatible ports; no field reflection in v1. |

### Pipeline vs feature results

- **Pipeline inputs (`RenderPipeline::inputs`):** Must be host types (`bool`, `uint32`, `float`, `name`, `image`, or registered host types). `texture` and `buffer` are build-scoped RDG handles and are valid only on `feature` boundaries.
- **Pipeline results (`RenderPipeline::results`):** Must reference `texture` or `buffer` output pins. In standalone `Renderer::Render` / `Prepare`, every requested result must resolve to the final explicit write version of an imported resource. In embedded `Renderer::Build`, results follow the host graph's writer rules.
- **Subgraph results (`RenderSubgraph::results`):** May return intermediate transient `texture`/`buffer` handles or compatible host bundles.
- **Shadowing rule:** A `.zrl` `feature` declaration may never shadow an existing feature name already registered in the caller's `RenderFeatureRegistry` (diagnostic `ZRL3002`).

## 5. Mapping from ZRL constructs to public ZenRender APIs

| ZRL construct | Public ZenRender API |
| --- | --- |
| `pipeline P { ... }` | `zen::rc::RenderPipeline` |
| `input x: T;` (pipeline) | `RenderPipeline::inputs.push_back(RenderPort{...})` |
| `requires Cap;` (pipeline) | `RenderPipeline::capabilities.push_back(NameID("Cap"))` |
| `step S: F { ... }` | `RenderStep{name, type, inputs, parameters, enabledBy, bypass, disabled}` |
| `when flag` / `disabled` + `bypass { ... }` | `RenderStep::enabledBy`, `RenderStep::disabled`, `RenderStep::bypass` |
| `pin = a;` / `pin = A.out;` | `RenderConnection{pin, RenderSource{{}, a}}` / `RenderSource{A, out}` |
| `setting p = val;` / `setting p = expose g;` | `RenderParameter{p, val, {}, {}, {}}` / `RenderParameter{p, defaultVal, {}, {}, g}` |
| `result S.out;` | `RenderPipeline::results.push_back(RenderSource{S, out})` |
| Composition `feature G { ... }` | `RenderSubgraph{name, inputs, outputs, steps, results, defaults}` in `RenderPipeline::subgraphs` |
| `setting s: T = d range lo..hi;` | `RenderParameter{s, d, lo, hi, {}}` in `RenderSubgraph::defaults` or `RenderFeatureType::defaults` |
| Pass `feature F { ... }` | `RenderFeatureType` registered on candidate `RenderFeatureRegistry` with shared runtime `RenderFeature` implementation |
| `allow_culling;` | `RenderFeatureType::allowCulling = true` (and per-pass `RDGPassDescBase::allowCulling`) |
| `import r = texture(pin, contents: ...);` | `RDGResourceManager::ImportTexture(ptr, RDGImportContents)` |
| `import r = buffer(pin, contents: ...);` | `RDGResourceManager::ImportBuffer` / `ImportHostWrittenBuffer` |
| `transient r: texture { ... };` | `RDGResourceManager::CreateTexture(RDGTextureDesc)` |
| `transient r: buffer { ... };` | `RDGResourceManager::CreateBuffer(RDGBufferDesc)` |
| `version v = next(r);` | `RDGResourceManager::CreateVersion(r)` (explicit versioning only; never mixed with automatic versioning) |
| `history h: texture { ... };` | Per-view persistent `RHIResourcePtr<RHITexture>` imported afresh per build + `RenderBuild::TrackHistory` (standalone) or host-owned binding (embedded) + `RenderFeature::OnSubmission` |
| `pass P: compute { ... }` | `RenderGraph::AddComputePass(RDGComputePassDesc)` + `BindStorageBuffer`/`BindStorageImage`/`BindSampledTexture`/`BindUniformBuffer`/`BindSampler` + `encoder.Dispatch(...)` |
| `pass P: transfer { ... }` | `RenderGraph::AddTransferPass(NameID)` + `CopyBuffer` / `CopyTexture` / `NeverCull` |
| `pass P: raster { ... }` | `RenderGraph::AddGraphicsPass(RDGGraphicsPassDesc)` + `AddColorOutput` + `SetRenderArea` + `BindSampledTexture` + `encoder.Draw(3, 1, 0, 0)` |
| `output out = r;` | `RenderBuild::Output(NameID("out"), handle)` |
| Offline/online graph check | `RenderPipeline::Validate(diagnostic, availableCapabilities)` |
| Composition-only binary export | `RenderPipeline::Save(bytes, error)` / `RenderPipeline::Load(bytes, registry, error)` |

## 6. Minimal agreed pass forms (v1)

Shipped v1 pass forms cover three pass kinds:

1. **Compute pass:** Single external program resolved via host services, named bindings (`storage_buffer`, `storage_image`, `sampled_texture`, `uniform_buffer`, `sampler`, `value`), optional explicit `full_write` only when coverage is guaranteed, checked direct `dispatch(gx, gy, gz)` with optional `workgroup(wx, wy, wz)` contract verified against shader reflection and device limits. Never silently rounds up an unguarded shader dispatch.
2. **Transfer pass:** Checked `copy_buffer(src -> dst, src_offset, dst_offset, size)` and `copy_texture(src -> dst)` on explicit resource versions, validating matching usage flags, formats, extents and byte bounds before recording.
3. **Full-screen raster pass:** Single external vertex+fragment program, explicit color attachment (`slot`, `target`, `load`, `store`, optional `full_write`), explicit `viewport(x, y, w, h)`, sampled texture + sampler bindings, and fixed `draw_fullscreen` (`encoder.Draw(3, 1, 0, 0)`, no depth attachment, cull disabled, dynamic viewport/scissor). Scene draw-list construction stays in native features.
4. **Temporal history resources:** `history h: texture { format: ...; extent: ...; usage: [...]; invalid: <bool_expr>; };` exposes `h.prev` (previous valid texture), `h.next` (distinct next write target via `version v = next(h.next);`), and boolean `h.valid` (false on first frame, resize, camera cut, or incompatible reload). Standalone mode uses `RenderBuild::TrackHistory`; embedded mode uses host-managed submission callbacks (`HistoryExecutionMode::eHostManaged`).

**Culling rule:** Opt into feature-level or pass-level `allow_culling` **only** when every observable effect is represented by transient resource writes and no external/imported host target or persistent history write can be skipped improperly. Features or passes that perform observable writes to imported host resources must omit `allow_culling`.

## 7. Diagnostics contract and CLI exit statuses

Every diagnostic produced by `zen::zrl::Compiler` carries:

- **`phase`**: `Input`, `Lex`, `Parse`, `Import`, `Resolve`, `Lower`, `Validate`, `Emit`
- **`severity`**: `Error`, `Warning`, `Note`
- **`id`**: Stable string identifier (`ZRL0xxx` Input/Budget/Reload Snapshot, `ZRL1xxx` Lex, `ZRL2xxx` Parse, `ZRL3xxx` Import/Resolve, `ZRL4xxx` Lower/Type/Setting, `ZRL5xxx` Pass/Expression/Resource, `ZRL6xxx` ZenRender Validate forwarding, `ZRL7xxx` Emit/CLI)
- **`location`**: File path, 1-based line, 1-based UTF-8 byte column, 0-based byte offset and byte length (`SourceSpan`)
- **`featurePath`** and **`pin`**: Nested ZenRender instance path (e.g. `GI/PixelGather` or `Second`) and port/pass name when applicable
- **`message`**: Actionable human-readable message
- **`notes`**: Related declaration sites, import chains, or native `RenderDiagnostic` context

When a native `RenderPipeline::Validate` diagnostic has no unique pin-level source location, the compiler anchors it to the nearest containing `step`, `feature`, or `pipeline` declaration and appends a note explaining the mapping.

### `zrlc` exit codes

| Exit code | Meaning |
| --- | --- |
| `0` | Success (all requested checks/outputs completed with zero errors) |
| `1` | Compilation, validation, contract or I/O error (diagnostics printed to `stderr`) |
| `2` | Invalid CLI invocation / arguments or unknown host profile |

## 8. Resource retention and stock scene protection

### How an authored pass feature retains its resources

1. **Immutable compiled description (compile-time):** Compiling a pass-defined `.zrl` `feature` lowers its resources, expressions, bindings and passes into a self-contained, immutable `AuthoredFeatureDesc` object stored behind a shared immutable handle (`std::shared_ptr<const AuthoredFeatureDesc>`). Source buffers, lex tokens, AST nodes and symbol tables are discarded immediately after compilation completes; no pointers into parse trees or setup parameter spans survive.
2. **Factory capture (registry-time):** The compiler registers a `RenderFeatureType` in the **candidate** `RenderFeatureRegistry` whose `create` callback captures the immutable `AuthoredFeatureDesc` handle plus any explicit host-supplied service handles (shader program resolver, sampler table, persistent resource allocator policy). A non-empty `historyKey` hashes the immutable description content, resolved program revisions and host contract identity so `Renderer::Configure` automatically resets incompatible histories on reload.
3. **Per-view live instance (runtime):** When `Renderer::Configure` instantiates a view, the factory allocates one `AuthoredRenderFeature` (`zen::rc::RenderFeature`) per `(view, instancePath)` copying validated setup parameters by value into the instance. Only mutable per-view state (persistent history `RHIResourcePtr<RHITexture>` storage, provisional queued submission ring indexed by `build.Frame()`, last extents/settings) lives on this instance.
4. **Per-build graph handles (frame-time):** Inside `AuthoredRenderFeature::Build(RenderBuild&)`, transient resources are created via `RDGResourceManager::CreateTexture`/`CreateBuffer` and persistent/host resources are imported afresh via `ImportTexture`/`ImportBuffer`. Build-scoped `RDGTexture`/`RDGBuffer` handles are never cached across builds; they and small scalar values are copied by value into RDG pass command lambdas. Borrowed host objects (`RHIShader*`, `RHISampler*`, host-owned targets) remain owned by the application and must outlive recorded graphs and pending GPU retirement per `ZenRender/Docs/RDG.md`.

### How the stock scene remains protected

`zen::rc::RendererServer::ConfigureScenePipeline` (in `ZenRender/Source/Renderer/RendererServer.cpp`) enforces a strict trust boundary that ZenRenderLang preserves without modification:

1. **Trusted registry reconstruction:** `ConfigureScenePipeline` constructs a fresh `RenderPipeline candidate` by calling `CreateScenePipeline(candidate)` and copies **only** `steps`, `subgraphs`, `results`, and `capabilities` from the caller's pipeline. It **never** adopts `pipeline.registry` from an external or compiled candidate. Consequently, an authored `.zrl` pass feature registered in a candidate registry cannot inject arbitrary factories into `RendererServer`; any step referencing a non-stock feature type fails validation cleanly with an unknown feature type error.
2. **Input and result contract enforcement:** `ConfigureScenePipeline` verifies that the candidate declares the exact ten host inputs expected by `RendererServer` and exactly one requested result (`Presentation.color`).
3. **ScenePreview structural policy:** Its validation visitor rejects duplicate instances of any scene service, rejects conditional gates on any feature other than `Skybox`, rejects any result bypassing `Presentation`, rejects disconnected steps that do not feed the presentation path, and requires `Skybox`, `ToneMapping` and `Debug` on the active path.
4. **Safe failure isolation:** Validation runs before `PrepareForResourceReconfiguration()` and `m_renderer->Configure(candidate)`, so any rejected edit leaves the currently active stock scene pipeline and view histories completely intact. Authored pass-defined ZRL features execute on the generic `zen::rc::Renderer` where the host explicitly supplies and owns its registry, shaders and services.

## 9. Worked examples

The four required design examples from Section 3 live under `Examples/Spec/`:

1. [01_gate_with_bypass.zrl](../Examples/Spec/01_gate_with_bypass.zrl) — Gate with a bypass (`TwoViews` pattern: host inputs, repeated `CopyTexture`, `when enabled` with explicit `bypass`).
2. [02_reused_subgraph.zrl](../Examples/Spec/02_reused_subgraph.zrl) — Reusable composition `feature` lowering to `RenderSubgraph` with typed boundary pins and ranged/exposed `setting`.
3. [03_typed_gi_bundle.zrl](../Examples/Spec/03_typed_gi_bundle.zrl) — Self-contained feature library forwarding opaque host GI bundles (`GIGather`, `ProbeSources`, `LightingSources`) through a reusable subgraph enforcing `PixelGather.sources`.
4. [04_two_pass_effect.zrl](../Examples/Spec/04_two_pass_effect.zrl) — Two-pass authored features combining compute dispatch, transient allocation, explicit version writes, exact unguarded dispatch bounds (`256`), and transfer/raster consumption of imported host targets.

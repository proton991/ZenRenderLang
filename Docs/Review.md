# Local implementation review

The authoritative task list is [ZenRenderLangPlan.md](ZenRenderLangPlan.md). This log records independent reviews and any outstanding cases. The unmodified external plan at E:/Dev/ZenRenderLangPlan.md had SHA256 28B9B781AC87DB39E79116EE23EE10546A073F4708AF5A90D45631853C4CE6EE.

Work began in an absent E:/Dev/ZenRenderLang directory on 2026-12-15. The new repository has no remotes. The development branch is codex/zenrenderlang-v1. The implementation worker is C:/Users/cxy/AppData/Local/agy/bin/agy.exe 1.5.30 in local print mode. Work orders and session reports live under the excluded .review/ directory alongside manager build and test logs. Each reviewed code revision is identified by the Git tree hash before updating the checklist and this log.

## Dependency baseline

Each revision and status listing below ends with the hash of the local binary diff from HEAD. This is a working tree comparison, including uncommitted GI edits. The inventories use GIT_OPTIONAL_LOCKS=0 in the sibling checkouts.

```text
ZenEngine aa8359e0c3a823def11594e4b338132f4fc6ce4d
## main...origin/main
 M Docs/HybridGI/HWRTMaterialAndGICleanupPlan.md
 M Docs/ZenRenderGIRefinementPlan.md
 m ZenRender
 m ZenTest
?? Tools/prepare_transmissive_gltf.py
1908564390398c39cc342857be60706ebfeac4b4
ZenEngine/ZenFoundation e634082df38fdfd513f9229ccf443007f9c679bd
## main...origin/main
e69de29bb2d1d6434b8b29ae775ad8c2e48c5391
ZenEngine/ZenRHI 8d21fd0860c22e5fa767222d53d6b503c2cd1fdf
## main...origin/main
e69de29bb2d1d6434b8b29ae775ad8c2e48c5391
ZenEngine/ZenRender 2b44b2f46c0660ba656f6b1f3928ba6ff91c650d
## main...origin/main
 M Include/ZenRender/Features/GI/GlossyReflections.h
 M Include/ZenRender/Features/Shared/ScreenProbeGI.h
 M Shaders/VoxelGI/glossy_reflection.glsl
 M Shaders/VoxelGI/glossy_reflection_clamp.comp
 D Shaders/VoxelGI/glossy_reflection_clear.comp
 D Shaders/VoxelGI/glossy_reflection_filter.comp
 M Shaders/VoxelGI/glossy_reflection_filter_common.glsl
 M Shaders/VoxelGI/glossy_reflection_filter_horizontal.comp
 M Shaders/VoxelGI/glossy_reflection_filter_vertical.comp
 M Shaders/VoxelGI/glossy_reflection_temporal.glsl
 M Shaders/VoxelGI/screen_probe_clear.glsl
 M Shaders/VoxelGI/screen_probe_filter.glsl
 M Shaders/VoxelGI/screen_probe_gather_specular.glsl
 M Shaders/VoxelGI/screen_probe_history.glsl
 M Shaders/VoxelGI/screen_probe_pixel_guide.glsl
 M Shaders/VoxelGI/screen_probe_place.comp
 M Shaders/VoxelGI/screen_probe_reflection_history.glsl
 M Source/Features/GI/GlossyReflections.cpp
 M Source/Features/GI/GlossyReflectionsFeature.cpp
 M Source/Features/GI/ScreenProbeFeature.cpp
 M Source/Features/GI/ScreenProbeGI.cpp
 M Source/Renderer/ShaderPrograms.cpp
218cac0117ac5b5de27bed499e0b1b314efe8ebe
ZenEngine/ZenAssetProcessor 39985234d35cc5fe65fe0b20726d05224d6ba90a
## main...origin/main
e69de29bb2d1d6434b8b29ae775ad8c2e48c5391
ZenEngine/ZenTest 2800e8a295f0c52d3fd5b5aa4ce0d905ab2cc80a
## main...origin/main
 M Playgrounds/PG06_DynamicTemporal/wall_flicker.py
 M RenderCore/GPU/Modules/HybridGIPassListTests.inl
02ee339d60d8ff15b05a1643f3692fdfefc7258b
ZenEngine/ZenSample 4bbb2df933c202a86412b1c46e7200a301635635
## main...origin/main
e69de29bb2d1d6434b8b29ae775ad8c2e48c5391
```

The manager uses the MSVC x64 Developer PowerShell with CMake 4.4.2. For independent incremental checks, use the following in addition to the documented presets.

```powershell
cmake --preset zrl-minimal -B build/cpu -G "Ninja Multi-Config" -A "" -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --preset zrl-validation -B build/full -G "Ninja Multi-Config" -A "" -DFETCHCONTENT_FULLY_DISCONNECTED=ON
cmake --build build/full --config Release --parallel 12
ctest --test-dir build/full -C Release -L unit --output-on-failure --no-tests=error -V
```

## M0 · Accepted

Baseline empty repository. Reviewed tree 1e72b579b4824d25976559505f34cc884829a04d.

Clean MSVC Release builds (Visual Studio build/review0, Ninja build/cpu and build/full), 4/4 minimal unit cases in Release and Debug, 5/5 validation unit cases. dumpbin /dependents found only system and C++ runtime libraries. An attempted check failed explicitly with exit 3 at the M0 stub. Evidence in .review/m0-test.log, m0-debug.log, cpu-test.log, full-test.log, m0b.jsonl and m0c.jsonl. The first documentation repair session stalled and was replaced. Reviewed fixes removed a dangling GI example pipeline, constrained the unguarded dispatch and defined contextual names and import rules. Approved direct compute, checked copies and one full-screen color attachment. The existing ZenEngine Docs/ZenRenderGIRefinementPlan.md changed independently at 13:50, yielding main repository diff hash bad5d2ba30dcce9605e9b684070d6dfdf3cdb57c. No sibling files edited by this project.

## M1 · Accepted

Baseline 69420c4. Reviewed tree 0f710063c0dc16dfdc1f676892a22b3d16fc8efc.

Reviewed lexer, recursive descent, AST ownership, loader, name resolution and CLI diagnostics. An independent CRLF/BOM import with a multibyte comment failed at 3:22 and 4:17 twice, then passed when repaired. MSVC AddressSanitizer Release 9/9 tests plus 128 invalid byte streams, malformed UTF-8, size, cycle, traversal and truncation checks passed. Full Release 10/10. Evidence .review/m1.jsonl, m1pre-test.log, m1final-test.log, frontend.py and m1-asan-probes.log. Run python .review/frontend.py build/asan/Tools/Release/zrlc.exe --syntax-only. No output requested in this mode. Atomic replacement testing follows with M2. Use -I for access to sibling modules outside a nested declaring directory.

## M2 · Accepted

Baseline 0ad8575. Reviewed tree 351b8325243dd80520f626977e4212dcf4378f64.

Minimal 11/11, full 12/12 Release unit, GPU 4/4 Vulkan RTX 5080 621.47, inline/threaded x async disabled/available. View 1 Seed/First/Second (3), view 2 Seed/First (2). All 1024 RGBA8 pixels matched red and green then magenta and cyan after failed edit and configuration. Bypassed destination stayed blue. Second.source at 28:9. Reopened binary in a fresh CLI process, and checked a renamed instance changed it. Locked file and failed validation preserved previous bytes. Review corrections replaced a duplicate copy implementation with ZenRender::Features and measured the executor's live threading mode. Validation layer active, two instance extension availability warnings, no VUID messages. Evidence .review/m2-{cpu,full,cli,gpu}.log and m2fix.jsonl. Run python .review/m2.py build/full/Tools/Release/zrlc.exe.

## M3 · Accepted

Baseline 8881221. Reviewed tree 68441f1cc57a5a91fcde4cd88a47c51a0edaaf7f.

15/15 Release unit, 8/8 GPU. Matched 128x128 PBR and fourth settled hardware GI, sky on/off, inline/threaded and async off/on. All 48 full buffer comparisons exact (native repeat, flat ZRL, GI subgraph). Probe age 3. PBR 7 live passes, GI 44. In grouped queue mode 1 and 13 groups respectively. Unchanged normalized passes, accesses, versions and dependencies. Verified server policy negatives and rejected Lighting.sources at 123:9. My same-name nested alias case failed before the review fix. Reserving the outer name before recursive lowering fixed it, including deterministic binary save and expanded Outer/Inner/Copy. Evidence .review/m3-{unit,gpu,cli}.log, m3-files.sha256 and m3-inventory.txt. External ZenRender GI shader and ZenTest diffs changed since M0, compared both paths in one binary/shader set. Compute fallback GI was not selected.

## M4 · Accepted

Baseline f0983ca. Reviewed tree 40fe1a977fee9dd34c70547e89d2917698d10ac5.

19/19 Release unit, 4/4 ComputeTransferGpu. Same unchanged ComputeHost binary ran imported ComputeReadback and independent .review/probes/pattern.zrl. Both wrote 256/256 exact values (3, 2179 at midpoint, 4338 last), one compute + transfer, one dependency, final imported version. Guarded 1/65/133, two-feature offset and 19x13 image matched. Adversarial coverage fixes constrain dispatch dimensionality, guard counts, scalar kind, physical aliases and unsupported texture views. Bounded binary expression depth. Removed unsafe partial reuse key and split lowering, evaluation and runtime. Manager checks in .review/m4.py, m4-cli.log, m4host-final.log, m4-unit.log, m4-gpu.log, m4-files.sha256. Binary export of authored programs rejected. See m4fix and m4views for revised tests.

## M5 · Accepted

Baseline d90d89f. Reviewed tree 28418ffd033567417941c9f48e52056827c770f5.

Full Release build and unit 25/25, RasterMixedGpu 4/4. Full 67x43 gradient/composite image and both 53x37 and 71x29 mixed images matched native byte for byte. Normalized RDG matched 2 presentation passes and 6, 5 or 4 live mixed passes depending on bypass, one unused transient culled. No extra submission or wait in the feature. My preserved target with load none and no full_write reproduced a false positive. Repaired both offline and runtime checks with an explicit host coverage guarantee. The headless worker could not launch two builds, so the manager rebuilt and ran the corrected tests using .review/test.ps1 m5b build/full and CTest. See .review/m5-cli.log, m5b-test.log, m5-gpu.log, m5-files.sha256 and m5report.jsonl.

## M6 · Accepted

Baseline c6be675. Reviewed tree 6156f7ba0ade793867fd79868ecdf0678a0800a2.

I reviewed HistoryStorage, authored evaluation and lowering, embedded completion, tests and renderer retirement. Sent back resizes invalidating borrowed slots, reuse without retirement evidence, dropped embedded callbacks, abandoned extents, alias checks and an unreliable rejection fixture. The revised fixture warms the spare pool before gating the controlled backend. Release unit 28/28, three temporal cases repeated ten times each, temporal GPU 4/4. Controlled F1 wrote Tex13 at serial 1, F2 read it at 3. With completion 1 the next write used Tex21, with completion 3 Tex13 was recyclable. Both queued frames 4 and 5 rejected without advancing accepted history. On RTX 5080 all four modes matched every readback. View 101 advanced 10,15,20 across preparation and bypass, cut 77,82 then resize 33,37,41. View 202 and repeated instances remained independent. Checked live edits, host cancellation and view destruction. Each run reclaimed all 24 allocations. See .review/m6-unit.log, m6-repeat.log, m6-gpu.log and m6 inventory.

## M7 · Accepted

Baseline 971c50e. Reviewed tree 0e962484f5a43919e81fbfae74205e7fd55a658e.

Reviewed reload, snapshots, ownership, installed example, package config, documentation and stock tests. My ASan probe originally reproduced five failures (foreign and unrequested revisions, syntax-only publication, ignored limits, oversized root underflow). All now pass, including the new regression cases. Fixed generated ZRL literals in the second shader contract and a broken migration example. Verified both guide snippets, including 133/133 values and binary reopening. Full Release 29/29 unit, stock 4/4 GPU, minimal ASan 25/25 plus malformed input probes. Unknown ExternalStockOverlay was rejected by the actual stock server and a frame rendered before recovery. A separate manager-only headless probe compiled the read-only ZenEditor FeatureGraphDocument.cpp with existing ZenCore libraries. New, Load, Save, reload, RequestPreview, ConfigureScenePipeline and PreviewResult succeeded. Independent layout zoom 0.625, original and resaved 3,560-byte assets SHA256 6D37A4256EB39157A2645B478230183ECDA380F2485CB3321AB2AD545C3D95A9. No GUI automation.

Installed to a fresh SDK under TEMP, copied the client outside both trees, cleared source overrides and checked its CMake cache and Ninja inputs for checkout paths. Unit 1/1, GPU 4/4. Each mode matched all 64 words on six frames. Endpoints 107..170 retained through broken import and stale completion, 150..213 after recovery and contract failure, 350..539 with revised shader. Evidence in .review/editor.log, m7-isolation.log, m7-asan-test.log, m7-unit-test.log, m7-stock.log, m7-guide.log, m7-external.log, m7-client-gpu.log and m7-external.sha256. Run .review/external.ps1 with a new label to repeat.

## M8 · Accepted

Baseline 7a8c665. Reviewed tree 6bf1a237ca35f1ee8637b39c2ae82c2519e82f61.

I accepted all five demonstrations in section 1. The worker prepared [the handoff](Handoff.md) and gave me the odd-count effect brief. The worker's fresh Ninja configure hit MSVC C1902 in its headless environment. I built the release configurations independently from empty directories in Developer PowerShell. Comparing the first clean CTest lists against the incremental builds revealed one omitted consumer per configuration. The agent moved test registration before the examples, corrected project-relative paths, pinned fixture line endings and fixed duplicate package initialization. I repeated the full matrix from empty preset directories after the fixes.

| Independent check | Passed | Failed / skipped |
| --- | ---: | ---: |
| Minimal CPU, Release and Debug | 25 + 25 | 0 / 0 |
| Validation CPU, Release and Debug | 29 + 29 | 0 / 0 |
| Validation GPU, Release | 20 | 0 / 0 |
| Installed application, Release | 1 CPU + 4 GPU | 0 / 0 |
| Installed minimal consumer, Release | 1 CPU | 0 / 0 |
| MSVC AddressSanitizer, Release | 25 CPU + 1 isolation probe | 0 / 0 |

- **Two views passed.** Checked 32×32 readbacks, three vs two live passes, untouched bypass target, the failed edit location and recovery in both views. Binary reopen, invalid replacement, locked-file failure and altered-instance export all passed in separate CLI invocations.
- **Stock scene passed.** Matched all ten inputs and 18 instances. Native repeat, flat and grouped GI graphs gave 48/48 exact full-buffer comparisons across 128×128 PBR and settled frame 4 GI, sky on and off, with zero maximum error and zero affected pixels. No extra live RDG work. The native registry rejected the authored overlay and continued rendering. Preview through the real editor document and server was exercised headlessly in M7.
- **Authored features passed.** Verified compute, transfer, fullscreen raster and the mixed workload. I authored [DoubleOffset.zrl](../Examples/ComputeHost/DoubleOffset.zrl) using the public guide and unchanged shaders. The same executable ran all 12 combinations of four modes and three variants. Each checked all 197 words. Enabled produced 128/1794/3460 at first/middle/last with four live passes and three dependencies. Bypassed produced 43/1709/3375 with three passes and two dependencies. Changing 85 to 86 produced 129/1795/3461. A bad binding yielded ZRL5033 at 47:29. Async disabled used the ungrouped path. With async available the dependent chain used one group on graphics.
- **Temporal passed.** Matched the frame-by-frame sequences, queued rejection, cancellation, resize, cut, bypass, reconfiguration and retirement checks. Every GPU variant reclaimed 24/24 allocations. The negative embedded history case intentionally logged a lifecycle error.
- **Installed consumer passed.** Rebuilt the dependency SDK offline. Verified the CLI, new host type, native feature, owned imports, stale discard and six-frame V1/V2 sequence in an isolated TEMP client. Checked both a single clean prefix without checkout paths and separate package prefixes. Installed copies remain under build/zrl-prefix and build/m8-sdk-prefix. Temporary client trees under TEMP named ZenRenderLang-m7pre-01a27901, ZenRenderLang-m7-01a27911 and ZenRenderLang-m8-01a2791c remain after policy blocked cleanup.

### Reproduction and evidence

Run the commands in [Handoff.md](Handoff.md) sections 3 and 4. For the additional full Debug checks use `cmake --build --preset zrl-validation-debug` and `ctest --preset zrl-validation-debug -L unit --output-on-failure --no-tests=error`. The manager ran the following from the repository root after the release build.

```powershell
build/zrl-validation/Tools/Release/zrlc.exe check --profile compute Examples/ComputeHost/DoubleOffset.zrl
build/zrl-validation/Examples/ComputeHost/Release/ZenRenderLangComputeHost.exe Examples/ComputeHost/DoubleOffset.zrl --elements 197 --flag 1 --verify-offset 125 --threaded --async on
build/zrl-validation/Examples/ComputeHost/Release/ZenRenderLangComputeHost.exe Examples/ComputeHost/DoubleOffset.zrl --elements 197 --flag 0 --verify-offset 40 --inline --async off
```

Local evidence under .review includes m8final-commands.log, m8final-*-full.log, m8-repeat-gpu-full.log, m8final-effect.log, m8-external.log and m8-client-gpu.log. A second GPU run after the Debug shader build passed 20/20 with identical 140 selected pixel, workload, differential and retirement records. Sanitizer flags were /fsanitize=address /Zi with /DEBUG /INCREMENTAL:NO. The scripts sanitize.ps1, reload.ps1, probes.ps1 and effect.ps1 take a fresh log label. All 128 malformed byte streams were rejected. Formatter dry-run passed for all tracked C++ files. Minimal zrlc had only Windows and C++ runtime DLLs.

| SHA256 subject | Digest |
| --- | --- |
| m8final-files.sha256, including 608 SPIR-V files | C94707F29F200F15B743D3E935E9875BADAB296A065B4F393913F2E77F9550D2 |
| m8-external.sha256 | A6033BDFDE432BAF6175C55CF1D398DDCEB0C3DAC248B727426F9842E76F17FE |
| m8final-inventory.txt | 9E9FB00A79A37B232A4EB3E0C162E0580E91DA43D8F7474237BB17356C88C77C |
| Release ComputeHost before and after the challenge | E0BDED257CF718E6F8A5062F6242060E7869713F096FBA3E454E4C00B179D9CE |
| DoubleOffset.zrl | 0F72F4D21E4A3D193C1EED82D50E3DB700BE6C2E85B864113C5CA7E6DA33CCED |

RTX 5080, Vulkan 621.47, inline and threaded with async disabled and available. The validation layer reported no VUID errors. VK_EXT_validation_features and VK_EXT_layer_settings were unavailable. Build warnings include conversions in upstream headers and missing SPIRV-Tools Debug symbols. Hardware GI was selected. Compute fallback, GUI interaction, timing and other GPUs were outside the observed coverage.

I checked all 89 changed paths against M0 (m8-changed-paths.txt). No upstream edits, remote, tags or publication. All seven original HEADs and the external plan hash were unchanged. Independent edits during the project left new diff hashes for ZenEngine beecd045e64341c49071216acb394c498174f072, ZenRender 7d4fad5b566a0f4e158a8f18664040489c55dbcf and ZenTest 3d2e758213b82a754876991c06defa2ab36a9940. The final ZenRender dirty paths also include GIFeatures.h and ScreenProbeGatherFeature.cpp. The start and end inventories for M8 matched.

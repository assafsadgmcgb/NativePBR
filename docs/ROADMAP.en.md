# NativePBR development roadmap · 0.95 to 2.50

[简体中文](ROADMAP.zh-CN.md) | **English** · [Home](../README.en.md) · [Implementation status and open issues](STATUS-0.96-0.99.en.md)

This document preserves the original plan, dependencies and acceptance criteria. Some work described here has since shipped. For current evidence, read the [H3 status report](STATUS-0.96-0.99.en.md). Identifiers such as E01 refer to development experiments.

## Milestones and dependencies

P0 covers correctness, stability and release requirements. P1 covers core improvements, P2 covers specialized features and P3 extends rendering to new object types. Priority does not measure completion.

| Version | Focus | Priority | Dependencies and deliverables |
| --- | --- | --- | --- |
| [0.95](#v095) | Memory and performance | P0 | Run isolated comparisons to separate fixed overhead from sustained growth. |
| [0.96](#v096) | Frame timing and shimmer | P0 | Use 0.94 as the baseline for history validity and motion comparisons. |
| [0.97](#v097) | Indirect light and ambient occlusion | P0 | Use the timing checks from 0.96 to calibrate fill. |
| [0.98](#v098) | Skylighting and layered shadows | P0 | Identify channel writers and consumers before adjusting shadow contributions. |
| [0.99](#v099) | Hybrid reflections | P1 | Establish SSR availability, valid pixels and responsibility for compositing. |
| [0.99.1](#v0991) | Complex Material support | P1 | Start with the family verified in I01 and preserve manual overrides. |
| [0.99.2](#v0992) | Advanced parallax and self-shadowing | P1 | Identify height channels and reuse existing parallax occlusion mapping (POM). |
| [0.99.3](#v0993) | ENB wetness integration | P1 | Identify reflection sources and retain layered water film. |
| [0.99.4](#v0994) | Dynamic light integration | P1 | Preserve extra lights and brightness corrections. Detect duplicate contributions. |
| [0.99.5](#v0995) | Stability and performance | P0 | Integrate accepted changes and measure each feature's cost. |
| [0.99.6](#v0996) | Settings, diagnostics and compatibility | P0 | Extend the menu, migrate old settings and support rollback. |
| [1.00 RC / 1.00](#release) | Release acceptance | P0 | Test the full modlist and regression matrix. Complete the release checklist. |
| [1.10–1.70](#future) | Weather, characters, equipment, water, adaptation, performance and ENB versions | P2 | Validate each feature in dedicated scenes. |
| [2.00–2.50](#v2) | Architecture, terrain, vegetation, creatures and special materials | P3 | Verify rendering paths and shader coverage first. |

Validate 0.99.1 → 0.99.2 and 0.99.3 → 0.99.4 independently, then bring them together in 0.99.5. Features with limited evidence or high costs can stay experimental and off by default. Document limitations in the release notes.

<a id="baseline"></a>
## 0.94 baseline and reuse

**Implemented** means runtime code or tools exist. Availability can depend on settings, materials, shader variants or external plugins. **Refine** means an existing path needs calibration or extension. **Studied** means ENB experiments demonstrate some behavior but NativePBR integration still needs validation. **New** means a complete implementation was not confirmed. **Research** means there is insufficient evidence to choose an approach.

| System | Implemented and reusable | Refine | New work or research |
| --- | --- | --- | --- |
| Core PBR | Metalness, roughness, GGX, Fresnel, BRDF LUT, ORM, RMAOS, material overrides, normals, bent normals, emission and highlight hue | Material and vertex AO, dark-metal compensation, microshadows, exposure response | Diagnostics for individual lighting contributions |
| Advanced materials | Anisotropy, clear-coat tint and independent normals, fuzz, glints, thin transmission, approximate scattering, porosity and water film | Brushing direction, coat and base energy, distant glints, fabric and skin response | Character-specific models and ENB subsurface scattering (SSS) integration |
| Parallax | Height masks, `PbrHeightUV` tracing and hit interpolation, angle and distance fades, original opacity UVs | Height scale, sample tiers, boundaries and alignment across maps | Directional and point-light self-shadowing, separate height maps |
| ENB integration | 0.505 DLL hash check, fallback for unknown versions, device and format checks, exposure, dynamic cubemaps, AO/SSIL, skylighting and IBL tint | Resource timing, toggles versus actual contributions, invalidation and energy balance | Cross-pass resource diagnostics and separate support for additional versions |
| Reflections | Static cubemaps, dynamic probe capture and updates, reprojection, transitions, SkyVolume, local parallax correction, diffuse irradiance, GGX prefiltering, mip curves, coat and film reflections | Transitions, roughness filtering, fallback and performance | SSR validity, hybrid reflections and history stability |
| Local lights | Native directional and point lights, extra mesh lights, emitter radius, continuous response, approximate bounce, Lamplighter routing and screen-space light data | Version checks, extra lights, exterior brightness and overlap | Distinguishing ENB fire and particle contributions, spell lights and shadows |
| Weather and wetness | Current and previous weather blending, rainfall, runoff, droplet normals, puddles, shadow-based shelter, layered water film and porosity | Duplicate ENB wetness, eaves and film reflections | Persistent moisture, absorption and drying curves, immersion and underwater effects |
| Image stability | Specular AA, runtime and baked normal variance, normal and metal coverage mips, material AA with upscaling, motion reprojection, neighborhood filtering and AO edge protection | Camera movement, extreme highlights, resolution changes and in-game DLSS tests | Temporal stability of reflections and glints |
| Settings and diagnostics | Chinese SKSE Menu Framework UI, INI, per-material settings and preview, debug views, NIF and DDS reloads, cache maintenance | Compatibility status, migration and cache statistics | Invalidation reasons, performance budgets and automated image regression |
| Build and tools | MO2 asset inspection, mask packing, material mip tools, shader interface checks and 96 Lighting techniques in three sets totaling 288 CSOs | Variant regression, package mappings and full rollback | Separate coverage and acceptance lists for new techniques |

Keep the existing BRDF, POM, GGX, dynamic probe, anti-shimmer, wetness, menu, lighting and reload paths. Before adding an implementation, explain which acceptance criterion the current path cannot meet. A technique name in a vendor shader alone does not establish that NativePBR handles it.

<a id="evidence"></a>
## ENB 0.505 evidence and scope

The original in-game report covered 47 main experiments, 547 sampled frames and 1,813,789 draws with pixel shaders (PS). Of 228 unique cached PS identifiers, 77 appeared and 151 did not. This ratio does not measure research progress. These experiments used a reduced isolated setup without the full modlist, DLSS or third-party lighting mods. Capture adds GPU synchronization, so capture frame rates cannot serve as benchmarks.

| Experiment | Observation | Application and limits |
| --- | --- | --- |
| E01 and cross-run history statistics | t103 and t105 can refer to the previous frame in early draws and the current frame in later draws. | 0.96. Resource associations do not establish per-pixel reads or cover all copies and clears. |
| E04, E05, E06 | Disabling indirect lighting, AO or Skylighting changes different parts of the pipeline. SkyBlur2 may remain. | 0.97. Evaluate AO, SSIL, skylighting and IBL separately. |
| E07–E09, G12 | Cloud, LOD and detailed shadow toggles produce different results. | 0.98. Capture write masks and identify the channels actually consumed. |
| F01–F03, G01 | GameSSR output, two filtering passes and compositor inputs can retain nonzero data at zero Amount. | 0.99. Distinguish submission, pixel validity and final intensity. |
| G08, G09, H01 | Game TAA, WaterTAA, post-dithering and underwater shaders follow separate paths. | 0.96 and 1.40. Separate material noise from preset and post-processing noise. |
| G10, G11 | Regular and rainy wetness use different preprocessing and compositing paths. | 0.99.3. A rain particle toggle does not prove a water film is active. |
| G04–G07, H02–H04 and light constants | Toggle comparisons cover particle lights, actual flame objects, skin specular and SSS. | 0.99.4 and 1.20. Spell types, light shapes and skin materials still need broader coverage. |
| I01 | Changing the CM marker on the same draw changes multiple outputs. | 0.99.1. Results cannot be generalized to every slot or material family. |
| J01 | Height changes and self-shadow controls affect multiple outputs. | 0.99.2. Reproduce verified variants before expanding. |

### Three common interpretation errors

- **Timing.** In E01, frame 306 draw 1368 used t103 and t105 from frame 305 and t104 from frame 306. Frame 1248 draw 1591 showed the same pattern. By draw 3334, t103 and t105 referred to outputs from draws 2906 and 2908 in the current frame. Reprojecting every high-numbered slot as previous-frame data would be incorrect.
- **Channels.** After draws 1085 and 1087 in E01 frame 305, the center RGBA values of RTV0 were `E0 FF FF FF` and `E0 EB FF FF`. R stayed at 224 while G changed from 255 to 235. LongShadowsBlur outputs multiple components, but blending and write masks determine which ones reach the target. Retain `t104.r` until evidence justifies changing it.
- **Compositing.** ENB can still apply indirect light, reflections, wetness or scattering later through DeferMix. Determine which surfaces will consume the data again. Avoid adding encoded SSIL RGB directly to the output.

## Work before 1.00

<a id="v095"></a>
### 0.95 · Memory and performance stability

1. Repeat the same route with NativePBR on and off. Compare stable windows on each return to the same location. Separate warm-up, fixed overhead, transient peaks and sustained growth.
2. Trace D3D11 textures, shader resource view references, scene caches, material reloads and probe lifetimes. Identify long-lived allocations and record creators, release sites and owners.
3. Add memory, cache hit and eviction statistics for materials, textures and probes. Inspect main-thread and render-thread costs and frame-time spikes. Set budgets from measurements.
4. Isolate MO2 USVFS handles, OAR preloading and SPS texture streaming. The roughly 1.90 GiB difference in the OAR experiment does not establish a fix for sustained growth. The earlier 437.49 MiB difference cannot be attributed directly to NativePBR either. Keep third-party features enabled by default.

**Acceptance.** Provide raw measurements, trends and attribution limits for repeated visits. Show before-and-after comparisons for issues traced to NativePBR. Preserve extra lights, exterior brightness and material appearance. Report incomplete return windows separately.

<a id="v096"></a>
### 0.96 · Frame timing and shimmer reduction

#### 0.96.1 History validity

- Reuse motion vectors, bounds checks, empty-history filtering, neighborhood outlier suppression and 7-bit transition confidence. Version 0.94 rejects history for the first 65 ms after a cut and completes recovery at about 385 ms.
- Identify the affected NativePBR draws. Distinguish current, previous and unknown t103 data. Check for accidental motion reprojection of current data. Avoid fixed draw numbers across scenes.
- In 0.94 the transition timer depends on the ambient view, and t105 tint lacks the same protection. Test AO off with IBL on, rapid teleports, save loads and first/third-person switches. Evaluate independent fades while preserving AO timing.
- Record frame number, last writing pass, dimensions, format, switches, scene generation, confidence and invalidation reason with low overhead. Check neutral fallback after resolution changes, viewport mismatches, resource recreation and missing inputs.

#### 0.96.2 Material and reflection stability

- Retain Specular AA with the example strength of 1.15. Check for double-counted baked and runtime normal variance. Test metal coverage mips, roughness filtering, glints and extreme highlights separately.
- Study filtering at different pixel footprints, distances and dynamic resolutions. Compare static detail, moving highlights and ghosting. Avoid raising roughness globally to hide grain.
- Isolate material effects, AO encoding dither, ENB post-dither, preset blue noise, ENB sharpening, upscaler sharpening, game TAA and dynamic reflections. Test DLSS separately with the full setup.

**Earlier comparison.** In an aligned 0.94 motion sequence, disabling only upscaler sharpening reduced frame-to-frame high-frequency differences by about 31.3% on gold trim and 40.5% on fabric. Framing and potential loss of detail limit the result. Do not derive defaults from it alone.

**Acceptance.** Compare fixed views, slow pans, fast turns, pullbacks, interiors, exteriors, perspective changes and save loads. Record aligned frame differences, static detail, ghosting and frame times. Repeat with empty history, AO disabled, recovery after a cut and steady state.

<a id="v097"></a>
### 0.97 · Indirect lighting and ambient occlusion

Reuse `aoLoss`, `ilCoverage`, `skyLoss`, `iblTint`, `ilOverlap` and exposure adaptation. Refer to the encoding and compositing analysis and E04–E06.

1. Separate material AO, vertex AO, SSAO, microshadows and specular occlusion. Identify which direct, diffuse, specular and extra fill components each affects.
2. Calibrate empirical weights against verified encoding and decoding. Test negative values, cleared pixels, bright outliers and indoor versus outdoor strengths. Estimate existing fill, limit overlap and retain ENB's later compositing.
3. IBL currently estimates a broad tint from four samples of the 32×32 SkyBlur2 image. Study directionality, sky and ground color differences, HDR outliers and weather transitions. Do not sample it as a cubemap.
4. Extend debug views 32 and 33 with AO sources, before-and-after fill differences, invalid history and abnormal brightness. Apply exposure adaptation only once.

**Acceptance.** Test white gear by day, black metal at night, dungeons, windows, eaves, snow and torch close-ups. Disable AO, SSIL, Skylighting and IBL independently. Check for residual compensation, crushed blacks, overexposure and lingering tint after teleportation.

<a id="v098"></a>
### 0.98 · Skylighting and layered shadows

Inspect the LongShadowsBlur disassembly and E01, E06–E09 and G12. Capture both passes' render target views, `RenderTargetWriteMask`, `BlendEnable`, blend factors and channels actually consumed.

- Test cloud and LOD shadows separately, together and both off. Disable Skylighting and Detailed Shadow individually. Compare multiple positions and full-image differences. Retain raw R/G/B/A.
- Once confirmed, tune sun visibility, diffuse skylight, environment specular, eaves, distant scenery and microshadows separately. Check whether final compositing already applies the same shadows.
- Sun shadows must not darken emission or unrelated point lights. Preserve plausible environment reflections in shade. The last writer's name alone cannot determine the correct t104 channel.

**Acceptance.** Test characters crossing under eaves, building shadow boundaries, moving clouds, distant terrain, lights and emissive objects. Record shadow sources and luminance differences. Check for dark outlines, flicker and duplicate darkening. Where changes lack evidence, deliver the findings and regression cases.

<a id="v099"></a>
### 0.99 · Hybrid SSR, dynamic cubemaps and GGX

Reuse static cubemaps, ENB dynamic cubemaps, NativePBR probes, local projection, GGX, dark-metal compensation and separate clear-coat and water-film reflections. Start with an optional experimental feature.

1. Use F01–F03 and G01 to establish game SSR and ENB Reflection behavior, indoor and outdoor Amount, generation and filtering order, depth consistency, edges, travel, history validity and responsibility for later compositing.
2. Confirm that the material draw can consume the final filtered result. Never use a current-frame texture before its producer runs. History requires reprojection, depth rejection and safe fallback.
3. Test misses, off-screen rays, occlusion, turns, roughness changes and probe failures separately. Transition smoothly between weights. Avoid unconditionally adding the static environment, SSR, dynamic probes and later ENB contributions.

| Material or scene | Preferred candidate source | Fallback |
| --- | --- | --- |
| Smooth metal and mirror-like gear | Verified nearby SSR | Dynamic cubemap or probe |
| Rough metal | GGX-filtered environment | Static environment |
| Off-screen or missed rays | Dynamic cubemap | Static cubemap |
| Local interior | Local probe with projection correction | Valid ENB environment |
| Clear coat and water film | Independent direction, roughness and valid source per layer | Filtered environment |
| ENB resources unavailable | NativePBR probe | Original material path |

**Acceptance.** Respect zero Amount. Fall back continuously during turns, at screen edges and on misses. Rough surfaces should not look like mirrors. Check for duplicate highlights on coat and film. Report visual differences and GPU costs separately.

<a id="v0991"></a>
### 0.99.1 · Automatic Complex Material compatibility

Reuse named materials, ORM/RMAOS, automatic effects, NIF metadata, mask checks and user overrides. First reproduce I01's special marker and differences across outputs.

- Apply this precedence order from highest to lowest — explicit user settings → standard NativePBR materials → verified ORM/RMAOS → verified ENB Complex Material (CM) → explicit legacy rules → vanilla fallback.
- Check the center marker and slot layout. Distinguish environment masks, metalness, height and opacity coverage. A filename or one grayscale value is insufficient to classify clothing as metal.
- Explain classification results and conflicts in diagnostics. Verify the special t2 family and separate t3 height family with actual meshes. Fall back safely for unverified combinations.

**Acceptance.** Cover existing PBR gear, positive and negative CM cases, ordinary fabric, legacy environment masks, alpha cutouts, filename conflicts and manual overrides. Record false positives, missed matches and fallback reasons. Verify that unrelated outputs remain unchanged.

<a id="v0992"></a>
### 0.99.2 · Advanced parallax and self-shadowing

`PbrHeightUV` adapts the step count to the viewing angle, with up to 10 iterations, hit interpolation and fading. The build scripts preserve original UVs for alpha coverage. Keep the Basic variants' safe behavior.

- Refine height scale, sampling tiers, grazing angles, UV boundaries and distance filtering. Check that base color, normal and mask offsets stay aligned.
- Start with directional self-shadowing based on J01. Then evaluate point lights, shadow hardness, maximum distance and quality toggles. Distinguish height alpha from opacity and check for similar occlusion in ENB.
- Evaluate separate height maps, CM height and untested families independently. In J01, repeating the original inputs gave zero difference. Changing only self-shadow controls mainly affected `o0`. Retain the same-draw comparison for regression tests.

**Acceptance.** Test engraved armor, leather, weapon engravings, masonry and carved wood at frontal and grazing angles, near and far, with moving lights. Check for opacity holes, edge jumps, duplicate shadows and changes to unrelated channels.

<a id="v0993"></a>
### 0.99.3 · ENB wetness integration

Reuse `Wetness`, `RainIntensity`, droplets, runoff, puddles, directional shelter approximation, porosity and layered water film. This milestone addresses overlap with ENB. Persistent drying belongs to 1.10.

- Use G10 and G11 to distinguish regular wetness, rain wetness and rain particles. Identify the active preprocessing and compositing paths. Account for interiors, exteriors and weather blending to avoid darkening base color, lowering roughness or adding reflections twice.
- Proposed modes include automatic coordination, NativePBR control, ENB control, per-material overrides and disabling NativePBR wetness. Specify which contributions each mode retains and respect existing settings.

**Acceptance.** Test clear weather turning to rain, heavy rain, shelter under eaves, entering an inn, returning outside and rain ending. Compare toggle combinations for double highlights, inappropriate indoor puddles and wetness incorrectly triggered by particles.

<a id="v0994"></a>
### 0.99.4 · Dynamic light integration

- Retest extra mesh lights, outdoor PBR brightness, Lamplighter version checks and material routing, point-light radius and emitter response. Reuse debug view 31.
- Compare G05, H02, H03 and H04 for particle lights, actual flame objects, both disabled and skin highlights. Check color, intensity, range, roughness and specular response. A scene without a detected flame light cannot establish that the feature is missing.
- Determine whether native point lights, ENB particles, ENB flames, third-party lights and NativePBR fill share a source. Suppress only verified duplicates. Test spell lights, light shapes and dynamic shadows separately.

**Acceptance.** Cover handheld torches, campfires, braziers, fireplaces, cave flames, fire/frost/shock spells and interiors with multiple lights. Toggle each source individually. Look for double lighting, loss of independent lights, skin color changes and sudden brightness jumps.

<a id="v0995"></a>
### 0.99.5 · Performance and stability

Compare 0.94, performance fixes alone, new features off, features enabled individually and combined features. Consolidate repeated texture samples and ENB state reads. Reduce unnecessary bindings and CPU/GPU synchronization. Measure probe updates, GGX prefiltering, distant POM, reflections and light self-shadowing separately.

| Proposed preset | Performance | Balanced | High | Ultra |
| --- | --- | --- | --- | --- |
| Core PBR and specular AA | On | On | On | On |
| Indirect lighting integration | Basic | Standard | Full | Full |
| GGX filtering | Low | Medium | High | High |
| SSR blending | Off | Optional | On | On |
| POM | Low | Medium | High | High |
| Self-shadowing | Off | Directional | Directional | Directional and local |
| Water film | Basic | Standard | Full | Full |
| Probe updates | Infrequent | Standard | Frequent | Custom |

**Acceptance.** These presets remain proposals until their experimental features pass testing. Choose defaults by comparing image quality and frame times in identical scenes. Disable expensive features independently to measure fallback costs. Check that integration preserves the gains from 0.95.

<a id="v0996"></a>
### 0.99.6 · Settings, diagnostics and compatibility

Keep the Chinese menu, INI, material previews and hot reload. Suggested sections include overview, basic and advanced materials, ENB lighting, shadows, reflections, dynamic lights, weather and wetness, quality and performance, material editing and developer diagnostics.

- Show runtime version, ENB detection, active mode and compatibility warnings. Distinguish requested settings from effective settings, missing resources and fallback reasons.
- Extend views 30–33 with material classification, shader variants, AO sources, indirect light contribution, resource age in frames, reflection sources, light counts, cache statistics and costs.
- Define defaults, ranges, inheritance and failure behavior for each new setting. Preserve older keys and overrides. Keep diagnostic overhead out of normal operation.

**Acceptance.** Test round-trip reading and writing of old INIs, startup without configuration, invalid values, reset, preview cancellation, independent feature toggles, missing menu framework and fallback with unknown ENB versions.

<a id="release"></a>
## 1.00 RC and 1.00 · Release acceptance

Deliver stable, configurable equipment PBR with a rollback path. ENB 0.505 is the primary validation environment. List unverified experiments separately and exclude them from official support.

### Scene and compatibility matrix

| Dimension | Minimum coverage |
| --- | --- |
| Cities and landscapes | Whiterun, Solitude, Riften, Windhelm, Markarth, forests, snowfields, mountains and rivers |
| Interiors and dungeons | Inns, homes, shops, palaces, ruins, caves and mines |
| Weather and time | Clear, overcast, heavy rain, fog, snow, early morning, noon, dusk, midnight and transitions |
| Characters and materials | First person, third person, NPCs, metal, leather, fabric, glass, emissive materials and alpha cutouts |
| Lights and transitions | Torches, braziers, magic, multiple lights, teleporting, building entrances and exits, saving, loading and reloading after death |
| Rendering environment | Vanilla fallback, ENB 0.505, selected features off, DLSS on and off, multiple resolutions |
| Modlist | Full modlist, Lamplighter, SPS and OAR, without requiring changes to the user's live third-party configuration |

### In-game test conditions and measurements

- Verify the Steam login session, MO2 path and profile, conflicting processes, game and SKSE versions, loaded DLLs and settings. Use a separate desktop, isolated game and MO2 copies, local saves and separate caches. Leave the user's keyboard and mouse alone.
- Limit each run to **30 minutes from launch to exit**, including shutdown and cleanup checks. Clean up only processes confirmed to belong to the run. Record short runs separately. Distinguish a natural exit, forced cleanup after a completion marker and a timeout.
- Fix the route, weather, view, equipment and repeatable actions. Record the game without the plugin, 0.94, the candidate with new features off, Balanced and High. Separate evidence capture from performance runs.
- Record average FPS, 1% lows, P95/P99 frame times, CPU/GPU times, private committed memory, VRAM, resource counts, transition peaks and shader creation failures. Identify unreliable or missing measurements. Set numerical thresholds after comparison.
- After exit, verify live settings, key game files, monitored saves, `overwrite` and shared caches. State coverage gaps. Store new artifacts separately with manifests, raw data, key screenshots and reproduction steps.

### Release checklist

- [ ] Resolve confirmed serious crashes, sustained resource leaks and visual regressions. Define the limits of remaining risks.
- [ ] Validate metal brightness, specular shimmer, history recovery, duplicate indirect light and shadow prevention, wetness and reflection fallback in target scenes.
- [ ] Test positive and negative samples for existing PBR, common CM, ordinary gear and alpha coverage. Fall back safely for unknown materials.
- [ ] Check interfaces, creation and package mappings for all three sets of 96 variants. List any new variants separately.
- [ ] Verify independent feature switches, migration of older settings and safe fallback for unknown ENB versions.
- [ ] Record full-modlist and DLSS comparisons. Exclude untested combinations from support claims.
- [ ] Provide source, the candidate package, Chinese instructions, the test report, version information and hashes. Roll back the DLL and matching shaders together while keeping the user's INI.
- [ ] Keep distribution separate from live deployment. Switch the live environment only at the user's explicit request.

<a id="future"></a>
## After 1.00 · Specialized features

| Version | Existing work and proposed additions | Acceptance criteria |
| --- | --- | --- |
| **1.10 Advanced weather and moisture** | Build on rainfall and porosity. Add persistent moisture, rain accumulation, drying, lighting and weather curves, shelter, local wetness and receding puddles. Study snow response. | Control metal droplets, darkened leather, fabric absorption, stone puddles, subtle wood reflections and wet soil separately. Prevent stale state across interiors and loads. |
| **1.20 Skin and eyes** | Extend approximate scattering, thin transmission and SSS experiments. Study skin models, oil, dual roughness, wet skin, cornea, iris, lips and nails. | Test UBE, 3BA, CBBE and UNP separately. Check face/body seams and independent skin specular and SSS toggles. Keep equipment settings off skin. |
| **1.30 Advanced equipment materials** | Calibrate anisotropy, coat, fuzz, glints and layer energy for brushed and polished metal, rust, lacquer, silk, velvet, leather, gems, enchanted gear and gold embroidery. | Check close detail, distant stability, highlight direction during rotation, energy per layer and emissive exposure. |
| **1.40 Immersion and underwater rendering** | Use H01 to study water level, partial immersion, film after leaving water, underwater reflection attenuation and absorption. Support Water and Underwater. | Test both sides of the waterline, shallow-to-deep transitions and drying. Check for duplicate water reflections and lingering effects. |
| **1.50 Intelligent material matching** | Combine NIF data, texture slots, shader flags, masks, normals, paths, a material database and overrides. Offer suggested materials, initial values, confidence, previews and batch corrections. | Preserve original rendering at low confidence. Prioritize overrides, measure false positives and misses, and make batch changes reversible. |
| **1.60 Dynamic performance management** | Use distance, screen coverage, GPU time and VRAM pressure to budget sampling, probes, reflections, parallax, lights and caches. | Demonstrate smoother frame times with gradual quality changes. Avoid repeated switching and resource churn. |
| **1.70 Multiple ENB versions** | Define resource locations, capability tables, format checks, preset support and ENB-free fallback per version. Never reuse 0.505 offsets blindly. | Verify each supported module independently in game. Avoid version-specific data reads on unknown versions. |

<a id="v2"></a>
## 2.00–2.50 · Beyond equipment

For each object type, record actual draws, shader variants, resource layouts and what NativePBR currently handles before reusing equipment paths. Each new type requires vanilla fallback and regression tests for unrelated materials.

| Version | Scope | Acceptance focus |
| --- | --- | --- |
| 2.00 | Buildings, walls, dungeons, furniture and static objects | Material routing, instance differences and preservation of equipment rendering |
| 2.10 | Terrain blending, ground roughness and terrain parallax | Layer seams, distance transitions and cost |
| 2.20 | Grass, leaf transmission and vegetation wetness | Wind motion, alpha cutouts, transmission and distant stability |
| 2.30 | Hair, fur, scales and dragons | Animated deformation, highlight direction and skin isolation |
| 2.40 | Ice, snow, glass, crystals and gems | Transparency ordering, reflection, transmission and environment integration |
| 2.50 | Cross-scene ambient light, reflections, materials and budgets | Scene transitions, consistency across object types and combined performance |

<a id="sources"></a>
## Source and related documentation

[H3 source](https://github.com/assafsadgmcgb/NativePBR/tree/v0.99-rc-history3) · [Build instructions](../README.en.md#build) · [Open issues and acceptance criteria](STATUS-0.96-0.99.en.md)

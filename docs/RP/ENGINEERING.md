# OrcaSlicer-RP · technical improvement report

[Release](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-preview-b6b31a52) · [Corresponding source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/rp-preview-b6b31a52) · [Measurements in CSV](measurements.csv) · [Reproduction](TESTING.md)

## Reading the results

The speed question depends on the operation. Reading a dense mesh, saving a multicolor project and slicing a supported figure stress different code. The charts below use **elapsed seconds** and **peak working set**. Lower is better. They describe earlier Windows measurements. The current package received targeted checks, without a fresh benchmark series.

**Compared versions.** Installed signed OrcaSlicer 2.5.3 and RP 6d2285c3 based on 2.6.0-dev. These are comparisons of products available on the test workstation. Upstream revisions also differ. A gain cannot all be attributed to the fork. The case study, engineering checks and timed trials use different project revisions.

![Stock and RP elapsed time by workload and physical cores](media/time.svg)

All paired columns read **stock → RP**.

> **Historical small-project result.** The PaintedControl row and charts compare stock 2.5.3 with RP `6d2285c3`. This was before RP bundled the vendor preset caches (`ba80acf8`) and began reusing validated preset indexes (`971d9b7d`). The current release, `b6b31a52`, has no matched stock timing for this workload.

| Workload | Cores | Elapsed s | Time saved | Peak working set MiB | WS saved | Peak private MiB | Mean cores |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| H2C10M import | 4 | 38.45 → 11.50 | +70.1% | 2850 → 1160 | +59.3% | 3243 → 1223 | 1.01 → 1.73 |
| Joker load + save | 16 | 50.64 → 10.36 | +79.5% | 3332 → 718 | +78.5% | 4703 → 765 | 1.16 → 4.48 |
| PaintedControl | 4 | 2.00 → 3.34 | -67.1% | 268 → 282 | -5.0% | 296 → 316 | 1.51 → 1.61 |
| Moonwalk | 4 | 86.00 → 75.50 | +12.2% | 2659 → 2813 | -5.8% | 3024 → 3220 | 3.16 → 3.48 |
| Moonwalk | 16 | 46.29 → 39.13 | +15.5% | 2839 → 2937 | -3.5% | 3208 → 3353 | 6.95 → 8.89 |
| Moonwalk | 32 | 43.57 → 39.50 | +9.4% | 2952 → 3089 | -4.6% | 3320 → 3502 | 9.92 → 13.45 |


![Peak memory by workload and physical cores](media/memory.svg)

Tested sequentially on Windows x64, with local NVMe inputs, temporary files and outputs. The tester pinned one logical processor per selected physical core, ran at below-normal priority and serialized the jobs under a shared lock. The four-core setting simulates a smaller CPU allocation on a workstation. It does not simulate the cache, memory or cooling of a typical laptop. No NAS wake time was counted.

In the comparison table, H2C10M measures import. Joker includes load and save. PaintedControl and Moonwalk include slicing to output. The first trial at 4 and 32 cores used stock first and 16 cores used RP first. Each cell represents one pair except PaintedControl, the median of three pairs. Windows file caching and notices can affect elapsed time. Small differences are weak evidence. The chart uses the recorded savings from unrounded measurements. Rows in the CSV also give peak private memory, CPU seconds and effective cores (CPU time divided by wall time). Working set measures resident pages. Private commit can include nonresident pages. Neither alone establishes a leak.

### OrcaSlicer-RP findings

- Moonwalk took 75.50 s on 4 cores, 39.13 s on 16 and 39.50 s on 32. Going from 4 to 16 yielded a 1.93× speedup. Doubling again was slightly slower. The installed stock program did not expose equivalent internal export-stage timings. Its four-core write tail was 10.22 s versus 8.54 s RP. This polling interval is not the whole export.
- **Before the cache improvements**, the four-core median for PaintedControl was 2.00 s in stock and 3.34 s in RP. In an earlier isolated GUI trial, an enabled window with project loading and notices took 14.91 s stock versus 26.16 s RP. Packaging the generated vendor caches brought that RP figure to 9.49 s in a later check. The first matched close took 4.41 s stock versus 4.20 s RP. These are observations from individual launches.
- A separate four-core test compared **two RP builds**, one run each. With indexed preset lookup on PaintedControl, reads fell from 126,906,010 to 29,336,071 bytes and elapsed time from 2.72 to 1.83 s. The 31,917 commands matched. Peak private commit rose from 312 to 314 MiB. Compare the times within each test. The 1.83 s observation and the 2.00 s stock median came from different tests.
- **Moonwalk used more memory** than stock in the earlier comparison. A later four-core RP check reduced peak private commit from 3,250 to 2,906 MiB (10.6%) and peak working set from 2,833 to 2,398 MiB. The 3,682,126 executable commands matched. Allocation tracing was active on the baseline. The elapsed change from 76.35 to 74.03 s is secondary evidence.

An earlier four-core Joker replay of 32 clicks and short strokes recorded 23.4 ms median and 42.0 ms p95 from press to first buffer swap. All 64 checked history steps restored the expected marks. Median Undo and Redo request times were 14.2 and 12.1 ms, excluding visual confirmation. These are RP-only results.

### Where the engineering work went

The painter retains mesh buffers and refreshes changed pages. Dense import overlaps block parsing and decompression, builds hulls from final centered data and prepares connectivity and normals in parallel. Mesh export formats and compresses ordered blocks. Segmentation restores paint once for sides and top and bottom, then limits projected work to the available memory. Seam searches skip distant edge groups. Tree overhang selection avoids elapsed-time cutoffs. The implementation retains Orca's own propagation and scheduling.

Independent G-code work includes reading and decoding ahead, finding known preheat insertion points and parallel conflict checks. Modal changes are applied in order. Review data and workers have bounded lifetimes, cancellation checks and instrumentation. The workload scheduler limits scratch-heavy work according to available memory. Late callbacks are gated at shutdown and open dialogs are protected during closure. The preset index validates vendor manifests and headers while retaining custom profiles, historical names and lookup priority.

### Differences a printer operator should know

The historical Moonwalk command stream and deposited path fingerprint repeated within each product across the three allocations, despite different metadata. Across products, both slices had 460 layers. Stock selected tools 1,037 times and RP 1,039. Slot 4 remained the only interface material. It used 1,160.461 versus 1,222.932 mm of filament for that role. Some support shifted between slots 2 and 3. Tool order and support geometry matter even when outer-wall totals are close. An exported exclusion setting also differed. The moved-tower Frankenstein completed on RP while the stock attempt failed. Comparing those durations as equivalent jobs would be misleading.

A Snapmaker U1 by-object sequence previously treated an absolute target as a relative lift. In the 136 mm test the old path reached 274.4 mm against a 270.05 mm ceiling. The corrected path peaked at 138 mm. Compact and full towers, grouped layers, sequential objects and lower ceilings were checked in generated output. Results depend on the supplied macro and declared limits. Unobserved firmware motion is outside this analysis. The Dobby lightning-infill correction confines sampling to the relevant island and handles ambiguous crossings on the original lattice.

## What changed in the application

### Regional Painting and the full-model path

Regional Painting began when users wanted to touch up fine features without decimating high-polygon parts. A selection limits eligible faces. It neither cuts out a second object nor rewrites mesh vertices. Camera visibility uses projection and depth. Manual selection makes the target explicit, including an opt-in through-selection. The camera and the model can change while work is pending, so a prior view must not authorize a new stroke.

The full painter benefits from shared work on drawing and restoring colors. Regional selection is an additional way to limit edits. Previous paint is indexed in the complete filament table, even when the selectable palette omits a soluble slot. The reservation is resolved from the project material binding, with cached lookup. Source, destination, number keys and neighbor-based gap fill are checked separately. No extra whole-mesh pass is required for the new palette rule.

**User observation.** The owner described painting the 1,064,812-triangle Moonwalk figure as exceptionally smooth with Regional Painting off. This is useful qualitative evidence. No matched stock Moonwalk frame-time or Undo latency series was collected. Earlier and latest packaged checks covered navigation and Undo. In the latest regional view, 375,887 faces were eligible. That count depends on the camera and is not a speedup ratio.

### Earlier painting measurements

The Windows Joker trial measured the upstream quiet run and RP 0.6.0. The table gives the medians recorded by the automation. It checked the held color against committed paint and verified that Undo restored the reference area. There were only **two upstream samples and ten RP samples**. The timing log does not identify an exact upstream revision. Treat this as early evidence of a specific delay, with no general speedup ratio implied.

| Action | Upstream (ms) | RP 0.6.0 (ms) |
| --- | ---: | ---: |
| Held capture including automation and readback | 9,036.39 | 197.66 |
| Release | 18,993.40 | 22.77 |
| Undo | 23,581.49 | 17.05 |

The held capture is an upper bound. On the instrumented RP path the application took 15.30 ms median from input to buffer swap. No equivalent upstream swap trace was available. Leaving the painter could still trigger substantial plate work.

In a second RP experiment the renderer kept the previous revision on screen while a selection moved. The first geometry preparation touched 785 pages. A translation refreshed 62 pages, including 49.88 ms preparing geometry and 15.08 ms submitting uploads. For the same path of 16 interpolated motions, reusing connected components reduced visible-only Smart Fill time from 21,900.79 to 682.90 ms. The Circle comparison increased from 377.01 to 386.35 ms. These are early RP development comparisons including the automation reply.

### Preview lifecycle

Repeated project replacement exposed a separate Windows resource leak. RC5 created hidden preset flyouts while measuring a nested list. The count of USER objects grew from 2,135 to 3,738 in 40 changes. Restricting child list creation to the root in [DropDown.cpp](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/slic3r/GUI/Widgets/DropDown.cpp) at `a670de26` left 2,160 after 80 changes in a follow-up. Real grouped preset selection was also exercised.

In an RC6 stress run, matched small-project cycles 2 and 80 showed live default heap rising from 274.18 to 298.00 MiB. It was already 297.63 MiB at cycle 72. Private commit rose from 837.44 to 1,026.80 MiB and dedicated graphics usage from 179.24 to 207.37 MiB. After four large Moonwalk and small-project pairs the last small project still held about 2,749 MiB private after 15 idle seconds. Heap retention explains some of this behavior. Driver pools and other private allocations remain only partially accounted for.

### Support Engineering and removability

The workspace separates three questions. Can a person extract a support? Can water reach the soluble region? Will a specific tool actually deposit material? Those checks rely on different data.

1. **Removal risk.** Current sliced support paths give markers, connected structure and contact roles. A cancellable analysis skips soluble paths when checking what remains after dissolution. Freely withdrawable and locally unconstrained components can be discarded early. For harder cases, the checker samples centerlines at 0.5 mm and evaluates 26 straight translations. It favors the fewest distinct obstructing cells that free a sampled direction. This is a bounded heuristic. Complex rotations, deformation and breakage can invalidate the estimate. Its temporary occupancy grid is capped at 64 MiB.
2. **Geometry.** Manual fills are separate sacrificial volumes. The project records cells, material identity and ownership. The generation path uses them for a fresh support calculation. It does not permanently change the finished model or ordinary modifiers. The brush grid has a pitch of 0.5 mm. A cell represents 0.125 mm³ of geometry. A single excessively large stroke above 524,288 cells is rejected together. Fine edge details, disconnected cells and features below line width need inspection in the slice.
3. **Water.** The older straight-exit check misclassified an open recess. On an earlier Moonwalk copy, 51 touching cells spanned parts of fills 149, 151 and 152. Current validation considers the connected volume after removal from the bed, treats soluble neighbors as dissolvable and follows turns through open space. Consistent wall sampling also addressed a sloped surface case near fill 157. A more permissive flood distinguishes a solid seal from unresolved boundary cells. Limits and ambiguous topology can yield uncertain results. The automatic blue-extension proposal was retired because it added material along paths already open to water. A true permanent seal needs a design change outside this diagnostic.
4. **Deposition.** The project default can appear in pre-slice grouping before it is used. Each fill has its own binding. Check the live map, generated volumes, tool order and final Preview. The amount printed depends on layer geometry, infill, line width, prime tower and flushing. A geometric volume estimate cannot predict the total by itself.

An earlier packaged H2C bridge check saved four regions, reopened them and resliced with custom routing. With slot 10 active the checker counted 93, 302, 619 and 2,320 positive-extrusion wall, surface or infill segments intersecting the respective Circle, Sphere, Triangle and Fill to surface regions. It excluded tower, travel and support lines. Segment counts are neither mass nor a bond-strength measurement. Placements differed slightly between slicers.

### Memory, scheduling and determinism

The common strategy is to prepare independent inputs in bounded batches and commit changes in a defined order. Geometry parsing, topology, seams, layer queries and groups of ordinary commands offer parallel work. The evolving nozzle state, fan and temperature history, ordered file writes and some support dependencies still require sequence. Additional workers compete for memory and coordination. A memory-bounded or serial fallback matters on smaller machines.

The late Preview allocation spike came from overlapping old and new contiguous movement arrays during growth. The new code estimates density from recent layers and combines likely growth steps only when enough memory is available. It retains normal growth otherwise. It does not reserve the maximum size for every object or discard Preview detail. On the focused check, ordered roles, executable commands, layer markers and configuration hashes matched the prior RP run.

## Verification scope

On separate Windows desktops the final applications opened a 1,064,812-triangle Moonwalk mesh with two 12-triangle modifiers. On this **165-fill test variant**, the palette skipped slot 4 in full and regional modes. Hotkey 4 left the valid brush unchanged. Remap skipped 4. The slot stayed available in the fill selector and Custom grouping. Save checks compared 264,199 painted triangle records, mesh indices, material types, interface assignment and the region binding. The direct helper test exercised 340,340 ordered remap cases per implementation. The final palette change received no new full timing campaign.

Joker's earlier four-product load/save check preserved both mesh payloads including color data, placement apart from generated identifiers, 16 filament entries and preset IDs. The archives themselves differed. Project round-trip coverage cannot certify the physical print or every setting. The G-code audit compared command order with and without the exact M73 opcode, modal deposition records, tool selections and nozzle comments. A different hash warrants interpretation. An equal hash cannot measure the finished surface.

## Source map for reviewers

Paths are relative to the [published source snapshot](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/rp-preview-b6b31a52). Short hashes in the changelog identify engineering revisions before publication. The public source snapshot omits private evaluation directories and has its own Git identity.

- [Model painting](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/slic3r/GUI/Gizmos/GLGizmoMmuSegmentation.cpp) · [Palette policy](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/slic3r/GUI/ModelPaintPalette.hpp) · [Painter](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/slic3r/GUI/Gizmos/GLGizmoPainterBase.cpp)
- [Workspace](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/slic3r/GUI/SupportEngineering.cpp) · [Removal analysis](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/libslic3r/Support/SupportRemoval.cpp) · [Suggestion criteria](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/libslic3r/Support/AutomaticSupport.hpp) · [Soluble brush](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/libslic3r/Support/SolubleBrush.hpp) · [Volumes](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/libslic3r/Support/SolubleFill.hpp)
- [Tree supports](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/libslic3r/Support/TreeSupport.cpp) · [3MF](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/libslic3r/Format/bbs_3mf.cpp) · [Output](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/libslic3r/GCode.cpp) · [Preview allocation](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/rp-preview-b6b31a52/src/libslic3r/GCode/PreviewCapacity.hpp)

**Qualification still needed.** Repeat matched trials on native four-core, limited-memory machines and non-Windows systems. Exercise extended preview sessions, cancellation, driver changes and multi-plate projects. Physically qualify nozzle clearance, tower travel, actual color placement, removal forces, water drainage, material mixing, timelapse moves and surface finish. Respect any printer or slicer rejection.

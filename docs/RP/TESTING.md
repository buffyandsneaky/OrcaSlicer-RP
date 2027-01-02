# Reproduction guide

[Download RP Testing files](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/RP-Testing-files.zip) · [Numerical results](measurements.csv) · [Read the analysis](ENGINEERING.md)

**ZIP SHA-256** · `47cb03b504b83539b8db7b45915393175ccb519c2e9d8e5ebdfe2e613cdcfe53`

The kit includes source, a license, per-file hashes and three new geometry examples. None contains printer instructions. Verify hashes after extraction. Optional recreation uses `python generate.py` in a **new, empty folder** containing the generator. Check actual triangle counts on import. Dense.stl has 1,048,576 triangles, Fluted.stl has 24,192 and Arch.stl has 44.

## A functional check

1. Import **Fluted.stl** into a fresh project with two model filaments and a third compatible soluble preset. Select a visibly different color for the second filament. Set **Soluble region filament** to that soluble slot.
2. Open **Color painting**. With Regional painting off, paint a stripe, rotate and inspect. Undo, redo and save a new project. Reopen and check the marks. Repeat with Automatic and Manual. Expect the reserved slot to be absent and its key to leave the active color alone. Set the selector to **Unassigned** and confirm it returns. Assign it again and check that existing colored triangles keep their IDs. Check both ends of Remap.
3. Import **Arch.stl** upright in a second project. Set a compatible printer and layer height. The gap is 24 mm wide by 14 mm tall. A profile can bridge the opening without automatic supports. Use manual **Fill to surface** at the underside for a deliberate test even in that case. Inspect a section. Use **Find water path**. An open arch should admit water after removal from the plate.
4. Save, reopen and compare region count and filament ID. Reslice only on a compatible setup. On a dual-nozzle printer check **Custom** before proceeding. Test cancellation at the dialog. An unused soluble slot can appear there without causing a purge. Inspect the slice by filament. Check positive extrusion inside the region and the surrounding supports, independent of the tower. Check the effects of **Clear all fills** and a single Undo.
5. Try **Dense.stl** on the same workstation. Do not simplify. Repeat the same stroke with a fixed orientation, zoom, tool and radius. Record when the stroke first appears and when Undo restores it. Regional painting and the diagnostics panel are RP features. Use comparable stock tools for comparisons.

## Controlled comparison

- Use the stock and RP versions in the [report](ENGINEERING.md) if available. Record exact executable hashes, OS, CPU, RAM, graphics, printer, nozzle and plate. Pin each process to one logical processor per selected physical core. Use 4, 16 and 32 cores only where the hardware supports it. Record affinity instead of guessing from thread counts.
- Stage project copies, profiles, temporary directories and output on the same local SSD. If using a NAS, list the share and read the file to wake it first. Compare SHA-256 before and after transfer. Time network wake and copy separately. Use disposable profiles. Match versions, active plate, object order, material IDs, filament maps, flush settings, tool-change scripts and tower coordinates.
- Run one job at a time. Stop builds and other benchmarks. Use below-normal priority on Windows. On a shared test host, agree on one lock. Alternate stock-first and RP-first where repeating a short case. Keep cold and warm trials separate.
- Define the endpoint before starting. For an import, stop when the requested import completes. For load and save, require a readable new file. For slicing, require exit success and valid fresh output. Measure launch to interactive window, first Preview frame and application exit separately. Do not count a failed slice as a fast result.
- Record elapsed time, user plus kernel CPU, peak working set and peak private commit. **Effective cores** = CPU seconds / elapsed seconds. **Time saved** = 100 × (stock time − RP time) / stock time. Use the same calculation on peak memory. A negative saving is a regression. Report repetitions and spread.
- Preserve raw file hashes. Compare G-code with comments removed, then compare again ignoring only the exact progress opcode M73. Compare ordered deposition by layer, start and end XYZ, extrusion, role, active tool, arcs and nozzle changes. Compare support and model paths separately. Inspect tower travel, timelapse position and printer limits even when deposition matches.

## Moonwalk case study

The owner reported smooth ordinary painting with Regional Painting disabled. The desktop project inspected for publication has 1,064,812 model triangles and two 12-triangle modifiers. It stores **153** fill records, a Default support base, three PLA slots and PVA as the interface in slot 4. It contains no embedded G-code. The owner reported sending the job to a printer. The transfer route and finished result are unconfirmed. The earlier timed case and the 154-, 157- and 165-fill diagnostic cases were separate revisions.

The original model, *The Moonwalk Legend – Iconic Dance Pose*, is credited to Pesfru. The historical bundle is excluded. Only use models you have permission to use and share.

The private historical set also included Joker, Charzard, Dobby, Frankenstein and H2C10M. Geometry substitutes demonstrate the method. They cannot reproduce the original times. No redistribution rights are inferred from an empty license field or the slicer's software license.

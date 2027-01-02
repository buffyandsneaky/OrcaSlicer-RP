# OrcaSlicer-RP

**Keep the detail. Paint precisely. Plan for support removal.**

You shouldn’t have to sacrifice model detail to keep your slicer responsive. A small edit to the edge of a hat should stay a small job, even on a million-triangle sculpt. OrcaSlicer-RP builds on [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer) to keep detailed models responsive through painting, slicing and support planning. Your original mesh stays intact.

| What changed | What you can do |
| --- | --- |
| [Regional Painting](#regional-painting) | Limit a brush stroke to the visible surface or a selection you control. Full-model painting benefits too. |
| [Support Engineering](#support-engineering) | Spot a branch that could get stuck and place dissolvable material or a temporary brace where it helps. |
| [Performance overhaul](#performance-overhaul) | Load dense meshes faster, reuse geometry and put more CPU cores to work where they help. |

## Downloads

[Experimental release b6b31a52](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-preview-b6b31a52) · [Installation and checksums](docs/RP/INSTALL.md) · [Release notes](docs/RP/RELEASE.md) · [FAQ](docs/RP/FAQ.md)

> [!IMPORTANT]
> **Printing on Bambu printers**  
> OrcaSlicer-RP is an independent build. Check available connection methods for your printer and firmware. If you also use BambuStudio-RP, its unofficial build lacks Bambu Lab’s official signing and authorization, so Bambu network printing may be unavailable. Save the editable project in RP. Use **Export plate sliced file** to create a **.gcode.3mf**. A compatible official Bambu Studio release may be able to send the existing plate if it opens in Preview. **Do not reslice in official Bambu Studio.** You could lose Support Engineering changes. Supported LAN Only setups or removable media may also work. [Check the requirements for your printer](docs/RP/INSTALL.md#printing-with-bambu-printers). Physical transfer and printing remain unverified.

| Download | Checks completed |
| --- | --- |
| [Windows x64 ZIP](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/OrcaSlicer-RP-v0.8.0-rc.7-b6b31a52-Win64.zip) | Packaged desktop checks covered painting, saving, reopening, slicing and Preview. |
| [Linux x86-64 AppImage](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/OrcaSlicer-RP-b6b31a52-Linux-x86_64.AppImage) | Imported a test model and exited on Ubuntu 24.04 under a virtual display. |
| [macOS Intel x86-64 ZIP](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/OrcaSlicer-RP-b6b31a52-macOS-x86_64.zip) | Imported a test model and exited on an Intel Mac runner using the enclosed executable. |

Linux and macOS still need interactive desktop testing. Finder launch and Gatekeeper acceptance remain unverified. This release has no native Apple silicon build. [Platform test details](docs/RP/INSTALL.md#platform-checks)

## Regional Painting

A small correction on a face or a cuff can touch only a few triangles in a model with over a million. Reprocessing the entire mesh for each edit used to interrupt the rhythm of painting. Regional Painting began as a way to work on that detail while preserving the sculpt.

In **Prepare → Color painting → Geometry selection**, choose how the brush reaches the model.

- **Automatic** follows your view. Zoom in on the cuff, then rotate the model to work on its other side. Wait for the visible-face count to update.
- **Manual selection** holds a region while you move the camera. Use a rectangle or the advanced selection tools to isolate a feature. Leave **Through selection** off to protect hidden faces.
- **Regional painting off** makes the whole model available. Shared improvements to drawing and restoring colors can substantially reduce delays in ordinary painting, too.

![OrcaSlicer-RP painting a red line across the shirt on Moonwalk with Automatic enabled. The palette skips slot 4.](docs/RP/media/paint-model.png)

*This view makes 375,887 of 1,064,812 triangles eligible for painting. The red stroke uses slot 6. Slot 4 stays reserved for soluble material, and the other numbers stay in place.*

**In everyday use**, the project owner described painting Moonwalk as exceptionally smooth even with Regional Painting **disabled**. The screenshot above shows Automatic for comparison. This account describes how the editor felt, without assigning a speedup to that session.

In an earlier Windows painting test, the median time to capture a held stroke fell from **9.04 s upstream to 0.20 s in RP 0.6.0**. That test included automation and screen capture, with only two upstream samples and ten RP samples. It measures a different task from the Moonwalk session.

[Try Automatic and Manual selection](docs/RP/GUIDE.md) · [See how painting was measured](docs/RP/ENGINEERING.md#earlier-painting-measurements)

## Support Engineering

Imagine finishing a three-day print and finding a tree support between the figure’s fingers. Its tip breaks free, but the fork below it is wider than the opening. Pulling harder could break a finger. Even a water-soluble interface can leave the rigid branch wedged in place.

**Support Engineering grew out of that difference between releasing a contact and getting the support out.** It lets you look for trouble while you can still change the print.

Slice the plate, then open **Prepare → Support Engineering**. **Support Removability Preview** helps you inspect the whole branch. **Auto suggest** considers the chosen support materials and estimates what can slide out after soluble layers dissolve. If the remaining branch has a clear way out, you may need no extra fill.

![OrcaSlicer-RP Support Engineering with the gap tool, four brushes, Auto suggest, Find water path and yellow soluble regions on Moonwalk.](docs/RP/media/support-workspace.png)

*The yellow patches are local soluble fills in a Moonwalk test project. The 165 fills shown are existing edits in that project. Your model may need only one patch, or none.*

Keep ordinary supports where they are easy to reach. Choose the support base, contact layers and local soluble filament independently. You can fill a tight gap with water-soluble PVA or paint a temporary brace beside a fragile tip, even where the analyzer made no suggestion. A brace can hold thin parts together while you remove nearby supports. Once the PVA dissolves, the fingers stand free again.

![OrcaSlicer-RP close-up of a yellow PVA band across the four white fingers of Moonwalk’s glove. The Sphere tool and PVA slot 4 are visible.](docs/RP/media/pva-brace.png)

*Temporary reinforcement on Moonwalk. The yellow band shows where we placed PVA with the Sphere brush on a separate copy. [See how to paint and check the brace](docs/RP/SUPPORT-ENGINEERING.md#brace-a-delicate-feature).*

**Find water path** checks whether water can reach the fill after the part leaves the plate. **Save and reslice** preserves your edits and regenerates conventional supports around the temporary geometry. Inspect the new **Preview → Filament** paths and total material use, including the tower and flushing. The original model and your modifiers stay intact.

[Open the illustrated Support Engineering guide](docs/RP/SUPPORT-ENGINEERING.md) · [Try the practice arch](docs/RP/SUPPORT-ENGINEERING.md#try-an-open-arch)

## Performance overhaul

The slicer reuses geometry calculations, limits temporary allocations and distributes independent work across available cores. Dense imports, painting, G-code processing and Preview benefit in different ways. The effect depends on the job.

![Paired Moonwalk slicing and export times, stock and RP in seconds. 4 cores 86.00 and 75.50, 16 cores 46.29 and 39.13, 32 cores 43.57 and 39.50.](docs/RP/media/moonwalk-comparison.svg)

Moonwalk finished **10.50 seconds sooner** at four cores. Peak working set rose by 3.5–5.8% across the three allocations.

On the **10-million-triangle import** with four cores, elapsed time fell from **38.45 to 11.50 seconds** and peak working set fell from **2,850 to 1,160 MiB**. Working set measures memory resident in RAM.

These are historical Windows measurements of OrcaSlicer 2.5.3 and RP `6d2285c3`. The upstream versions also differ. Each Moonwalk and dense import result comes from one paired run on the same NVMe workstation with one logical processor per selected physical core. The four-core setting limits CPU access on that machine. Results on a four-core PC may differ. The release above received focused checks without a new timing campaign.

**What about small projects?** In an earlier four-core test, the small PaintedControl job took **2.00 s in stock OrcaSlicer and 3.34 s in RP `6d2285c3`** (medians of three pairs). This was before RP improved preset caching and lookup. A later comparison of two RP builds took 2.72 s before the lookup change and 1.83 s afterward. There is no matched stock result for the current release on this job.

[All workloads and memory charts](docs/RP/ENGINEERING.md) · [Measurement CSV](docs/RP/measurements.csv) · [Reproduce the checks](docs/RP/TESTING.md)

## Models and credits

**[Download Moonwalk.3mf](https://raw.githubusercontent.com/buffyandsneaky/OrcaSlicer-RP/main/docs/RP/examples/Moonwalk.3mf)** · Pegged figure · 21.4 MiB · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/)

*The Moonwalk Legend – Iconic Dance Pose* is available as a two-plate H2C project with 131 saved soluble fills. This version differs from the earlier examples in the screenshots and performance charts. [Project settings, compatibility and checksum](docs/RP/TESTING.md#moonwalk-download)

The [Testing files](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/RP-Testing-files.zip) contain three original practice models, **Arch**, **Fluted** and **Dense**, with source, license and checksums. Download Moonwalk separately.

Thank you to the OrcaSlicer community, the OrcaSlicer maintainers and Bambu Lab, Prusa Research and the Slic3r contributors. This is an independently maintained experimental fork. Physical print quality, support removal and dissolution still need qualification.

[Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/rp-preview-b6b31a52) · [Changelog](docs/RP/CHANGELOG.md) · [Upstream review](docs/RP/UPSTREAM.md) · [Original project notes](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/138241f0cafbe9bd802e585e228d172ac234231c/UPSTREAM-README.md) · [GNU AGPL v3](https://github.com/buffyandsneaky/OrcaSlicer-RP/blob/138241f0cafbe9bd802e585e228d172ac234231c/LICENSE.txt)

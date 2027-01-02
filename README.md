# OrcaSlicer-RP

**Keep the mesh. Paint a detail. Make support easier to remove.**

An experimental fork of [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer) for people working on detailed multicolor prints. RP started with a frustrating problem. Painting one small feature on a dense model could make the entire editor feel slow.

[Download the preview](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-preview-b6b31a52) · [Install](docs/RP/INSTALL.md) · [Illustrated guide](docs/RP/GUIDE.md) · [FAQ](docs/RP/FAQ.md) · [Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/rp-preview-b6b31a52)

| What you want to do | Where to start |
| --- | --- |
| Paint one side of a dense object | **Color painting → Geometry selection → Regional painting**. Try Automatic, or select the faces yourself. The original mesh stays intact. |
| Get support out of a recess | **Prepare → Support Engineering**. Inspect a slice, add soluble material only where useful, check access and reslice. |
| Spend less time waiting for large jobs | Read the [measured comparisons](docs/RP/ENGINEERING.md) for import, save, slicing, memory and CPU scaling. Small jobs can behave differently. |

### A real painting session

The project owner reported that ordinary painting on **Moonwalk, 1,064,812 triangles**, felt exceptionally smooth even with Regional Painting disabled. That is a user observation. It is separate from the timed file and slicing tests.

![Example soluble brush cross sections](docs/RP/media/brushes.svg)

**Release b6b31a52** · **Available downloads** · Windows x64 · Linux x86-64 · macOS Intel x86-64. See [native build status](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/workflows/rp-desktop.yml). Only files in the [release assets](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-preview-b6b31a52) are available. The Windows tag identifies the original Windows source. Keep your original projects. Check the printer, plate, toolpaths and filament assignments in Preview. Physical printing, dissolution and finished surface quality remain to be qualified.

> [!IMPORTANT]
> **Printing on Bambu printers**  
> BambuStudio-RP is an independent, unofficial build. It lacks Bambu Lab’s official signing and authorization. Direct network printing may be unavailable. Keep your editable RP project and use **Export plate sliced file** to create a **.gcode.3mf**. Open that sliced file in compatible official Bambu Studio and send the existing plate only if it opens in Preview and allows printing. **Do not reslice in official Bambu Studio.** Reslicing can lose Support Engineering changes. Alternatively, use supported LAN Only printing with the required model and firmware settings, or print the sliced file from supported removable media. No route has completed physical qualification here. [Formats, requirements and limits](docs/RP/INSTALL.md#printing-with-bambu-printers).

### Explore the work

[Release notes](docs/RP/RELEASE.md) · [Changelog](docs/RP/CHANGELOG.md) · [Reproduce the checks](docs/RP/TESTING.md) · [Testing files](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/RP-Testing-files.zip) · [Upstream review summary](docs/RP/UPSTREAM.md)

Built on the work of the OrcaSlicer community, Bambu Lab, Prusa Research and the Slic3r contributors. This fork is independently maintained. [Upstream project notes](UPSTREAM-README.md) · [GNU AGPL v3](LICENSE.txt)

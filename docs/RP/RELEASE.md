# OrcaSlicer-RP b6b31a52 · experimental desktop preview

[Download and checksums](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-preview-b6b31a52) · [Installation](INSTALL.md) · [Guide](GUIDE.md) · [Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/rp-preview-b6b31a52)

**Available downloads** · Windows x64 · Linux x86-64 · macOS Intel x86-64. See [native build status](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/workflows/rp-desktop.yml). Only files in the [release assets](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-preview-b6b31a52) are available. The Windows tag identifies the original Windows source.

### What to try first

- **Painting.** Use full-model painting or restrict edits to the visible surface or a hand-selected region. Existing paint keeps its color IDs. A filament assigned to soluble regions stays out of new model paint, number shortcuts and remap.
- **Support Engineering.** Inspect estimated removal risks, try a small suggestion or add a local fill by hand. Circle, Sphere, Triangle and Fill to surface also work without a suggestion. Check access, save, reslice and inspect deposition. A temporary brace supplies no permanent strength.
- **Large projects.** Dense import and the Joker load/save test were substantially faster in historical matched trials. See the [charts and qualifications](ENGINEERING.md) for actual builds, memory use and exceptions. Higher core counts do not guarantee proportionate gains.

### Before printing

The historical slowdown on the small PaintedControl job predates improvements to preset caching and lookup. A later RP-only test showed a shorter time. A [matched comparison with stock](ENGINEERING.md#reading-the-results) remains open for this release. Earlier Moonwalk runs used more memory than stock. U1 tool-change checks cover generated commands only. Back up original projects. New support volumes, grouping choices and corrected planner behavior can change G-code and estimated material use. Respect all reach, collision, compatibility and water warnings. Check the actual sliced plate before sharing or using it. A failed explicit CLI export may leave a previous successful file in place. Never print a diagnostic .unvalidated file.

> [!IMPORTANT]
> **Printing on Bambu printers**  
> BambuStudio-RP is an independent, unofficial build. It lacks Bambu Lab’s official signing and authorization. Direct network printing may be unavailable. Keep your editable RP project and use **Export plate sliced file** to create a **.gcode.3mf**. Open that sliced file in compatible official Bambu Studio and send the existing plate only if it opens in Preview and allows printing. **Do not reslice in official Bambu Studio.** Reslicing can lose Support Engineering changes. Alternatively, use supported LAN Only printing with the required model and firmware settings, or print the sliced file from supported removable media. No route has completed physical qualification here. [Formats, requirements and limits](INSTALL.md#printing-with-bambu-printers).

[Testing files](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/RP-Testing-files.zip) · [Change history](CHANGELOG.md) · [Reproduce the checks](TESTING.md)

Thanks to OrcaSlicer maintainers and the wider Slic3r family. This is an independent evaluation release. No endorsement or completed physical print qualification is implied.

## Platform checks

**Windows x64** · The packaged executables and resources match the local desktop-tested application. Use the install instructions for the launchers.

**Linux x86-64** · [Download](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/OrcaSlicer-RP-b6b31a52-Linux-x86_64.AppImage) · [Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/b53c3e1992b970a0d03464cdb655d390d3f38e61) · [Build log](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/runs/53239813202)  
The [Ubuntu 24.04 import check](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/runs/53258638752) verified the AppImage and public kit hashes, imported Arch.stl with 44 facets and 5,616 mm³ volume and exited successfully under a virtual display. Native desktop graphics and printer operation are unverified. The same AppImage also passed the import check under Windows Subsystem for Linux.

**macOS Intel x86-64** · [Download](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/OrcaSlicer-RP-b6b31a52-macOS-x86_64.zip) · [Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/97228707be5a96d29575b8396710d67604f370ae) · [Build log](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/runs/53253356488)  
The [clean Intel Mac runner](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/runs/53262363676) verified the ZIP, extracted it, checked the ad hoc signature, imported the 44-facet arch and exited successfully. This check ran the enclosed executable directly. Interactive editing, Finder launch, Gatekeeper acceptance after a browser download and Apple silicon operation are unverified.

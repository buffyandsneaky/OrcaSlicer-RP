# Install OrcaSlicer-RP and transfer a sliced plate

[Release b6b31a52](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-preview-b6b31a52) · [Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/rp-preview-b6b31a52) · [Illustrated first project](GUIDE.md)

> [!IMPORTANT]
> **Printing on Bambu printers**  
> BambuStudio-RP is an independent, unofficial build. It lacks Bambu Lab’s official signing and authorization. Direct network printing may be unavailable. Keep your editable RP project and use **Export plate sliced file** to create a **.gcode.3mf**. Open that sliced file in compatible official Bambu Studio and send the existing plate only if it opens in Preview and allows printing. **Do not reslice in official Bambu Studio.** Reslicing can lose Support Engineering changes. Alternatively, use supported LAN Only printing with the required model and firmware settings, or print the sliced file from supported removable media. No route has completed physical qualification here. [Formats, requirements and limits](INSTALL.md#printing-with-bambu-printers).

## Choose the right download

**Available downloads** · Windows x64 · Linux x86-64 · macOS Intel x86-64. See [native build status](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/workflows/rp-desktop.yml). Only files in the [release assets](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-preview-b6b31a52) are available. The Windows tag identifies the original Windows source.

Download the file for your system from **Assets**. GitHub's automatic source archives contain source code. Keep your existing installation and back up your profiles and original projects before testing. Compare the downloaded file's SHA-256 with its checksum on the release. A checksum checks file identity. It does not identify a trusted publisher.

| System | Check a downloaded file |
| --- | --- |
| Windows PowerShell | `Get-FileHash -Algorithm SHA256 "FILE"` |
| Linux | `sha256sum "FILE"` |
| macOS | `shasum -a 256 "FILE"` |

Substitute the downloaded path for FILE.

### Windows x64

Extract the entire ZIP into a new writable folder. Run `Start Regional Painting.cmd`. It starts `orca-slicer.exe` with a separate data folder next to the executable. Keep the DLLs and resources together. Check the build identifier in the release folder. The About window can show the upstream version. Check the active printer, nozzle diameter, bed and filament presets before opening your own project.

### Linux x86-64

For a published AppImage, use a compatible 64-bit Linux desktop with working graphics and AppImage support. Make the downloaded file executable with `chmod +x ./FILE.AppImage` and run `./FILE.AppImage` as your normal user. If FUSE is unavailable, use your distribution's documented AppImage setup. A build on Ubuntu 24.04 does not establish compatibility with all distributions.

### macOS

For a published macOS ZIP, expand it in Finder, keep the application bundle intact and choose a location that will not replace your official installation. Choose the ZIP matching your processor. **x86_64** identifies an Intel build. **arm64** identifies an Apple silicon build. Check availability above. The absence of a matching asset means a native download is unavailable for that processor. An ad hoc signature does not confer Apple Developer ID, notarization or Bambu authorization. Gatekeeper may refuse to open the application. Respect local security policy. If blocked, use a reviewed source build or a trusted distribution. Do not disable system protections.

## Printing with Bambu printers

**Keep two different files.** Save the editable **project .3mf** in RP. Finish **Save and reslice**, confirm that Preview belongs to the current plate and review each relevant layer in Filament view. Then use **File → Export → Export plate sliced file** or the corresponding print dropdown item. The resulting **.gcode.3mf** packages the already generated instructions and plate metadata. The extension is significant. Renaming an editable project does not turn it into a sliced job.

### 1. Send the existing slice through official Bambu Studio

Open the exported **.gcode.3mf** in a compatible, approved release of official Bambu Studio. Confirm it opens as a sliced plate in Preview. Check the printer model, bed, nozzle sizes, tool and AMS mapping, layer count, PVA regions and tower location. Use **Print plate** only when the app can send those existing paths through an authorized connection. If it offers only **Slice plate**, converts to an editable project or reports an incompatibility, stop. Return to RP to correct and export the file. **Never reslice the RP project in official Bambu Studio.**

### 2. Transfer over the local network

Where the printer and firmware support it, enable LAN Only on the printer and connect from a trusted local network using the printer's supported pairing or access-code procedure. A compatible networking component and authorization may still be required. Some firmware exposes a separate developer option for third-party LAN control. Consult the specific manual before deciding whether to use it. It changes network exposure and support coverage. Keep credentials private. LAN Only by itself does not guarantee RP can send a job. Use the current validated slice or import the sliced package in a supported sender. If unavailable, use an authorized route or removable media.

### 3. Use removable media

Use the media and filesystem specified for your printer. Some models use microSD, others USB flash storage. Copy the **.gcode.3mf** for the correct plate where the firmware expects sliced files, safely eject, then check the file, material mapping and printer options on the printer itself. If that format is unsupported, consult the printer's documentation. Plain **.gcode** is a raw command stream. It may omit previews, AMS metadata or plate information required by the printer. Use raw G-code only when that exact printer and transfer method explicitly support it. Do not use a diagnostic .unvalidated file.

**Verification boundary.** The evidence covers desktop project saves, slicing, exported paths and validation. The owner reported sending a Moonwalk job to a printer. The transfer route and completed print have not been independently confirmed. No cloud, LAN, official-app relay, SD or USB print is certified by these tests.

[Bambu Lab on authorization and LAN mode](https://blog.bambulab.com/updates-and-third-party-integration-with-bambu-connect/) · [H2D manual, network and USB example](https://csm.bblcdn.com/hub/4668d0ca43994ff3bff4b37f1a65c2e7.pdf#page=100) · [Bambu Studio export implementation](https://github.com/bambulab/BambuStudio/blob/9d78c04efd9d0bb9354c1b7ee547a291c5d9f50e/src/slic3r/GUI/MainFrame.cpp)

For non-Bambu printers use the format, transfer path and validation supported by that printer and your selected profile.

## Platform checks

**Windows x64** · The packaged executables and resources match the local desktop-tested application. Use the install instructions for the launchers.

**Linux x86-64** · [Download](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/OrcaSlicer-RP-b6b31a52-Linux-x86_64.AppImage) · [Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/b53c3e1992b970a0d03464cdb655d390d3f38e61) · [Build log](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/runs/53239813202)  
The [Ubuntu 24.04 import check](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/runs/53258638752) verified the AppImage and public kit hashes, imported Arch.stl with 44 facets and 5,616 mm³ volume and exited successfully under a virtual display. Native desktop graphics and printer operation are unverified. The same AppImage also passed the import check under Windows Subsystem for Linux.

**macOS Intel x86-64** · [Download](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/OrcaSlicer-RP-b6b31a52-macOS-x86_64.zip) · [Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/97228707be5a96d29575b8396710d67604f370ae) · [Build log](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/runs/53253356488)  
The [clean Intel Mac runner](https://github.com/buffyandsneaky/OrcaSlicer-RP/actions/runs/53262363676) verified the ZIP, extracted it, checked the ad hoc signature, imported the 44-facet arch and exited successfully. This check ran the enclosed executable directly. Interactive editing, Finder launch, Gatekeeper acceptance after a browser download and Apple silicon operation are unverified.

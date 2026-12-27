# OrcaSlicer RP · Regional Painting and Support Engineering

**Paint fine details on dense models. Plan how you’ll get the supports out before you print.**

I’m developing two related tools in this independent [OrcaSlicer](https://github.com/OrcaSlicer/OrcaSlicer) fork. A tiny brush stroke can leave you waiting for the slicer to catch up. And a support that looks fine on screen can be nearly impossible to remove without damaging the print.

| What you want to do | Where to start |
| --- | --- |
| Paint a close-up or protect a finished area while you work | **Prepare → Color Painting → Regional painting** |
| Inspect supports, flag difficult contacts or add a local soluble fill | **Slice plate → Preview → Support Engineering** |

**[Download RP v0.8.0-rc.3 for Windows x64](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-v0.8.0-rc.3/OrcaSlicer-RP-v0.8.0-rc.3-Win64.zip)** · [Release notes and checksum](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-v0.8.0-rc.3) · [Matching source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/preview/unified-rp-0.8.0-rc.3)

RP v0.8.0-rc.3 includes both tools and uses standard OrcaSlicer printer connections by default. The [earlier v0.7.5 preview](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/tag/rp-v0.7.5-preview) includes Regional Painting only.

## Regional Painting

### Why I started this project

I was painting a bust with **3,214,162 triangles and 16 filaments**. I’d zoom in, paint a tiny spot, release the mouse, then move to the next spot. Sometimes OrcaSlicer appeared to freeze. Even undoing a single mark could leave me waiting.

In one close-up, just **57,570 faces** were visible. That’s **1.79% of the model**.

> If I’m painting only what I can see, why should a tiny brush stroke have to wait for work on the entire model? And where the work is independent, why can’t several CPU cores share it?

I wanted to keep every triangle. Simplifying the mesh would mean losing the very detail I was trying to paint.

### How it works

- **Automatic** follows the visible surfaces in the 3D viewport. Zoom, pan, rotate or resize the window and the editable area follows. It stays steady during each stroke. You can start painting without drawing a rectangle.
- **Manual** keeps your chosen faces selected as you turn the model. Lock, dim or hide the rest to protect nearby details. For example, select a strand of hair once and paint it from several angles.

Your brush determines the shape of the mark. The region determines where the brush can make changes. The full model still goes to the slicer.

OrcaSlicer already used multiple CPU cores for some operations. The delays I investigated could happen after the brush found its target, while saving paint data, updating the display or recording undo history. RP reuses unchanged data, updates affected geometry and shares independent visibility checks across CPU cores. Strokes commit in order, each with its own undo step.

## Support Engineering

### Why I wanted to build it

A model can print perfectly and still leave you with a problem. **How do you get the supports out without breaking the part you just printed?**

On detailed, organic models, a PLA support can grow into a deep recess, branch out behind a narrow opening or wrap around a delicate feature. A PETG interface can help the support separate from the model. But even if that contact releases cleanly, the support itself may still be trapped inside. There may be no room to get a tool in, break the branches apart or pull them back through the opening.

I wanted to see those trouble spots **before I committed to the print**. I also wanted to keep using conventional supports wherever they work well and have another option for the few places where they don’t.

That’s why I added local soluble fills. If the whole support would be trapped, making just the contact layer soluble can still leave a piece of PLA stuck inside. I wanted to be able to fill that difficult space with a soluble material such as PVA, while leaving the surrounding model, color painting and support settings intact.

That raises one more question. **If I can’t get a tool in there, can water get in and the dissolved material get back out?** That’s why checking access to the cavity is part of the design.

### Inspect the supports

Open **Support Engineering** after slicing. The workspace examines the generated support paths and flags thin contacts, tight clearances and groups with no obvious straight path out. You can focus on a suggestion, step through layers or cut a temporary section through the model to see inside.

Hide conventional and soluble supports independently, or isolate the main structure, connecting layers and contact interface. These visibility controls leave the print unchanged.

### Choose a local correction

- **Change where supports grow.** Paint an enforcer or blocker on the model, then reslice to see how the slicer routes the supports.
- **Use soluble material in a difficult gap.** Keep conventional supports elsewhere. Choose **Add PVA / Soluble Fill**, select a compatible filament and click inside the opening. Extend the fill with more clicks or hold **Shift** and drag to trim it.
- **Check the result.** Choose **Keep fill**, then **Build fills and reslice**. In **Preview → Filament**, inspect the actual paths layer by layer. The removable fill has its own walls and infill. Your support body and interface settings stay in place.

In one Windows test, the exported G-code contained soluble fill on **63 layers** using filament 5, while the support interface stayed on filament 4. That’s the practical benefit of local control. You can change what goes into one cavity without changing every support contact on the plate.

### What still needs your judgment

The removal check tests six straight directions. A support might come out with a twist, and a clear path might still be too narrow for your tools. The water-access check looks for a straight route to the outside. It can miss curved passages and cannot confirm that a cavity will drain completely. Inspect material compatibility, nozzle assignments, clearance and drainage before printing. Physical removal and dissolution remain unverified.

## Getting started with RP v0.8.0-rc.3

Extract the whole ZIP into a **new writable folder** and run **Start Regional Painting.cmd**. The same application includes Support Engineering. The portable profile lives in the adjacent `data_dir` folder. Try a copy of your project first.

Select your printer and configure its supported host in the portable profile. Test the connection before sending a job. You can also export G-code locally. Vendor account and firmware requirements still apply.

The Windows x64 build passed **253 native tests**. Automated desktop tests verified OctoPrint uploads and error handling with a simulator, plus connection checks with simulated Moonraker and PrusaLink hosts. Physical printers and vendor cloud accounts remain untested.

The Windows title bar identifies **RP v0.8.0-rc.3** and build `492e8851`. The [public source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/preview/unified-rp-0.8.0-rc.3) contains the same application code, resources and tests. Its Git identifier differs because the fork maintains its own documentation and workflows. [Build instructions](https://www.orcaslicer.com/wiki/how_to_build)

The first stroke after a camera change can still take longer while visibility updates. Linux and macOS verification of the combined build remains open.

The links and downloads under **Original OrcaSlicer project** belong to upstream OrcaSlicer.

Development, testing and documentation were AI-assisted. OrcaSlicer’s AGPL-3.0 license, copyright notices and third-party acknowledgments are preserved.

---

## Original OrcaSlicer project

<div align="center">

<picture>
  <img alt="OrcaSlicer logo" src="resources/images/OrcaSlicer.png" width="15%" height="15%">
</picture>

<a href="https://trendshift.io/repositories/15552" target="_blank"><img src="https://trendshift.io/api/badge/repositories/15552" alt="OrcaSlicer%2FOrcaSlicer | Trendshift" style="width: 250px; height: 55px;" width="250" height="55"/></a>

[![GitHub Repo stars](https://img.shields.io/github/stars/OrcaSlicer/OrcaSlicer)](https://github.com/OrcaSlicer/OrcaSlicer/stargazers) [![Build all](https://img.shields.io/github/actions/workflow/status/OrcaSlicer/OrcaSlicer/main_build_status.yml?label=Build%20all)](https://github.com/OrcaSlicer/OrcaSlicer/actions/workflows/build_all.yml)

OrcaSlicer: an open source Next-Gen Slicing Software for Precision 3D Prints.  
Optimize your prints with ultra-fast slicing, intelligent support generation, and seamless printer compatibility—engineered for perfection.

# Official links and community

#### Official Website:

<a href="https://www.orcaslicer.com/" style="font-size:2em;">OrcaSlicer.com</a>

#### Github Repository:

<a href="https://github.com/OrcaSlicer/OrcaSlicer"><img src="https://img.shields.io/badge/OrcaSlicer-181717?style=flat&logo=github&logoColor=white" width="200" alt="GitHub Logo"/> </a>

#### Follow us:

<a href="https://twitter.com/real_OrcaSlicer"><img src="https://img.shields.io/badge/real__OrcaSlicer-000000?style=flat&logo=x&logoColor=white" width="200" alt="X Logo"/> </a>  
<a href="https://www.youtube.com/@OfficialOrcaSlicer"><img src="https://img.shields.io/badge/OfficialOrcaSlicer-FF0000?style=flat&logo=youtube&logoColor=white" width="200" alt="YouTube Logo"/> </a>

#### Join our Discord community:

<a href="https://discord.gg/P4VE9UY9gJ"><img src="https://img.shields.io/badge/-Discord-5865F2?style=flat&logo=discord&logoColor=fff" width="200" alt="discord logo"/> </a>

<table border="2" style="border-color: #ffa500; background-color:rgb(232, 220, 180); color: #856404;">
<tr>
<td>
<strong>⚠️ CAUTION:</strong><br>
Several clickbait and malicious websites, such as <b>orca-slicer[.]com</b> and <b>orcaslicer[.]net</b>, are pretending to be the official OrcaSlicer site. These sites may redirect you to dangerous downloads or contain misleading information.<br>
<b>Our only official website is <a href="https://www.orcaslicer.com/">www.orcaslicer.com</a>.</b><br><br>
If you come across any of these in search results, please <b>report them</b> as unsafe or phishing to help keep the community secure with:<br>
 - <a href="https://safebrowsing.google.com/safebrowsing/report_phish/">Google Safe Browsing</a><br>
 - <a href="https://www.microsoft.com/en-us/wdsi/support/report-unsafe-site">Microsoft Security Intelligence</a><br>
 - <a href="https://ipthreat.net/tools/reportphishing">IPThreat</a>
</td>
</tr>
</table>

</div>

# Main features

- **[Advanced Calibration Tools](https://www.orcaslicer.com/wiki/calibration_guide)**  
  Comprehensive suite: temperature towers, flow rate, retraction & more for optimal performance.
- **[Precise Wall](https://www.orcaslicer.com/wiki/quality_settings_precision#precise-wall) and [Seam Control](https://www.orcaslicer.com/wiki/quality_settings_seam)**  
  Adjust outer wall spacing and apply scarf seams to enhance print accuracy.
- **[Sandwich Mode](https://www.orcaslicer.com/wiki/quality_settings_wall_and_surfaces#innerouterinner) and [Polyholes](https://www.orcaslicer.com/wiki/quality_settings_precision#polyholes) Support**  
  Use varied infill [patterns](https://www.orcaslicer.com/wiki/strength_settings_patterns) and accurate hole shapes for improved clarity.
- **[Overhang](https://www.orcaslicer.com/wiki/quality_settings_overhangs) and [Support Optimization](https://www.orcaslicer.com/wiki#support-settings)**  
  Modify geometry for printable overhangs with precise support placement.
- **[Granular Controls and Customization](https://www.orcaslicer.com/wiki#process-settings)**  
  Fine-tune print speed, layer height, pressure, and temperature with precision.
- **Network Printer Support**  
  Seamless integration with Klipper, PrusaLink, and OctoPrint for remote control.
- **[Mouse Ear Brims](https://www.orcaslicer.com/wiki/others_settings_brim) & [Adaptive Bed Mesh](https://www.orcaslicer.com/wiki/printer_basic_information_adaptive_bed_mesh)**  
  Automatic brims and adaptive mesh calibration ensure consistent adhesion.
- **User-Friendly Interface**  
  Intuitive drag-and-drop design with pre-made profiles for popular printers.
- **[Open-Source](https://github.com/OrcaSlicer/OrcaSlicer) & [Community Driven](https://discord.gg/P4VE9UY9gJ)**  
  Regular updates fueled by continuous community contributions.
- **Wide Printer Compatibility**  
  Supports a broad range of printers: Bambu Lab, Prusa, Creality, Voron, and more.
- **[Belt Printer Support](https://www.orcaslicer.com/wiki/belt_printing)**  
  Slice for belt / conveyor (infinite-Z) printers, with belt-aware supports and a tilted-bed preview. Contributed by [Joseph Robertson (@HarrierPigeon)](https://github.com/HarrierPigeon).
- **[IDEX/IQEX Parallel Printing Support](https://www.orcaslicer.com/wiki/idex_iqex_parallel_printing)**  
  Print copies or mirror images of a part on every carriage of an IDEX or IQEX printer at once, with the mode chosen per plate and nozzle clearance zones shown on the bed. Contributed by [Clifford (@cgarwood82)](https://github.com/cgarwood82).
- Additional features can be found in the [change notes](https://github.com/OrcaSlicer/OrcaSlicer/releases/).

# Wiki

The [wiki](https://www.orcaslicer.com/wiki) aims to provide a detailed explanation of the slicer settings, including how to maximize their use and how to calibrate and set up your printer.

- **[Access the wiki here](https://www.orcaslicer.com/wiki)**
- **[Contribute to the wiki](https://www.orcaslicer.com/wiki/how_to_wiki)**

# Download

## Stable Release

📥 **[Download the Latest Stable Release](https://github.com/OrcaSlicer/OrcaSlicer/releases/latest)**  
Visit our GitHub Releases page for the latest stable version of OrcaSlicer, recommended for most users.  
Windows and macOS release and nightly builds are code signed.

## Nightly Builds

🌙 **[Download the Latest Nightly Build](https://github.com/OrcaSlicer/OrcaSlicer/releases/tag/nightly-builds)**  
Explore the latest developments in OrcaSlicer with our nightly builds. Feedback on these versions is highly appreciated.

# How to install

## Windows

Download the **Windows Installer exe** for your preferred version from the [releases page](https://github.com/OrcaSlicer/OrcaSlicer/releases). Both `x64` and `arm64` installers are published — pick the one matching your CPU.

- *For convenience there is also a portable build available.*
    <details>
    <summary>Troubleshooting</summary>

  - *If you have troubles to run the build, you might need to install following runtimes:*
  - [MicrosoftEdgeWebView2RuntimeInstallerX64](https://github.com/OrcaSlicer/OrcaSlicer/releases/download/v1.0.10-sf2/MicrosoftEdgeWebView2RuntimeInstallerX64.exe)
    - [Details of this runtime](https://aka.ms/webview2)
    - [Alternative Download Link Hosted by Microsoft](https://go.microsoft.com/fwlink/p/?LinkId=2124703)
  - [vcredist2019_x64](https://github.com/OrcaSlicer/OrcaSlicer/releases/download/v1.0.10-sf2/vcredist2019_x64.exe)
    - [Alternative Download Link Hosted by Microsoft](https://aka.ms/vs/17/release/vc_redist.x64.exe)
    - This file may already be available on your computer if you've installed visual studio.  Check the following location: `%VCINSTALLDIR%Redist\MSVC\v142`
    </details>

### Microsoft Store

Install from the [Microsoft Store](https://apps.microsoft.com/detail/9mv6gl23xm59) when you prefer a Store-signed package (helps on Windows 11 Smart App Control).

### Windows Package Manager

```shell
winget install --id=SoftFever.OrcaSlicer -e
```

## Mac

1. Download the universal DMG, which runs on both Apple Silicon and Intel Macs.
2. Drag OrcaSlicer.app to Application folder.
3. *If you want to run a build from a PR, you also need to follow the instructions below:*

    <details>
    <summary>Quarantine</summary>

    - Option 1 (You only need to do this once. After that the app can be opened normally.):
      - Step 1: Hold _cmd_ and right click the app, from the context menu choose **Open**.
      - Step 2: A warning window will pop up, click _Open_

    - Option 2:
      Execute this command in terminal:

      ```shell
      xattr -dr com.apple.quarantine /Applications/OrcaSlicer.app
      ```

    - Option 3:
        - Step 1: open the app, a warning window will pop up  
            ![mac_cant_open](./SoftFever_doc/mac_cant_open.png)
        - Step 2: in `System Settings` -> `Privacy & Security`, click `Open Anyway`:  
            ![mac_security_setting](./SoftFever_doc/mac_security_setting.png)
    </details>

### Homebrew Cask

```shell
brew install --cask orcaslicer
```

The [Homebrew cask](https://formulae.brew.sh/cask/orcaslicer) installs the official macOS DMG from [GitHub Releases](https://github.com/OrcaSlicer/OrcaSlicer/releases).

## Linux

### Flathub (Recommended)

OrcaSlicer is available through FlatHub:

<a href='https://flathub.org/apps/com.orcaslicer.OrcaSlicer'><img width='240' alt='Download on Flathub' src='https://dl.flathub.org/assets/badges/flathub-badge-en.png'/></a>

Install from the command line:

```shell
flatpak install flathub com.orcaslicer.OrcaSlicer
flatpak run com.orcaslicer.OrcaSlicer
```

It can also be installed through graphical software managers (KDE Discover, GNOME Software, etc.) when Flathub is enabled. Search for **OrcaSlicer** in your software center.

### AppImage

AppImages are published for both **x86_64** and **aarch64** (ARM64). Pick the file matching your CPU — the ARM64 build has `aarch64` in its name (e.g. `OrcaSlicer_Linux_AppImage_Ubuntu2404_aarch64_*.AppImage`).

 1. Download App image from the [releases page](https://github.com/OrcaSlicer/OrcaSlicer/releases).
 2. Double click the downloaded file to run it.

 3. If you run into trouble executing it, try this command in the terminal:
    `chmod +x /path_to_appimage/OrcaSlicer_Linux.AppImage`

# How to Compile

All updated build instructions for Windows, macOS, and Linux are now available on the official [OrcaSlicer Wiki - How to build](https://www.orcaslicer.com/wiki/how_to_build) page.

Please refer to the wiki to ensure you're following the latest and most accurate steps for your platform.

# Klipper Note

If you're running Klipper, it's recommended to add the following configuration to your `printer.cfg` file.

```gcode
# Enable object exclusion
[exclude_object]

# Enable arcs support
[gcode_arcs]
resolution: 0.1
```

## Some Background

Open-source slicing has always been built on a tradition of collaboration and attribution. [Slic3r](https://github.com/Slic3r/Slic3r), created by Alessandro Ranellucci and the RepRap community, laid the foundation. [PrusaSlicer](https://github.com/prusa3d/PrusaSlicer) by Prusa Research built on Slic3r and acknowledged that heritage. [Bambu Studio](https://github.com/bambulab/BambuStudio) in turn forked from PrusaSlicer, and [SuperSlicer](https://github.com/supermerill/SuperSlicer) by @supermerill extended PrusaSlicer with community-driven enhancements. Each project carried the work of its predecessors forward, crediting those who came before.

OrcaSlicer began in that same spirit, drawing from BambuStudio, PrusaSlicer, and ideas inspired by CuraSlicer and SuperSlicer. But it has since grown far beyond its origins. Through relentless innovation — introducing advanced calibration tools, precise wall and seam control, tree supports, adaptive slicing, and hundreds of other features — OrcaSlicer has become the most widely used and actively developed open-source slicer in the 3D printing community. Many of its innovations have been adopted by other slicers, making it a driving force for the entire industry.

The OrcaSlicer logo was designed by community member [Justin Levine](https://github.com/jal-co).

# License

- **OrcaSlicer** is licensed under the GNU Affero General Public License, version 3.
- The **GNU Affero General Public License**, version 3 ensures that if you use any part of this software in any way (even behind a web server), your software must be released under the same license.
- OrcaSlicer includes a **pressure advance calibration pattern test** adapted from Andrew Ellis' generator, which is licensed under GNU General Public License, version 3. Ellis' generator is itself adapted from a generator developed by Sineos for Marlin, which is licensed under GNU General Public License, version 3.
- The **Bambu networking plugin** is based on non-free libraries from BambuLab. It is optional to OrcaSlicer and provides extended functionalities for Bambulab printer users.

# Support Engineering in OrcaSlicer-RP

[Back to the README](../../README.md) · [Try an open arch](#try-an-open-arch) · [Fix a water warning](#check-water-access) · [Save and verify](#save-and-verify)

**Start with the problem you want to solve.** If the support detaches but gets stuck, inspect its exit route. If a thin feature might snap while you handle the print, paint a removable brace. You can do either without changing the sculpt.

| I want to… | Start here |
| --- | --- |
| Check the supports the slicer generated | **Slice plate → Prepare → Support Engineering → Advanced → Supports** |
| Find places where a small soluble patch might help | **Auto suggest** after a current slice |
| Fill a cavity I already know about | **Add PVA / Soluble Fill** and click between two walls |
| Reinforce an exposed tip | **Sphere** and a short stroke toward a sturdier surface |
| Locate a blocked or uncertain fill | **Find water path → Show problem** |

![The Support Engineering toolbar and the selected plate’s soluble regions on Moonwalk.](media/support-workspace.png)

*Moonwalk by Pesfru. The workspace shows a 165-fill Windows test case. The glove close-up below uses a separate copy with the other fills cleared. The water checks use a different test piece from an earlier Windows build. Some controls and slot numbers differ.*

## Try an open arch

For a first experiment use **Arch.stl** from the [Testing files](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/RP-Testing-files.zip). It has two posts and a roof with a 24 mm opening. You can practice without printing anything.

1. Import the arch upright in millimetres. Choose your printer, plate and nozzle. Add a compatible water-soluble material such as PVA to the project.
2. In **Support → Filament for Supports**, choose your PVA under **Soluble region filament**. Leave the other two settings as you intended.
3. Open **Support Engineering** from the bottom of **Prepare**. Choose **Fill to surface**. Start with a small radius and click the underside of the roof. A column should extend to the plate. Use **Undo** and **Redo** to compare.
4. Choose **Stop**. Rotate the arch and inspect the column from the side. Choose **Find water path**. An open arch should give the water a way in.
5. Choose **Save and reslice** and save a new project. In **Preview**, color by **Filament** and step through the PVA paths below the roof.

A slicer may bridge this span without generating ordinary support. Manual fill still works. You only need an existing slice to analyze generated supports.

## Choose the right material for each job

| Setting | What it controls | Example |
| --- | --- | --- |
| Support/raft base | Main branches or columns | Default or a compatible base filament |
| Support/raft interface | Layers nearest the model | A compatible breakaway interface or soluble PVA |
| Soluble region filament | New local fills and temporary braces | A compatible PVA preset |

Changing the interface preserves the base. Choosing a new soluble default leaves existing assignments in place. Use **Find or change a fill** to locate a saved fill and check its material. If a preset goes missing or the match is unclear, choose its replacement explicitly.

The reserved slot stays available in Support Engineering and pre-slice grouping. Normal model painting skips it, including hotkeys and remapping. The other slots keep their numbers. Choose **Unassigned** to return the slot to the painting palette. This leaves earlier paint and saved fills in place.

## Inspect a branch before adding PVA

Slice with your preferred tree or normal supports. Return to **Prepare → Support Engineering**. In **Advanced → Supports**, select a marker, line or finding. Rotate the view and follow the branch all the way to the opening it must pass through.

Under **Visibility and sections**, hide the main support structure, connecting layers or contact layers in turn. These controls only affect the view. A small contact can sit on a much wider branch.

**Auto suggest** estimates what remains after soluble material dissolves. It checks possible straight withdrawal directions. If a branch can slide free once a PVA interface dissolves, there may be nothing to add. A tight bend, flexible branch or breakaway joint can still require your judgment.

Use **Apply suggestion** for a proposal you want, or apply a selected set. Unapplied suggestions stay out of the saved project. If you change support settings or materials, reslice and reopen the workspace before requesting new suggestions.

## Fill a gap or brace a fragile feature

![How Circle, Sphere, Triangle and Fill to surface add temporary material in cross section.](media/brushes.svg)

| Tool | Where to click | How to control the result |
| --- | --- | --- |
| **Add PVA / Soluble Fill** | Inside a gap between two walls | Click farther along the opening to extend it. If no gap is found, try another view or use a brush. |
| **Circle** | On an exposed surface | Radius sets the reach from the center. Thickness sets how far the coating projects. |
| **Sphere** | Beside a fragile feature | Radius changes the width and depth of the rounded brace together. |
| **Triangle** | On a mesh face | Set thickness. Drag across adjacent faces to cover more of a fine mesh. |
| **Fill to surface** | On an overhang or the floor beneath a roof | Radius controls the footprint. The fill spans vertically to the opposing surface or build plate. |

### Brace a delicate feature

A finger can print cleanly and still snap when you pull a support away from its neighbor. A short band of PVA across the fingers can help them move together during cleanup. When the band dissolves, only the original glove remains.

![OrcaSlicer-RP with Sphere active and a yellow PVA band crossing four outstretched fingers on Moonwalk’s white glove.](media/pva-brace.png)

*Moonwalk by Pesfru, shown in the Windows editor. The white fingers belong to the model. The yellow band is the temporary brace. The counter shows 7 overlapping brush placements. [Open the full-size screenshot](media/pva-brace.png).*

1. Zoom in until you can see both the fragile tip and the stronger area beside it. Select **Sphere** and check **Filament for new fills**. This example uses yellow PVA in slot 4.
2. Start on the side of the finger. Drag toward its neighbor or place overlapping dabs. Set **Radius** just wide enough to join them. Here we used a 2.2 mm radius. Choose a size that fits your model.
3. Rotate the view. Look for a gap between the band and the finger. Trim excess with **Shift + left drag**. Choose **Stop** when finished.
4. Run **Find water path** and **Save and reslice**. In **Preview → Filament**, follow the PVA layer by layer. Check that the first layer of the brace has support and the paths reach both surfaces.

This example shows placement in the editor. The brace’s printed strength and removal have yet to be tested.

### Edit and undo

Manual gap clicks apply immediately. A brush stroke previews new material in green and applies on release. **Shift + left drag** erases. **Undo** reverses the last edit, **Redo** restores it and **Stop** leaves editing mode with your work in place. **Clear all fills** removes the plate’s fills and suggestions together. One Undo restores that batch.

Drag the background to orbit. Hold **Ctrl** and drag on the model to orbit without painting. Right-drag pans and the wheel zooms. The fill grid approximates curved surfaces in 0.5 mm steps. Inspect small features closely in Preview.

## Check water access

Choose **Find water path**. The check considers the part after it leaves the plate. Water can turn corners and reach touching soluble patches as they dissolve. A winding opening may already be enough. A permanent wall still blocks access.

![Find water path with a red striped region selected and the five-color diagnostic legend visible.](media/water-sealed.png)

*The stripes tell you there is a surface between the camera and the region. Turn off **See through walls** to inspect exposed surfaces only.*

| On-screen label | Color | Meaning |
| --- | --- | --- |
| Original model | Gray | The model is muted so its filament colors cannot mimic a warning. |
| Existing soluble fill | Gold | Soluble material you have already placed. |
| Conventional supports | Slate blue | Ordinary supports from the slicer. |
| Sealed inside | Red | The sampled geometry indicates a closed pocket in non-soluble material. |
| Access uncertain | Purple | The analysis could not verify an opening or establish a seal. |

**Seen a cyan path in an older screenshot?** An earlier build proposed adding PVA along an escape route. The current check recognizes open routes directly. It does not add a channel, drill the model or alter your modifiers.

![Second problem selected. Purple stripes indicate that access could not be determined.](media/water-uncertain.png)

*Purple calls for a closer look. It does not establish that the region is sealed.*

1. Select a problem and choose **Show problem**. Rotate the view and use section cuts to examine the surrounding walls.
2. Trim the fill with **Erase** or choose **Remove this area**. Removal can affect multiple touching strokes. Use **Undo** if you removed too much.
3. Run **Find water path** again. Inspect each remaining problem. Both red and purple require attention before slicing. **Save project** remains available while you work.
4. Choose **Done** to leave the diagnostic view. A geometric route cannot predict flow rate, drainage or complete dissolution.

## Save and verify

| Action | Result |
| --- | --- |
| **Save project** | Saves the editable 3MF, including placed fills and their filament assignments. |
| **Save as…** | Keeps the original project and writes a separate copy. |
| **Reslice only** | Tests the current setup without saving it. |
| **Save and reslice** | Checks the fills, saves the project and starts slicing if the plate and printer checks pass. |

1. Check **Filament grouping**. On a supported printer, **Custom** lets you assign each slot to a nozzle. **Filament Saving** and **Convenience** provide automatic alternatives. Check Filament Track Switch separately where supported. Follow printer reach, temperature and material warnings.
2. Review the prime tower position if the slicer requests a change. The new slice regenerates ordinary supports around your temporary volumes. A previous slice is only a reference.
3. In **Preview → Filament**, isolate the soluble filament and move through the layers at the exact site. A configured slot or yellow editing overlay alone cannot confirm deposition. Local fills may be counted under **Model**. Check total filament, flushing and tower use.
4. Keep your editable project and the exported plate separately. For Bambu printers, [check transfer requirements](INSTALL.md#printing-with-bambu-printers). **Do not reslice in official Bambu Studio.** Reslicing can discard RP-specific work.

[Return to OrcaSlicer-RP](../../README.md) · [Painting guide](GUIDE.md) · [Technical limits](ENGINEERING.md) · [Troubleshooting](FAQ.md)

# Frequently asked questions

> [!IMPORTANT]
> **Printing on Bambu printers**  
> BambuStudio-RP is an independent, unofficial build. It lacks Bambu Lab’s official signing and authorization. Direct network printing may be unavailable. Keep your editable RP project and use **Export plate sliced file** to create a **.gcode.3mf**. Open that sliced file in compatible official Bambu Studio and send the existing plate only if it opens in Preview and allows printing. **Do not reslice in official Bambu Studio.** Reslicing can lose Support Engineering changes. Alternatively, use supported LAN Only printing with the required model and firmware settings, or print the sliced file from supported removable media. No route has completed physical qualification here. [Formats, requirements and limits](INSTALL.md#printing-with-bambu-printers).

### Do I have to turn Regional Painting on?

No. Try normal painting first. Use Automatic for the current camera view or Manual for explicit control of which faces may change. Turning it off restores whole-model painting.

### Why is my support color missing from the paint bucket?

The **Soluble region filament** is reserved for new fills. Color numbers never slide down to close the gap. Clearing that setting makes the slot available again. The independent support interface can remain PVA. Check saved fills before removing a filament from the project.

### I clicked, but nothing changed. What should I do?

Select an add tool in **Support Engineering**. Use **Add PVA / Soluble Fill** between walls. On an open surface choose Circle or Sphere instead. Check the status message, section cuts, radius and whether the space already contains fill. Movement from the background or Ctrl-drag navigates. Release the button to finish a brush stroke.

### Why are there no suggestions?

Slice again after changing materials or supports. A soluble interface may already let the remaining branch slide out. An empty result also cannot rule out every trap. Check for incomplete analysis and use the manual tools for reinforcement.

### Does Find water path add a tunnel?

It checks connectivity. The current builds do not add a PVA tunnel or cut a wall. Choose **Show problem**, inspect sections and edit the fill. A red region is sealed in the sampled model. Purple means unresolved. Both require attention.

### Why does the tower need to move?

Adding a material can increase priming and flushing. Review any proposed position, the nozzle's reachable area and the actual toolpaths. A valid position for the tower alone does not establish that every support path is reachable.

### Does saving mean PVA will print?

A project stores edits and bindings. Only a current slice with extrusion in the right area shows planned deposition. Check Preview by filament. A slot present in grouping can still be unused. A localized fill may appear in the Model total.

### Can I use my existing project in another slicer?

Keep an untouched backup. RP-specific metadata and generated temporary geometry may be ignored, discarded or interpreted differently elsewhere. For a Bambu transfer use the [already sliced plate](INSTALL.md#printing-with-bambu-printers).

### Do the performance numbers apply to my machine?

They describe earlier Windows builds on one workstation. Core allocation, storage, materials, printer settings and upstream revision all matter. [See the methodology and regressions](ENGINEERING.md).

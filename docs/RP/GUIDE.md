# Paint a model and make its supports easier to remove

**First try** · Open [the test kit](https://github.com/buffyandsneaky/OrcaSlicer-RP/releases/download/rp-preview-b6b31a52/RP-Testing-files.zip). Start with Fluted.stl for color or Arch.stl for supports. Choose millimetres on import. Work in a new project and select the printer, plate and nozzle you actually have. The example meshes have no settings.

## 1 · Paint only what you intend

![Full model, automatic camera visibility and manual selection on a ribbed part](media/region.svg)

1. Add two distinguishable model filaments. In **Prepare**, select the part and open **Color painting** with the paint bucket. Choose a swatch and drag across a rib. Use **Undo** and **Redo** to check the result.
2. Open **Geometry selection**. Leave **Regional painting** off to paint the whole model. Turn it on to limit which triangles the brush can change.
3. Choose **Automatic (visible on screen)**. Zoom in on one side, wait for the visible face count and paint. Rotate to the back, let the selection update and check that side. The camera controls the editable region. Existing paint stays put when you move.
4. For a fixed target choose **Manual selection**. Start with **Visible only**. Choose **Select rectangle** and drag around the feature. Open **Advanced selection** for Lasso, Selection brush, Connected faces, Selection box or Height band. When the selection is ready, paint as usual. **Through selection** can include hidden faces. Inspect the reverse side before applying a broad fill or remap.
5. Leave the tool and save the project as a 3MF. The selection is an editing aid. No mesh simplification is required.

**Where did color 4 go?** If slot 4 is the **Soluble region filament**, the palette reads 1, 2, 3, 5… Press 5 for slot 5. Pressing 4 leaves your valid brush unchanged. Remap skips the reserved slot in both directions. Previously painted triangles retain their assignment. Choose **Unassigned** in the soluble selector to make 4 available again. Check the material of any existing fills separately.

## 2 · Find support you might struggle to remove

A branch under a flat shelf may come away easily. A branch passing through a narrow opening may stay trapped even after its top contact dissolves. **Support Removability Preview** estimates where extraction is difficult.

1. Enable normal or tree supports and **Slice plate**. Return to **Prepare** and choose **Support Engineering** at the bottom of the viewport.
2. For a closer look, use **Advanced → Supports**. Select a marker, a line or a finding. Inspect the whole branch. Under **Visibility and sections**, hide the main structure, connecting layers or contact layers to see what touches the part. These switches only change the view.
3. **Auto suggest** uses the current slice. It removes soluble paths from the estimate and checks whether the remaining support could move out. It may legitimately offer nothing. A small local proposal can free a catch with less PVA than filling the cavity. Select **Apply suggestion** for one or select all and apply the set. A suggestion alone does not add printable material.
4. After changing supports or materials, reslice and reopen the workspace for current results. Old paths may appear for reference. Extraction estimates cannot predict every flexible, breakable or interlocking part.

## 3 · Choose where the soluble filament goes

Under **Support → Filament for Supports**, choose each role independently.

| Selector | Used for | Example |
| --- | --- | --- |
| Support/raft base | The main structure holding the part up | Default or a compatible base |
| Support/raft interface | The contact layers next to the part | Compatible breakaway interface or soluble material |
| Soluble region filament | New local fills and temporary braces | PVA in project slot 4 |

Changing the interface leaves your chosen base in place. A soluble interface helps at the contact. A local fill can replace material deeper in a recess. Existing fills retain individual assignments. To check one, expand **Find or change a fill**, locate the fill and review its filament. Resolve any ambiguous or missing preset before slicing.

## 4 · Add the smallest useful fill

![Cross sections of Circle, Sphere, Triangle and Fill to surface. Yellow means added soluble material.](media/brushes.svg)

[See how to brace Moonwalk’s fingers with the Sphere brush](SUPPORT-ENGINEERING.md#brace-a-delicate-feature)

| Goal | Choose | Do this |
| --- | --- | --- |
| Support a tight gap | **Add PVA / Soluble Fill** | Click between two walls. Click farther along the gap to extend the fill. If no gap is found, adjust your view or try a surface brush. |
| Add a flat pad | **Circle** | Set **Radius** for width and **Thickness** for how far the coat projects. Click or drag. |
| Brace a fragile tip | **Sphere** | Set **Radius**, then drag along the exposed side toward a sturdier feature. Check that the brace connects and can be printed. |
| Coat one mesh face | **Triangle** | Set **Thickness** and click the face. Drag over adjacent faces to extend it. Small triangles on a fine mesh can give a very small patch. |
| Support the roof of a recess | **Fill to surface** | Click beneath the roof or on the floor below it. Set **Radius** to control the footprint. The fill spans vertically to the opposing solid surface or the plate. An open top needs a different tool. |

**Green shows the proposed addition while you paint.** Release to apply. Manual strokes need no confirmation. **Shift + left drag** erases, **Undo** reverses an edit, **Redo** restores it, and **Stop** leaves the fills in place. **Clear all fills** removes fills and suggestions on this plate as one undoable operation. It leaves support paint and user modifiers alone.

Drag the background to orbit, or hold **Ctrl** and drag on the model. Right drag pans. The wheel zooms. Use the sliders or Ctrl-click for numeric entry. Radius spans 0.5–25 mm and coat thickness 0.5–12 mm. A half-millimetre grid approximates curves. A section cut can limit what you paint.

A soluble brace helps only while it remains attached. It cannot strengthen the finished part after removal. Check for unsupported starts, tiny islands, drainage and material compatibility. Use temporary geometry only where removal will be practical.

## 5 · Check for a way in and out

![Water reaches a curved path around a corner. A sealed pocket has a solid wall. Unresolved geometry requires review.](media/water.svg)

Click **Find water path**. The test checks connected space after the part leaves the bed. Water can turn corners and travel through neighboring soluble regions as they dissolve. An existing opening needs no additional PVA. A permanent wall cannot be opened by adding PVA.

| Display | Meaning | Next step |
| --- | --- | --- |
| Gray / gold / slate | Model / soluble fill / slicer supports | Use sections to check depth. Stripes mean a surface is in front. |
| Red | A non-soluble enclosure blocks the region in the sampled geometry | Select the problem, choose **Show problem**, then trim it or choose **Remove this area**. |
| Purple | The available analysis could not confirm access | Inspect the opening and refine the fill. Treat this separately from a confirmed enclosure. |

**Check again after each edit.** Removal can span several touching strokes. Undo restores the edit. Red and purple both need resolution before slicing. Earlier previews offered extra PVA channels along open routes. The current check recognizes those routes directly and never drills into your model or modifiers. Water access does not establish drainage rate, complete dissolution or mechanical support.

## 6 · Save, slice and verify

![Custom grouping dialog. The soluble slot remains available beside the three model colors.](media/grouping.png)

1. **Save project** preserves your work. **Save as…** creates a separate copy. **Reslice only** tries the current setup without saving. **Save and reslice** saves the editable project and starts the slice. If you cancel a save or validation fails, check the message before continuing.
2. On a supported dual-nozzle printer, use **Custom** in **Filament grouping** to drag each slot to the intended nozzle. The example shows where slot 4 appears, without prescribing a nozzle. Keep the required filament, temperature and reach checks. Automatic grouping choices include Filament Saving and Convenience on supported profiles. Check Filament Track Switch separately where available.
3. Confirm any necessary prime tower placement and rerun slicing if asked. Check both the tower and travel. The sliced result regenerates ordinary supports using the temporary volumes. An earlier slice is only a reference.
4. In **Preview**, color by **Filament**, select the PVA slot and step through the actual layers at the brace. Check the model and supports together. Local fill can be counted under **Model**. Review total filament, tower and flushing costs as available. A configured slot or estimated fill volume alone does not prove extrusion.
5. Keep your project and [export the finished plate](INSTALL.md#printing-with-bambu-printers) separately. Avoid overwriting the RP project from another slicer.

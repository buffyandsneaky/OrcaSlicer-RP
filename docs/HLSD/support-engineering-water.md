# Support Engineering water access

## Paint removable braces

**Add PVA / Soluble Fill** finds gaps between two walls. To reinforce a fragile part without a gap or a suggestion, select a brush directly in Support Engineering. A click or drag adds one removable fill on release. Green shows the new volume, excluding material already present. Use **Undo** to reverse the stroke, **Redo** to restore it or Shift + left drag to erase. **Stop** leaves the fills in place. Background drags and Ctrl + left drag orbit the model.

- **Circle** paints a flat coat aligned to the selected face. Set **Radius** from the centre to the edge and **Thickness** out from the face.
- **Sphere** adds a rounded brace on the exposed side. **Radius** controls width and depth together.
- **Triangle** coats a mesh face. Set **Thickness** and drag to cover additional faces.
- **Fill to surface** follows an overhang within **Radius**. It fills vertically from the plate or the next solid surface below the overhang. In a recess, click the floor to fill up to the next roof. An opening with no roof calls for a surface brush instead.

Radius ranges from 0.5 to 25 mm and coat thickness from 0.5 to 12 mm. Ctrl-click a slider for numeric entry. The 0.5 mm grid approximates small details and curved surfaces. Growth stops at model walls, plate limits and section cuts. A large stroke exceeding 524,288 cells is refused as a unit to limit preview memory. Watch the green shape when working near the top of the model. The plate height guard for fills limits the uppermost samples to 0.5 mm above the model.

The volume is an estimate of the added geometry. Check **Find water path**, then **Reslice only** or **Save and reslice**. Inspect the deposited paths in **Preview**. Added PVA can help brace the part during printing and handling until it dissolves. It provides no permanent strengthening after removal.

## Gap filling and water access

Manual gap clicks apply immediately. **Erase** or Shift + left drag removes fill. **Undo** and **Redo** restore edits and **Stop** exits the tool. Camera navigation uses background drags or Ctrl + drag on the part. Automatic suggestions remain optional.

Choose **Support/raft base** and **Support/raft interface** separately. Changing the interface can offer contact settings while preserving the chosen base. **Soluble region filament** controls new fills. Existing fills keep their assignments.

Use **Auto suggest** for an optional check of the sliced plate. If you change support settings or materials, reslice and reopen Support Engineering for fresh suggestions. The checker ignores soluble paths, including PVA interfaces, before it tests what could slide out. Inspect any suggestion before applying it. Use **Clear all fills** to remove all the fills and suggestions on this plate. **Undo** restores the batch. **Redo** clears it again. Support paint, modifiers and filament settings stay in place. Use **Add PVA / Soluble Fill** for manual edits, then **Save and reslice**.

The estimate checks 26 straight withdrawals against deposited non-soluble model paths. Curved movement, breakaway and grip require separate evaluation. Water access is checked independently.

Accepted soluble fills are plate-frame cell sets. Each set has a persistent identifier and a physical filament binding. Multiple records may own the same cell. A missing or ambiguous stock assignment blocks generation. Choosing the replacement slot is explicit.

**Visibility and sections** starts expanded. Collapse it to save space. **Find water path** checks the whole plate after removal from the bed. With all fills reachable, keep the original fills and use **Save and reslice**. **Reslice only** tests without saving. A separate prime tower prompt can appear when the extra filament changes the required footprint.

Gray shows the model, gold shows soluble fill and slate shows ordinary supports. Red marks a sealed area. Purple means the search could not verify access. Stripes indicate a surface in front. Use **Show problem** to inspect each area. Both red and purple prevent slicing. **Done** closes the diagnostic view. **Remove this area** erases the highlighted connected area across all its strokes. This can affect support. **Undo** restores the edit. Trim with **Erase** and check again. Saving without slicing remains available.

An existing winding air path already gives water access. Adding PVA along it serves no purpose for this check. PVA cannot open a passage through a permanent wall. Previously saved extensions remain ordinary soluble fill. Nothing in the water check edits geometry.

Each water check uses the full accepted union across all soluble assignments and stored strokes. Occupancy, connectivity and outlet checks use the same small XY ray offset so a sloped surface cannot put the same sample on different sides of a wall. A model wall between adjacent samples can split a mass for diagnosis without changing its print host. The mesh queries exclude purely soluble volumes when determining water access. Unknown and mixed assignments cannot establish a seal. Geometry overlap, material conflicts, printer and placement checks run independently.

A clear line to the exterior or a continuous free-space route with turns proves geometric access. Search samples are spaced at half the stored cell pitch. Surface distances along every passage are checked in the transformed scene. A separate optimistic search lets water pass through any cell that could be partly free. Only full cells inside non-soluble walls can establish an enclosure. Search limits or a narrow opening can leave the answer uncertain. Conventional supports may still need removal. An opening through a negative volume can require review because the positive proof uses the uncut surfaces.

**Save project** writes accepted records even while the project needs work. **Save and reslice** rechecks accepted fills before native project save. After a successful save or an already saved project, the slicer runs tower and native plate checks. Pending automatic suggestions are excluded from the save. A changed registration, cancelled save or failed validation stops the combined operation. Saved fills re-enter the FFF pipeline as distinct sacrificial volumes, without changing the permanent mesh or modifiers.

The operator must inspect the actual filament paths in Preview. A connected digital route cannot guarantee a printable width, water flow or removal after printing.

# OrcaSlicer regional painting

## 0.8.0-rc.7

- Keep the support controls clear of notifications and ship prebuilt vendor presets on Windows. For local packaging, enable ORCA_TOOLS, build generate_system_cache in Release and use package_windows.py with --no-deploy to leave the active installation alone.

- Use the available processor cores for more of the import, export, support, painting and G-code work. Small jobs stay on one thread, and read-ahead is limited by the available memory.
- Read 3MF geometry in parallel sections while archive entries are decompressed ahead, and format and compress saved meshes in parallel.
- Join STL facets, compute face normals and neighbors, and restore large painted meshes in parallel.
- Prepare tree support trees, support removability samples, surface fills and layer islands concurrently, and publish them in their original order.
- Interpret and read G-code ahead of the ordered processing, and reduce repeated work in cooling, conflict checks and filament order planning.
- Restore the painted mesh once for the top and bottom colors instead of once per filament, and project the filaments in parallel. Search only the nearby part of an outline when aligning seams.
- Search the filament grouping to the end instead of for three seconds, so that it no longer depends on the speed of the computer. Canceling the slice stops the search.
- Finish the exported G-code with less copying and fewer checks per line, and check the printed area of the moves in parallel.
- Score filament groupings several times faster. A project with many filaments on a hotend changer can get another grouping than in rc.6, where the search was cut off.
- Count a kept soluble fill as support in the Filament Saving mode. Its filament stays on an extruder reserved for support filaments, such as the X2D's Bowden extruder, unless it also prints a part of the model.
- Start the way around the prime tower where the head really is after ramming, a timelapse photo or the H2C's hotend rack, and lead it around the tower also when the next filament is primed beside the tower.
- Close without a heap error when a web answer, a login or a preset sync ends during exit, and when the program is closed or Windows ends while a dialog is open.
- Delete a plate, or undo it away, while it is being sliced without a crash some seconds later.
- Offer to slice again as soon as a soluble fill is kept, undone or redone in Support Engineering, instead of printing the previous slice.
- Find sharp tails and cantilevers of tree supports independently of elapsed time and thread order. A project that took longer than 30 seconds here, or has a layer with more than 100 overhangs, can get other supports than before.
- Search alternative seam lines, sort mesh edges and restore painted colors with less work on one thread. Insert preheat commands without reading the exported file line by line.
- Begin each nozzle with the filament that saves the most purge over the whole print when nothing is loaded, and count the purge from the loaded filament when printing by object. Projects with several filaments can begin a layer with another filament than before.
- Assign filaments to nozzles by the purge of the order that is printed, also on the first layer, where the order is set for adhesion or by the user.
- Keep the hotend that was chosen for each filament on a hotend rack (H2C). Giving the rack the larger group of filaments dealt them out in turn and lost the purge that was saved.
- Count a large overhang of a hybrid tree support once instead of twice, so that its branches get the size and angle chosen for the real number of overhangs.
- Refuse a filament on a nozzle that its settings exclude in prints by object as well, with a message before slicing ends.
- Find toolpaths that lie on top of each other in the conflict check in every direction, also straight along Y.
- List the objects of a saved project in the order of the project, so that saving twice gives the same file list.
- The tested projects give the same G-code on 4, 16 and more cores.
- Experimental Windows build. Check material assignments and support paths in Preview before printing.

## RC6 local performance candidate

- Reduce repeated work when loading dense 3MF meshes, including painted triangles. Compute the hull once on the centered mesh when importing without a live backup.
- Store one output line number per input line during G-code export and reuse preheat markers.

## 0.8.0-rc.6

- Keep grouped preset lists at one flyout level across project changes. Release support review scratch buffers earlier and improve cancellation.
- Reuse preset names within a CLI job and avoid unused lift geometry on explicitly fixed settings. Keep automatic lift, plugin and slice-cache preparation.
- Reuse 3D honeycomb wave offsets and handle coincident critical points.
- Experimental Windows build. Check material assignments and support paths in Preview before printing.

## 0.8.0-rc.5

- Reduce 3MF import memory by storing only populated face metadata and reconstructing annotations in triangle order.
- Get filament IDs for plate and tower planning from stored paint states without reconstructing meshes. Retain legacy decoding for missing summaries or out-of-range face references.
- Read legacy CLI preset names concurrently within a vendor and accumulate printable bounds without storing every extrusion point.
- Reuse perimeter ordering buffers, transfer segmented regions directly, skip redundant overhang work and specialize clipping of unsplit viewport triangles.
- Limit lightning sampling to the island's grid columns and test points against contours and holes if scanline pairing fails. AMS matching still requires the selected inventory.
- Experimental Windows build. Inspect support paths and filament assignments in Preview before printing.

## 0.8.0-rc.4

- Decode each painted volume once when projecting colors onto slice contours. Reduce temporary storage when tracing color boundaries.
- Avoid unnecessary collision checks and repeated point scans while planning tree supports.
- Reuse a copy of the centered mesh hull for repeated 3MF parts while keeping their transforms independent.
- Reduce repeated preset lookups, sparse infill clipping and copies of completed wipe tower paths.
- Speed up processing of common G1 moves and formatting of 3MF vertex coordinates on Windows.
- This experimental Windows build retains Regional Painting, Support Engineering and normal printer connectivity. Check Preview before printing.

## 0.8.0-rc.3

- Include Regional Painting and Support Engineering with normal OrcaSlicer printer connections in the Windows portable build.
- Keep the Virtual H2C offline setting and test profiles out of the distribution. Earlier offline test installations remain separate.

## 0.7.5

- Color Painting reads filament usage from the current paint revision when updating the plate after a stroke or rotation.
- Large models apply accumulated print validation on leaving Color Painting. Individual edits and undo steps still commit on release.
- Automatic mode waits for camera drag release before computing the new visible faces. The below-plate pass skips volumes wholly above the bed.

## 0.7.4

- Windows processes Color Painting input before redrawing when a pointer event arrives ahead of its window-enter notification.
- Short paint strokes commit smaller immutable history pages. Each stroke keeps its own undo and redo step.
- The first brush dab in a new part of the Automatic region reuses untouched GPU geometry and uploads only edited tiles.

## 0.7.3

- Repeated brush positions during a drag now paint one dab. This prevents a stationary Circle sample from covering a whole connected visible region.
- Automatic regional painting reuses conservative viewport draw ranges during brush strokes and updates locally edited pages in 256-original-face tiles without redundant index buffers.

## 0.7.2

- In Color Painting, an ordinary left drag starting in empty space rotates the viewport. A drag starting on the visible model stays with the paint tool as it crosses the silhouette.

## 0.7.1

- Right-button drags in Color Painting use the configured camera action. Releasing over the plate keeps the painter active. A stationary right click still cancels a manual selection gesture.

## 0.7.0

- Regional painting opens in Automatic mode. Paint directly on the visible surface and see the visible face count update when you change the view.
- Choose Manual selection for rectangles and advanced selection tools. Switching back to Manual restores your selection within the same painting session.

## 0.6.0

- Move and resize a regional rectangle or reposition a selection box while preserving paint and geometry. Region selection returns to painting with unselected faces hidden.
- Regional rendering keeps the original page buffers and updates changed subsets. Visible-face checks reuse the spatial index and run independently for large candidate sets.
- The window title and About dialog identify the RP release. The portable launcher opens its own executable and profile.

## 0.5.0

- A paint stroke updates immutable pages of original-triangle annotations. Consecutive edits share untouched pages, including the encoded filament assignments of subdivided faces.
- Picking and plain-surface passes skip construction of colored meshes. The color painter reuses unchanged selector pages across compatible history states. Returning to the ordinary flat-shaded view refreshes only changed color batches.
- On large meshes the Triangle, Sphere and Circle brushes schedule ray intersections for drag samples in bounded batches. The UI applies results in input order and completes pending samples before recording the stroke. Discarded paint sessions cancel outstanding intersections.
- The optional ORCA_PAINT_TRACE environment variable enables monotonic stage timings for paint input, presentation, annotation updates and undo.

## 0.4.1

- Lock preserves the normal model shading. Dim and Hide apply to unselected faces when requested. Corrected the wireframe attribute binding for position-only paint buffers and restricted Gap Fill previews and edits to eligible faces.
- Geometry selection has visible check marks, radio indicators, tool names, status, face totals and a clear command. The panel leaves room for project warnings and keeps Done beside the filament heading. High-polygon selection, display changes, paint commits and Gap Fill report ongoing work.
- Windows packages now use semantic versions and include the exact source revision, portable workflow guide, release notes and checksums.

## Earlier Phase 4 checkpoint

Added lasso, swept brush, connected and spatial selections, ring expansion and contraction to the regional color painter.

## Earlier Phase 3 checkpoints

Added regional spatial queries, dirty paint pages, partial GPU uploads and paint diagnostics. The second package corrected visibility on shared triangle edges.

## Earlier Phase 2 checkpoint

Introduced rectangular regional selection, protected paint, hide-aware picking and selection focus.

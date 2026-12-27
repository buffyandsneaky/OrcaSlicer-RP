# OrcaSlicer regional painting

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

# OrcaSlicer RP for Windows

Extract the entire ZIP into a writable directory. Start **Start Regional Painting.cmd** from that directory. The launcher keeps presets, settings and WebView2 data in the adjacent **data_dir** folder. Complete the setup wizard in this copy, or open a copy of a multicolor 3MF with its project presets. Use the SHA-256 sidecar to verify your download with PowerShell's `Get-FileHash`.

## Printer connections

This build uses OrcaSlicer's standard printer connections. Select your printer and configure its supported host, address and credentials in this copy. Test the connection before sending a job. The portable profile starts separately from your installed copy. You can also slice and export a file without a network connection.

Extract each release into a fresh folder. An old offline test folder can contain a virtual printer marker and settings that disable communication. For isolated development tests, set `ORCA_VIRTUAL_H2C=1` for the test process only and use a separate test profile.

## Support Engineering

Slice an editable filament project and open **Support Engineering** in **Preview** to inspect support contacts and clearance. To try a local soluble fill, choose **Add PVA / Soluble Fill**, pick a compatible material and a cavity, then choose **Keep fill** and **Build fills and reslice**. Check the filament paths, water access and drainage. Removal estimates and sliced toolpaths cannot confirm physical removal or washout.

## Paint a region

1. On Prepare, select the object and open Color Painting. Choose a filament swatch. **Geometry selection** controls which original faces you can edit. **Color painting** contains the usual paint tools.
2. Enable **Regional painting**. **Automatic (visible on screen)** is selected. Paint immediately with the current brush. **Visible faces** counts editable original faces in the current camera view. Rotate, pan or zoom to update it. A brush stroke keeps the region it started with.
3. To draw your own region, choose **Manual selection**. Drag a rectangle across the viewport. **Visible only** selects face centers visible from this camera. **Through selection** also reaches faces behind them. Release to return to painting. Right-click during selection to cancel.
4. **Replace faces** uses only the new faces. **Add faces** keeps both sets. **Subtract faces** removes the covered faces. Choose **Select rectangle** for another gesture. **Previous region** switches between your last two regions. **Clear selection** leaves no editable faces. Read the count and percentage to check your result.
5. Choose how unselected geometry appears. **Lock** keeps its normal colors and blocks painting through it. **Dim** darkens it and keeps that protection. **Hide** removes it from display and picking, so you can reach a selected surface behind it.
6. Once the panel reads **Ready**, use the normal Sphere, Circle, Triangle, Height Range or Fill tool. Left-click or drag to paint. Shift + left-click erases. Gap Fill uses its area threshold and **Apply**. Remap filaments and Erase all operate inside the region. The normal paint shortcuts remain available.
7. **Focus selection** frames the region. **Full model** restores the whole-model view and editing. You can re-enable the saved region before closing Color Painting. Click **Done**, then save a 3MF to preserve filament assignments. The selection lasts for the current painting session. Slicing uses the complete model.

## Advanced selection

- **Draw lasso** and **Selection brush** use the same visibility and selection operations as the rectangle. Drag and release to resume painting. The brush diameter is measured in screen pixels.
- **Pick connected** follows mesh edges from a clicked face. Limit it by edge angle, distance from the picked point or the filament at each original face center. A distance of zero allows unlimited traversal within that part.
- **Selection box** uses world coordinates. Adjust center, size or rotation and click **Apply box**. **Height band** selects original face centers between two world Z heights. Click **Apply height band** to resume painting.
- **Expand one ring** and **Shrink one ring** move the selection boundary by one shared mesh edge. **Select all faces** and **Invert faces** edit the mask immediately.

**Painting diagnostics** shows stage timings and upload counts. **Log painting timings** writes a sample in this portable copy's log. Large projects can take several seconds to enter Color Painting, change display mode or finish a selection. The busy indicator reports ongoing processing. Use a separate copy of your project for experimental testing.

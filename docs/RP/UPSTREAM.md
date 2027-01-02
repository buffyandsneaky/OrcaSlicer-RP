# Description

**Proposed review series for OrcaSlicer maintainers** · [source snapshot](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/rp-preview-b6b31a52) · [measurements](ENGINEERING.md)

Thank you for the existing painting, slicing and printer infrastructure. These changes grew from a user trying to paint a small detail on a dense object and remove support from deep recesses. The snapshot integrates several independent changes. For upstream consideration, please review them separately.

1. **Painter eligibility and responsiveness.** Separate a viewport or manually selected face mask from the stored mesh. Keep selection optional, reuse unchanged buffers and test ordinary painting with the feature disabled. Expose the soluble-slot reservation only in combination with the project binding.
2. **Support review and sacrificial parts.** Review the read-only removal estimator first. Then consider the project metadata, generated-volume ownership, stale-slice invalidation, material routing and water test together. Existing user modifiers must survive regeneration and repeated project changes. A saved project alone cannot prove deposition.
3. **Performance work.** Review file I/O and dense geometry independently of Preview allocation, then inspect bounded preparation ahead of ordered G-code operations. Request command-equivalence evidence on matched revisions for each performance-only patch. Keep intentional output changes separate.
4. **Correctness.** Review island-bounded lightning infill, time-independent support selection and the U1 tool-change sequence. Relate the last case to [issue 11703](https://github.com/OrcaSlicer/OrcaSlicer/issues/11703) and [PR 15441](https://github.com/OrcaSlicer/OrcaSlicer/pull/15441), keeping the by-object lift and ceiling tests separate. Do not relax rejection checks to simplify comparisons.

# Screenshots/Recordings/Graphs

[Illustrated workflows and actual grouping dialog](GUIDE.md) · [Stock comparison figures](ENGINEERING.md) · [Raw comparison rows](measurements.csv)

## Tests

Windows x64, H2C project copies, controlled CPU affinity and local storage. Check full and restricted strokes, Undo and reopening. Reserve slot 4, try a later number and 4, then test remap and pre-slice grouping. Inspect positive deposited paths inside each soluble brush shape. See [steps and test archive](TESTING.md). The palette and manual workflow were exercised on the release builds. Historical CPU comparisons used earlier revisions. See `tests/libslic3r/test_soluble_brush.cpp` and `tests/fff_print/test_support_removal.cpp`. Changed-line clang-tidy passed in the final palette review.

**Open verification.** Repeat against the upstream target commit, collect platform-specific before and after captures, and qualify firmware and physical output. The historical slowdown on the small PaintedControl job predates improvements to preset caching and lookup. A later RP-only test showed a shorter time. A [matched comparison with stock](ENGINEERING.md#reading-the-results) remains open for this release. Earlier Moonwalk runs used more memory than stock. U1 tool-change checks cover generated commands only. This text is a review proposal. No upstream pull request has been filed.

[How to Download Pull Requests Artifacts for Testing](https://www.orcaslicer.com/wiki/how_to_download_pr_artifacts)

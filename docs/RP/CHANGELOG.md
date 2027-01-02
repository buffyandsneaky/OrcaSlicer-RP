# OrcaSlicer-RP · cumulative change history

Engineering IDs refer to the development history. The public snapshot is a consolidated source release of b6b31a52 with private evaluation records excluded. [Current release](RELEASE.md) · [Source](https://github.com/buffyandsneaky/OrcaSlicer-RP/tree/rp-preview-b6b31a52)

| Area | Engineering IDs | Effect |
| --- | --- | --- |
| Regional painting | c547c199, b944366a, 12815f65, 74e9c2ac | Retained buffers, single application of smart-fill components and automatic visibility tests |
| Dense files and slicing | 0c773e2d, c36fc792, 0d188b8e, 6a705d88 | Centered hull reuse, bounded 3MF blocks, parallel topology and paint reuse |
| Memory and lifetime | 00a843fc, 4125af64, 9d548b20, 5fd5e7cc | Bound analysis memory, guard shutdown callbacks and dialogs, reduce late Preview allocations |
| Presets | ba80acf8, 971d9b7d | Package vendor caches and reuse validated indexes |
| Intentional output differences | db434ac3, ee35c3b4, 9b4e5cd2, 93e6a0dd | Correct Dobby lightning fill, deterministic tree overhangs, sequential tool state and rack assignment |
| Validation and travel | 18696e69, a96e605d, 086c9f53 | Protect explicit CLI destinations and correct U1 Z targets and existing lift credit |
| Support Engineering | 44367946, 1bf65ed5, 1058e9f2, b8a3ddd1, a8a2483a, 5def9739 | Camera handling, connected water access, independent interface, constrained suggestions and four manual tools |
| Current palette | b6b31a52 | Exclude the reserved color from shortcuts, remapping and gap fill while preserving existing IDs |

## Changes that can affect G-code

Layer order on later sequential objects can depend on the filament already loaded. Support overhangs no longer depend on time limits. Infill sampling, hotend choices and safe Z transitions may alter commands. An experimental change that contradicted the expected grouping rule was reverted at 6d2285c3.

Both applications preserve validation and keep unaccepted explicit CLI output separate from an existing valid destination. [Evidence and exceptions](ENGINEERING.md).

## Native desktop builds

The Windows tag stays fixed. The Linux and macOS build line removes a redundant C++ capture in the G-code reader, uses C++17 references for existing painted faces and vertices, and makes the Support Engineering window flag precedence explicit. The same state is read and moved in the same order. See the [portability changes](https://github.com/buffyandsneaky/OrcaSlicer-RP/compare/rp-preview-b6b31a52...4d6ccf974ef93f59756ec942422e64ead9327bc1). Platform availability and verification are listed on the release.

On platforms where file clocks use wide timestamps, the [vendor revision key](https://github.com/buffyandsneaky/OrcaSlicer-RP/commit/97228707be5a96d29575b8396710d67604f370ae) now stores whole seconds separately from fractional ticks. This preserves the distinction between edits within a second without narrowing the entire timestamp. The change was required by the macOS compiler.

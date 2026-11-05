# Changelog

## [1.25.0] — 2026-11-04

### Added

- Save As (`Ctrl+Shift+S`) with an in-overlay PNG chooser and atomic saving; cancellation preserves the draft.
- A scrollable shortcuts card, completely hidden with `?` or Close, with visibility remembered between launches.
- Autosave on completed editor outputs and a private five-capture history (`Ctrl+H`), restoring current layers with a fresh undo session. Re-output updates the same recent entry. Autosave/history can be disabled independently in `nirisnap/config.ini`.
- Seven-second idle previews after editor output. Hover pauses expiry; dragging or the pin control keeps them. Explicit pins start permanent. Folder/path/drag controls use durable saved PNGs.
- Optional `--notify` Open/Edit actions using standard desktop notifications, with saved-PNG fallback when editable history has expired.

### Fixed

- Preserve native pixels in unannotated fractional-scale exports without a backdrop; mismatched-density normalization and secure redaction remain intact.
- Bound encoded clipboard image transfers at 256 MiB while reading; terminate oversized transfers and try the next offered format.
- Reclaim stale locks naming a live same-executable process without terminating it. Unverifiable file-lock probes neither signal the process nor unlink the lock.
- Reopen a preview/pin on its current monitor, without changing image dimensions.
- Initialize selection crosshairs and window hover on pointer entry, before the first movement.
- Ignore late capture/OCR completions after Escape and drain background work before Qt shutdown; keep shortcuts from stealing filename input or covering toolbar controls.
- Validate private-history density metadata within 1–4×; unusual trusted capture densities are retained as flattened images.

### Privacy and compatibility

- Keep the **editor-first** workflow. Explicit quick `--copy` remains copy-only, without autosave/history. Quick Save/Both skips previews; explicit pins remain permanent unless unpinned.
- Recent documents containing redactions are **flattened**; no underlying source, editable layers, or pre-redaction undo data is retained in that entry. Other entries omit unselected monitor pixels and compositor metadata. User-only history is not encryption or secure erasure; saved PNGs and older unredacted captures remain separate.
- Review upstream through [`008a3d1`](https://github.com/omacom/omasnap/commit/008a3d1ecb8c67b6709ff2fbcd6da1290b2944ee), tag v1.25.0, including changes released after v1.21.0 but already present in the previous maintenance baseline. Version alignment is **not full upstream parity**.
- Do not import region aspect presets, transparent-band insertion, Omarchy theming, scrolling capture, growing canvases, or upstream's immediate-copy default. Preserve Niri JSON IPC, native asynchronous window capture without monitor-crop fallback, custom cutout/Open, secure redaction, layer-shell pins, and the Noctalia v5 allowlisted launcher.
- The upstream zero-width IME-caret bug does not apply to Nirisnap's standard QLineEdit. External images still ignore adjacent JSON and logical-size tags; private history is loaded only through validated recent IDs.

### Verification

- Release build, both Qt offscreen smoke suites, all 22 Python contract tests, Noctalia plugin lint, installer preflight, and staged installation checks passed. Clang-tidy completed with advisory warnings; clazy was unavailable locally.
- The maintainer tested the installed build and approved release. Automated checks do not replace live mixed-DPI, file-manager, notification-server, or IME testing.
- Arch Linux CI now runs the output/editor/preview workflow smoke suite before packaging the release artifact.

## [1.21.0] — 2026-10-11

### Breaking change: Noctalia v5 migration

> [!WARNING]
> The bundled Noctalia launcher now requires **Noctalia v5, plugin API 24 or later** (v5.0.0-beta.9+). The v4 QML plugin has been replaced with Luau and **will not work on Noctalia v4**. Existing v4 widget placement and settings are not automatically migrated.

- Upgrade Noctalia before enabling the new plugin. If you need the bundled v4 plugin, stay on [Nirisnap v0.3.0](https://github.com/itc-steve/nirisnap/releases/tag/v0.3.0) until you migrate.
- Follow the [v5 installation and discovery instructions](https://github.com/itc-steve/nirisnap/blob/v1.21.0/README.md#install-on-cachyos-niri--noctalia). Register the plugin through **one** discovery method, reload Noctalia, and enable `itc-steve/nirisnap`.
- Add `itc-steve/nirisnap:capture` to the bar and reselect your capture mode, output mode, and icon color in the plugin settings. Remove any obsolete v4 widget entry through the shell's settings.
- The native Nirisnap executable and direct Niri keybind remain independent of Noctalia. The installer does not edit Niri/Noctalia configuration or migrate settings, and still refuses to overwrite an existing installation; see the README's existing-install guidance for plugin discovery.

### Version alignment

The jump from **0.3.0 to 1.21.0 is intentional**: the native application version now records this maintenance pass against Omasnap's 1.21.0 release line. Upstream was reviewed through [`6771b19`](https://github.com/omacom/omasnap/commit/6771b19de8bcead2b17c16b49f1a8a97445dd8e3). This is **not full upstream feature parity** or a bulk merge. The separately versioned Noctalia plugin is `2.0.0` for its v5 migration.

### Fixed

- Capture monitor pixels before showing the overlay, preventing self-capture of its dim layer. A second invocation cancels pending monitor capture; Escape closes the visible overlay.
- Round cutout strip boundaries outward to native pixels, including fractional-scale captures, while preserving secure redaction, alpha, and undo/redo.
- Prioritize selected spotlight handles and allow existing selected layers to be moved/resized outside the image without jumping on first movement. New annotations still cannot start outside the image.
- Ignore stale Ctrl/Shift modifiers left over from the launch shortcut until a fresh key event.
- Preserve the previous tool and layer selection after eyedropper sampling.
- Keep the source image anchored during crop drags, then refit on release.
- Match backdrop preview margins, rounded corners, and shadows to exported images without changing native export pixels.
- Limit Tesseract to one OpenMP thread in its child process only, preserving OCR language validation and the parent environment.
- Support absolute `BUILD_DIR` paths in the smoke target.

### Verification and compatibility

- Expanded synthetic startup, interaction, cutout, redaction, OCR, crop, and backdrop regression coverage; smoke notifications no longer reach the live desktop.
- Run binary-dependent contract tests after compilation in CI rather than silently skipping them on a clean checkout.
- Preserve Niri JSON IPC, asynchronous native window capture with no monitor-crop fallback, layer-shell pins, custom cutout/Open-in-default-app behavior, immediate Escape, and private runtime recovery.
- No persistent recent-capture shelf, default autosave, Hyprland integration, or replacement pin behavior is enabled.
- Build, expanded Qt smoke, 18 Python tests, Noctalia plugin lint, installer preflight, and staged installation were verified. Maintainer confirmed live capture/cancellation, cutout/undo, and crop/backdrop/Open flows. Clang-tidy completed with advisory warnings; clazy was unavailable locally.

[1.25.0]: https://github.com/itc-steve/nirisnap/compare/v1.21.0...v1.25.0
[1.21.0]: https://github.com/itc-steve/nirisnap/compare/v0.3.0...v1.21.0

# Nirisnap 1.25 integration plan

## Scope approved by the maintainer

Review Omasnap v1.21.0–v1.25.0 (target `008a3d1ecb8c67b6709ff2fbcd6da1290b2944ee`), including fixes missed by the previous `6771b19` review. Version alignment is not full feature parity.

Selected features: Save As, a hideable shortcuts card, reveal-in-folder, autosave and five recent editable captures, Open/Edit notification actions, and seven-second previews. Keep **editor first**: select, annotate, then output. Explicit pins remain permanent. Explicit CLI `--copy` remains copy-only. **Flatten history containing redactions** so it never retains underlying original pixels or pre-redaction undo states. Exported PNGs always retain secure redaction.

Not selected: aspect presets, transparent-band insertion, Omarchy theme integration, scrolling capture, or growing canvases. Keep Niri JSON IPC, asynchronous native window captures without desktop-crop fallback, custom cutout/Open, and Noctalia's allowlisted launcher.

## Implementation slices

1. Shared native-pixel and bounded clipboard fixes, with synthetic regression cases.
2. Stale same-executable PID lock protection, tested with isolated child processes.
3. Private latest-five history and output helpers: atomic PNG output, validated documents, redacted-history flattening, retention and cleanup. Durable saved exports are never deleted when previews expire or history is pruned. Reopening a recent capture restores current layers; starts a new undo session.
4. Editor Save As, autosave/history integration, recent capture access, shortcuts card, and pointer-entry fix. Cancel/failure keeps editor available; closing while a save is pending must not resurrect it.
5. Preview/pin lifetime and controls: seven seconds of idle time, pause on hover/actions, keep on dragging or explicit pin, reveal durable PNG, edit on the current monitor.
6. CLI integration and standard desktop notification actions. Fixed argv only, no shell commands, no daemon. Keep copy-only behavior and fail-closed validation.
7. Version/docs, independent review, full release checks, staged install inspection.

## Architecture and privacy boundaries

Use existing Qt 6 Widgets/Concurrent/platform code. New files only for shared document/output code when needed by editor, CLI and pins. No external library. Keep saved PNGs separate from user-only recent editable documents. Persist only the current document state (not pre-cutout or pre-redaction undo buffers). Never interpret unrelated adjacent JSON as a Nirisnap document. Validate recent IDs and document fields; reject malformed or unsupported records. Handle failure before retiring an editor or its output.

Tests use synthetic images and fake executables/session services, isolated runtime/config/data directories, and no real desktop screenshots or clipboard contents. No installer/config mutations, tags, pushes, or release publication in this task.

## Verification

Each behavior slice gets a failing regression before its fix where practical. Reuse Qt offscreen smoke and Python unittest conventions; add narrow tests for new shared modules. Run changed behavior checks after each slice, not unchanged successful tests repeatedly.

Final gates: `make check`, `./packaging/install-local.sh --check`, `cmake --install build --prefix <temporary staging directory>`, inspect binary version and installed binary/desktop/licenses/plugin/keybinds. Report missing analyzers and untested live multi-output Wayland, file-manager, notification, and IME behavior rather than claiming simulated coverage proves them.

## Coding convention

```cpp
QString error;
if (!saveTemporarySnapshot(image, path, error)) {
  setStatus(error);
  return;
}
```

Follow existing error-return, explicit QString, and separate argv conventions. Preserve `LICENSE` and `assets/OFL.txt`. Do not move existing capture/redaction logic into a replacement architecture.

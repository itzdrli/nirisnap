# Frozen 1.25 workflow contract

`src/output.hpp` is the shared interface. Parent owns it; implementation workers must not change it without a handoff. This document supersedes the exploratory design artifact.

## Settings and data

- INI: `$XDG_CONFIG_HOME/nirisnap/config.ini` (default `~/.config/nirisnap/config.ini`). `[output] autosave=true`, `[history] enabled=true`, `[editor] showShortcuts=true`; absence defaults to true. Only settings, never screenshot data.
- History: `$XDG_DATA_HOME/nirisnap/history`, current-user 0700; self-contained, schema-versioned records 0600, IDs exactly 32 lower-case hex digits. At most latest five entries; re-output with document.recentId replaces that entry and refreshes timestamp, not a duplicate. Prune only own records, never saved exports. Include a clear-history action.
- Store current layers/selection/background only, not undo/redo, window lists/titles, monitor names or original paths. Mask source pixels outside capturePixelSelection transparent, preserving original coordinate density for exact fractional crop rendering.
- If any current layer is Redaction, persist ONLY final flattened output, background None, no annotations/undo. Cutout is already flattened. Reopening starts a fresh undo session. Reject malformed records, unsupported schema, invalid enum/numeric fields, excessive counts/sizes, symlinks and path-traversal IDs. No sidecars beside external images.

## Output

`completeCapture` runs off the GUI thread, snapshots document by value, renders once. CopyOnly bypasses all autosave/history/preview regardless of settings. Explicit Save/Both/Open or nonempty Save As path always saves; UI Copy and Pin save if autosave enabled. All except CopyOnly retain history if enabled. Explicit Pin launches a permanent pin, other editor outputs use selected feedback. Open launches external viewer and does not additionally preview. UI Copy label/tooltip discloses autosave when enabled. Quick CLI Save/Both uses feedback None (or Notification with --notify), never Preview.

Write PNG atomically with QSaveFile, owner-only permissions, no direct-write fallback. For default naming reuse existing temporarySnapshotPath/saveTemporarySnapshot/moveSnapshotToScreenshots policy where safe; don't collide with the editor's live working snapshot (use a unique pin-style runtime path for backend intermediates). For Save As require absolute PNG destination, do not alter draft on cancel/non-PNG. Preserve successful export if later clipboard/history/launcher fails and report its path. Primary output error keeps editor open. Ancillary history/feedback error is a warning; never pretend unsaved layers were retained. Continued editing must never overwrite an already exported PNG implicitly.

Autosave disabled: UI Copy may retain history separately, preview gets its own owned pin-* runtime PNG, not editor snapshot. Reveal/path/drag must materialize a durable saved PNG before exposing a runtime preview to other apps. Explicit CLI CopyOnly retains no history.

## Process protocol (fixed argv, no shell)

- `--pin PATH [--recent-id ID] [--handoff-monitor NAME]`: permanent pin.
- `--preview PATH [--recent-id ID] [--handoff-monitor NAME]`: seven-second idle preview.
- `--notify-capture PATH [--recent-id ID] [--handoff-monitor NAME]`: bounded notification helper; empty path is disallowed, only durable files use action notifications.
- `--recent ID [--handoff-monitor NAME] [--notify]`: edit retained document.
- `--file PATH [--handoff-monitor NAME] [--notify]`: existing file input.
- `--notify` on normal capture/edit/quick save routes changes completion feedback from Preview to Notification; on quick CopyOnly still plain copy notice.
- Internal options hidden from help. Validate target combinations/nonempty args before any capture/side effects. Helper and pin/preview routes bypass capture and overlay lock. Missing monitor falls back to primary without changing source scale. Only --recent parses internal documents; foreign adjacent JSON remains ignored.
- Preview/pin Edit loads recent ID if available; if pruned, falls back to its flattened image. Monitor name comes from actual widget.screen(), not stale capture metadata. Launch args are separate QStringList elements.
- Notifications: notify-send --expire-time 7000 --wait --action=open=Open --action=edit=Edit --icon PATH MESSAGE. Same executable helper waits at most 60 seconds, accepts only exact open/edit stdout; no shell evaluation. Missing recent falls back to --file PATH. xdg-open children must not inherit QT_WAYLAND_SHELL_INTEGRATION. With no durable export send plain notification, not invalid Open action.

## Editor interface and UI

Editor worker adds `CaptureDocument currentDocument() const`, `void restoreDocument(const CaptureDocument &)`, `void setOutputFeedback(OutputFeedback)`. currentDocument includes actual widget screen name only for immediate handoff (not persisted). restore drains any initial snapshot, resets document/edit caches/marker counter, starts a fresh undo session and schedules a new runtime snapshot; no auto-output on restore.

Save As: Ctrl+Shift+S, PNG chooser embedded as child QWidget inside layer-shell overlay (no Niri rules or independent tiled window). Use Qt widgets, centered and bounded to available space, keyboard-operable. Cancel preserves draft. Reject while drawing; accept current text only after valid destination. Escape still closes editor immediately; async completions cannot resurrect closed editor. Shared output worker path for Save/Copy/Both/Open/Pin/Save As, not six independent save implementations.

Shortcuts card: visible by default, `?` toggles, close hides completely and persists; keyboard accessible, readable/scrollable on small surfaces. Recent list: accessible Qt child widget/list, timestamps and Open/Clear controls, no need thumbnails. Keep Space's existing region/window toggle; use Ctrl+H to show recent captures. A current editor must not silently lose an unfinished document when browsing.

## Pin interface

Pin worker defines `struct PinOptions { int timeoutMs = 0; QString recentId; QString monitorName; };` and `int runPinnedCapture(const QString &, const PinOptions & = {});` in pin.hpp. Parent handles parser.

Preview idle timeout 7000ms; pause while hovered or action/drag unfinished, reset idle countdown after activity. Dragging keeps it permanent. Pin button/Ctrl+P/hovered T toggles kept state. Explicit --pin starts permanent. Persistent pins never expire unless explicitly unpinned. All controls remain usable at 250px width; add tooltips/accessibility through Qt controls if practical. Reveal opens containing folder (no promise of highlighting file), uses durable saved path; copy full resolution. Expiry never deletes exports/history. Existing PinSnapshotFile only owns matching runtime pin-* names.

## Tests/build ownership

Each implementation worker adds dedicated tests, not shared editor-smoke.cpp or CMake/Makefile. Parent registers targets and links output.cpp into main/smoke. Fake subprocesses and isolated XDG directories only. Shared legacy smoke needs early interception of --pin/--preview/--notify-capture to avoid recursive self-launch; parent owns after capture-fix worker releases it. Do not send real notifications, access real clipboard, or read private images. Live Wayland multi-monitor/desktop actions remain explicit manual verification.

## Finished-review clarifications

- Feedback `None` means no preview/action helper; preserve the existing plain saved/copied notice. CopyOnly always uses a plain notice without retaining pixels.
- Notification argv also includes `--app-name nirisnap`. Unrecognized action output is ignored without dispatch and returns diagnostic exit 1; only exact `open`/`edit` (optionally newline-terminated) dispatches.
- Relative `NIRISNAP_SCREENSHOT_DIR` remains supported and resolves against cwd; explicit Save As still requires an absolute PNG path.
- Runtime intermediates use positive pin indices so existing `PinSnapshotFile` cleanup owns them.
- History metadata density/scale is bounded to 1–4×. Trusted captures outside those bounds are retained flattened; live capture scale is not reinterpreted.
- Every asynchronous completion respects editor closure. Destruction drains all workers without processing GUI events; the shortcuts card sits below the toolbar and does not intercept filename text.

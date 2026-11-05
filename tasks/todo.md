# Nirisnap 1.25 checklist

- [x] Compare upstream releases and commits; classify features, fixes, absent subsystems.
- [x] Confirm requested features, editor-first workflow, and flattened redacted history.
- [x] Preserve unedited native pixels; cap clipboard transfer with MIME fallback. Verify offscreen regressions.
- [x] Protect stale same-name PID locks. Verify synthetic holder/bystander tests.
- [x] Implement private five-entry history, atomic output, settings, and redaction-safe persistence. Verify round trips, malformed records, permissions, pruning, and failures.
- [x] Add Save As, shortcuts and recent UI; integrate output; fix pointer entry. Verify offscreen interactions, filename input, cancellation, and late OCR completion.
- [x] Add timed preview controls, reveal, monitor handoff. Verify expiry, hover, keep/unpin, drag-to-keep, durable export preservation, and Edit argv.
- [x] Integrate CLI and notification actions without shell parsing. Verify usage errors, fake notification actions, and copy-only retention.
- [x] Update CMake version to 1.25.0 and document scope/privacy/controls in README and CHANGELOG.
- [x] Independent finished-code review and resolve findings.
- [x] Run check components, installer preflight, and inspect staged installation; report live checks not run.

## Verification — 2026-11-04

- Release build and both Qt offscreen smoke executables passed. Workflow tests include private history, redaction flattening, 1–4× metadata validation, actual helper dispatch, owned runtime-image cleanup, embedded Save As, shortcuts, recents, async close, and preview lifecycle.
- All 22 Python contract tests passed, including Noctalia launcher contracts, startup cancellation, installer safety, CLI validation, and notification argv/environment isolation.
- Noctalia plugin lint: zero errors/warnings. Full clang-tidy completed with advisory warnings; after final changes, all six changed implementation/test translation units were checked again. No analyzer errors. Clazy is unavailable.
- Final `make check` reused the unchanged successful plugin check and the known unavailable Qt analyzer (`MAKE='make -o plugin-lint -o qt-lint'`); the lint source list covered files changed since the prior full lint. Contracts and both smoke suites ran on the final binary.
- Installer `--check` passed with temporary `NIRISNAP_PREFIX` and `XDG_DATA_HOME`. The default live prefix correctly refused an existing installation; nothing there was overwritten.
- Staged CMake installation inspected: binary reports `nirisnap 1.25.0` and matches the final build; desktop entry, both unchanged licenses, Noctalia v5 plugin/translations, and optional Niri keybind snippet are present.
- `git diff --check` passed. No live desktop configuration changes or real screenshot/clipboard reads were needed.
- At the maintainer's request, installed the tested 1.25.0 build into the existing user prefix, preserved the previous binary for rollback, and verified the installed binary. The maintainer tested it and approved publication.
- Added the new workflow smoke executable to the Arch Linux CI/release gate. Release publication uses the v1.25.0 tag and the 1.25.0 section of `CHANGELOG.md`.

## Explicitly not checked

Automated checks did not exercise live Niri/layer-shell interactions, mixed-DPI multi-monitor handoff, file-manager reveal/file drag, notification-server action support, or IME behavior. The maintainer reported that the installed build looks good, without specifying coverage of those scenarios. Offscreen Qt checks do not establish compositor behavior.

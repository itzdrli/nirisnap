# Nirisnap (DMS & Windows-UX Fork)

Native Wayland screenshot, lightweight annotation, in-place pin, and offline CJK+English OCR overlay for **Niri** and **Dux Modular Shell (DMS)** (with upstream Noctalia v5 compatibility preserved).

> [!NOTE]
> **Upstream & Fork Attribution / 上游来源与版权说明**
>
> This repository is a fork of **[itc-steve/nirisnap](https://github.com/itc-steve/nirisnap)** (branched from `v1.21.0`, commit `5dbe7f6`), which itself is adapted from **[Tobi Lütke's Omasnap](https://github.com/omacom/omasnap)** under the **MIT License**.
>
> 本仓库基于 **[itc-steve/nirisnap](https://github.com/itc-steve/nirisnap)**（`v1.21.0`）二次开发，原项目源自 **[Tobi Lütke 的 Omasnap](https://github.com/omacom/omasnap)**，遵循 **MIT License** 开源协议。所有上游原始版权与字体许可均完整保留于 [`LICENSE`](LICENSE) 与 [`assets/OFL.txt`](assets/OFL.txt)。

---

## What's New in This Fork / 本分支核心改进

Designed for fast, frictionless daily screenshots on **Niri + DMS**, modeled after Windows screenshot muscle memory (Snipaste / PixPin / WeChat):

- **In-Place Selection & Floating Toolbar (原地框选，绝不跳屏)**
  - Releasing a region keeps the selection **1:1 in-place** on the live dimmed desktop with native physical-pixel sharpness (zero center-jumping or preview downsampling blur).
  - Compact DMS-themed floating toolbar anchors right below the selection box (auto-flips above near the bottom edge, or floats inside bottom-right for fullscreen).
  - Live pixel magnifier loupe with coordinates & `#RRGGBB` color sampling (`C` copies HEX color during selection).
  - Auto-hover detection highlights Niri windows and open DMS popouts/modals/islands without needing `Space`; single-click locks the region, dragging overrides with freeform selection.
  - Drag inside empty selection to move the box, drag any edge/corner to resize, or press arrow keys (`↑↓←→`) for `1px` nudging (`Shift + Arrow` for `10px`).

- **Copy-First Windows Muscle Memory (复制优先的顺手交互)**
  - `Enter` / **Double-click inside selection** / `✓` button: **copy PNG to clipboard and exit** without cluttering `~/Pictures/Screenshots`.
  - `Ctrl+S` / Save button: save full-resolution PNG to disk (`Shift+Enter` copies & saves).
  - **Right-click step-back**: cancels active stroke → exits drawing tool → clears selection back to re-selecting → closes overlay.

- **Clean Essential Annotations & Soft Blur Redaction (基础标注 + 柔和模糊打码)**
  - Focused toolbar: **Rectangle (`R`)**, **Arrow (`A`)**, **Line (`L`)**, **Freehand (`F`)**, **Text (`T`)**, **Numbered marker (`M`)**, **Redact (`D`)**, **Undo / Redo**, **1-Click OCR (`O`)**, **In-Place Pin (`P`)**, **Save**, **Close**, **Copy**. Highlighter, spotlight, cut out, backdrop, partial OCR and save-and-open live in the `⋯` menu.
  - The second bar follows the active tool, or the selected annotation: click an existing shape to change its color, size or style, or remove it.
  - **Soft Gaussian Frosted Blur** is the default redaction style, with both **Rect Blur** and **Antialiased Brush Blur**, plus optional **Pixel Mosaic** and **Solid Black** in the sub-bar.
  - Clean system/DMS sans-serif font for crisp Chinese + English text annotations.
  - **In-place borderless Pin (`P`)**: pins the capture at its exact original screen coordinates, with mouse-wheel scaling, `Shift/Ctrl + Wheel` opacity adjustment, and double-click / right-click to close.

- **Offline Chinese + English OCR (离线高精度中英 OCR)**
  - Automatically uses **RapidOCR** (`rapidocr-onnxruntime`, PP-OCRv4 ONNX) when installed in `~/.local/share/nirisnap/ocr-venv`, reading PNGs from stdin with zero temp files and smart CJK/ASCII line merging.
  - Transparently falls back to **Tesseract** (with fixed `chi_sim+eng` language validation & auto-detection).
  - Press `O` (or click the OCR toolbar button) to recognize the entire selection and copy to clipboard in one step, or run `nirisnap --ocr` directly.

- **First-Class DMS (`dux-shell`) Integration (原生兼容 DMS)**
  - **Live Theme & Typography Sync**: reads `~/.cache/dms/dms-colors.json` and `dms-typography.json` so accents, surfaces, borders, and fonts match your active DMS Material 3 / Matugen theme. Corner radii follow the DMS corner setting in `~/.config/DankMaterialShell/settings.json`.
  - **Popout-Freeze Handshake**: automatically invokes `dms ipc call screenshot begin/getSurfaces/end` so open DMS popouts, Control Center, and DankIsland stay open and snap-selectable during capture.
  - **Native DMS Composite Plugin**: bundled in [`plugin/dms/nirisnap`](plugin/dms/nirisnap) with DankBar widget, quick-capture popout menu, Control Center tile, Settings page, and `dms ipc call nirisnap <region|ocr|window|fullscreen|clipboard|quickCopy>`.

---

## Build & Install / 编译与安装

### Dependencies (Arch / CachyOS)

```bash
sudo pacman -S --needed base-devel cmake ninja pkgconf qt6-base layer-shell-qt \
  grim wl-clipboard tesseract tesseract-data-eng libnotify
```

### Build, Test, and Install to `~/.local`

```bash
git clone https://github.com/itzdrli/nirisnap.git
cd nirisnap
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build --parallel
QT_QPA_PLATFORM=offscreen ./build/nirisnap-smoke build/nirisnap-smoke-output
python3 -m unittest discover -s tests -p 'test_*.py' -v
cmake --install build --prefix "$HOME/.local"
```

### Optional: High-Accuracy Offline Chinese + English OCR (RapidOCR)

Recommended for Chinese / mixed CJK+English / dark-mode UI screenshots (requires [`uv`](https://docs.astral.sh/uv/)):

```bash
uv venv --python /usr/bin/python3 "$HOME/.local/share/nirisnap/ocr-venv"
uv pip install --python "$HOME/.local/share/nirisnap/ocr-venv/bin/python" rapidocr-onnxruntime
```

Once installed, `nirisnap` automatically detects `~/.local/share/nirisnap/ocr-venv/bin/python` + `~/.local/share/nirisnap/nirisnap-ocr.py`. You can override the backend anytime with `NIRISNAP_OCR_BACKEND=rapidocr|tesseract|auto`.

### Enable the DMS Plugin / 启用 DMS 插件

Link the bundled DMS composite plugin into your DMS plugins directory:

```bash
mkdir -p "$HOME/.config/dms/plugins"
ln -sfn "$PWD/plugin/dms/nirisnap" "$HOME/.config/dms/plugins/nirisnap"
```

Then open **DMS Settings → Plugins**, enable **Nirisnap**, and optionally add it to DankBar or Control Center.

### Niri Keybinds / Niri 快捷键配置

In `~/.config/niri/cfg/keybinds.kdl`:

```kdl
CTRL+Shift+1 repeat=false hotkey-overlay-title="Screenshot: Nirisnap" { spawn "nirisnap" "--capture-region"; }
// Optional 1-step region OCR bind:
// CTRL+Shift+O repeat=false hotkey-overlay-title="OCR: Nirisnap" { spawn "nirisnap" "--ocr"; }
```

Validate with `niri validate`.

---

## Controls Quick Reference / 常用快捷键

| Input | Action |
|---|---|
| Drag / Click window | Select freeform region or snap to hovered window / DMS popout |
| `C` (while selecting) | Copy `#RRGGBB` pixel color under cursor and exit |
| `Ctrl+A` (while selecting) | Select full focused monitor |
| Drag inside selection / `↑↓←→` | Move selection box / 1px nudge (`Shift` for 10px, `Ctrl` resizes) |
| `Enter` / Double-click / `✓` | Copy PNG to clipboard and exit |
| `Ctrl+S` / Save button | Save PNG to `~/Pictures/Screenshots` (`Shift+Enter` copies & saves) |
| `Right-click` | Cancel drag → exit tool → clear selection → close overlay |
| `R` / `A` / `L` / `F` | Rectangle / Arrow / Line / Freehand (`Shift` snaps square / 45°) |
| `D` | Redact (cycles Rect Blur → Brush Blur → Mosaic → Solid) |
| `T` | Text annotation (double-click existing text to edit) |
| `M` / `H` / `S` / `X` | Numbered marker / Highlighter / Spotlight / Cut out a strip |
| `1`–`6` / `I` | Color presets / pick a color from the screen |
| `B` | Cycle backdrop |
| `O` | 1-click OCR entire selection to clipboard (`Shift+O` sub-region OCR) |
| `P` | Pin capture in-place on screen (`Wheel` resize, `Shift+Wheel` opacity) |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo |
| `F1` or `?` | Toggle compact shortcut cheat sheet |
| `Esc` | Close immediately |

---

## License & Attribution / 许可证与致谢

- **Core Code**: Licensed under the **MIT License** — see [`LICENSE`](LICENSE).
  - Upstream fork source: **[itc-steve/nirisnap](https://github.com/itc-steve/nirisnap)** (`v1.21.0`).
  - Original project: **[Tobi Lütke's Omasnap](https://github.com/omacom/omasnap)**.
- **Bundled Font**: `assets/Neucha.ttf` is distributed under the **SIL Open Font License 1.1** — see [`assets/OFL.txt`](assets/OFL.txt).
- **Optional OCR Engine**: [RapidOCR](https://github.com/RapidAI/RapidOCR) (`rapidocr-onnxruntime`, Apache-2.0) / PaddleOCR PP-OCRv4 models, installed separately by the user at runtime.
- **Inspiration**: [Snipaste](https://www.snipaste.com/), [PixPin](https://pixpinapp.com/), [Shottr](https://shottr.cc/), [Satty](https://github.com/Satty-org/Satty), and [Flameshot](https://github.com/flameshot-org/flameshot).

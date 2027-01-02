# Sholuna

**English** | [简体中文](README_zh.md)

**Pure C11 lossless screenshot, Pin-to-screen, vertical/horizontal scrolling capture, VAAPI GPU screen recorder, pure-C QR/barcode decoder, SQLite FTS5 OCR search, local VLM `Ask AI` copilot & visual diff suite for Linux X11.**

> Native open-source screenshot & floating Pin suite written from scratch in pure C for Linux X11 desktops.
>
> 从零编写的纯 C 原生 Linux X11 高清无损截图、贴图、纵/横向长截图、音画录屏、公式表格识别与图库工具。

---

## Why `Sholuna`?

- **~792 KB stripped native ELF binary** (`gcc -O3 -flto=auto -fno-plt -s`), **16 runtime AVX2 SIMD kernels**, **~17 MB anonymous heap** — **Moonlight Pearl (月光琉璃)** default frosted-light GTK3 + Cairo UI (blends seamlessly with Breeze Light titlebars) with live-reloadable **Midnight Frost Dark mode** switcher (`Preferences → 常规 → 外观主题`), zero Python, zero Electron, zero Qt runtime bloat.
- **Native X11 `XGrabKey` global hotkeys**: Built directly into `sholuna daemon` (no `xbindkeys` required), editable from Preferences → 快捷键 or `~/.config/sholuna/config.ini`, with optional fullscreen app/game guard (`_NET_WM_STATE_FULLSCREEN`).
- **Single Copy button, smart per-app X11 clipboard (`COPY_MODE_AUTO` + `INCR`)**: Inspects the pasting window's `WM_CLASS` / `_NET_WM_PID` on every `SelectionRequest`. Chat apps that re-compress bitmaps (WeChat / QQ / Feishu / DingTalk / wxwork) automatically receive **only** `text/uri-list` + `x-special/gnome-copied-files` (omitting `image/png`) so they send the **lossless `.png` file**; browsers, editors & other apps receive **bit-exact lossless `image/png`** (with ICCCM `INCR` chunked transfer for large 2× PNGs).
- **Bit-exact lossless capture**: Direct X11 `MIT-SHM` framebuffer capture encoded with `libpng` (8-bit RGB or un-premultiplied 32-bit RGBA with `sRGB` and `pHYs` DPI metadata), plus multi-format & true vector export (`PNG` / `SVG` / `JPEG` / `WebP` / `AVIF` / `BMP` / `PDF`) and non-destructive `.slna` annotation sidecars.

### Turbo Core (v5.3.0) — real `sholuna --bench` numbers (1920×1080, AVX2)

| Workload | Baseline | Optimized | Speedup |
| :--- | ---: | ---: | ---: |
| Visual Diff Heatmap (direct `simd_diff_row_bgra`, zero RGB24 copy) | 7.88 ms | 0.85 ms | **9.30×** |
| Longshot edge-mask + masked match + row SAD | 2.84 ms | 0.20 ms | **14.15×** |
| RGB24→Gray + DiffCount | 2.94 ms | 0.45 ms | **6.50×** |
| PNG encode 1080p (L6 vs L1 + AVX2 pack/SUB filter) | 11.90 ms | 2.22 ms | **5.36×** |
| QR adaptive threshold (`uint64_t`+div vs `uint32_t`+AVX2) | 4.82 ms | 1.08 ms | **4.44×** |
| X11 1080p capture (`XGetImage` vs persistent `MIT-SHM`) | 3.40 ms | 1.17 ms | **2.92×** |
| 2× Lanczos-3 upscale 960×540→1920×1080 (ST vs MT) | 9.24 ms | 4.15 ms | **2.23×** |
| Overlay dim + 3-pass box blur (scalar vs AVX2 Q16) | 17.48 ms | 12.27 ms | **1.42×** |

Other v5.3.0 internals: pre-rendered `bg_dim` veil + selection-level annotation cache (`annot_cache` with FNV-1a fingerprint) + cached Pango fonts in `overlay.c`, asynchronous UI element detection & QR decode off the GTK main loop, single-tile mosaic/blur brush rendering, spatial-bucket L-corner pairing with reusable 5-bit histogram scratch in `detect.c`, 128-slot LRU async thumbnail pool + 80 ms search debounce in `gallery.c`, cached SQLite prepared statements + `mmap_size`/`cache_size` PRAGMAs in `index.c`, and `capture_cleanup_shm()` on daemon shutdown.

---

## Features / 核心功能

| Module | Capabilities |
| :--- | :--- |
| **Native Global Hotkeys** | Built-in X11 `XGrabKey` daemon (`src/hotkey.c`), handles Lock/NumLock masks, conflict detection, live reload & optional fullscreen auto-disable (`_NET_WM_STATE_FULLSCREEN`) |
| **Hybrid Smart Capture** | MIT-SHM X11 root capture (~52ms launch), override-redirect `GTK_WINDOW_POPUP` + `XGrabKeyboard`, Z-order `_NET_CLIENT_LIST_STACKING` window detection with **`_GTK_FRAME_EXTENTS` CSD shadow trimming & `_NET_FRAME_EXTENTS` SSD frame metadata**, **window-edge / SSD-titlebar / blank-CSD-titlebar whole-window magnetic snap (`· 整窗`)**, **AT-SPI2 (`12ms` main-thread budget, depth ≤ 6) + pure-C pixel UI element fusion** (`src/detect.c`: XY-Cut, rounded/sharp geometric L-corners, filled contrast boxes & borderless toolbar micro-icon clusters), **custom capture shapes (`F`: Rect / RoundRect / Ellipse / Freehand Lasso)**, **preset sizes (`Shift+F`)**, double-click element instant copy, wheel & `[`/`]` parent/child stepping, `Tab` mode cycle, 8-handle resize, `W/A/S/D` 1px nudge, `R` repeat last region, delayed countdown, 5-frame snapshot ring (`,` / `.`) |
| **Magnifier, Color Picker & Smart Pixel Ruler** | Crosshair guide lines + **13×13** nearest-neighbor 12× pixel loupe (`Alt` toggles) with pixel grid & unclipped shortcut footer, live `HEX` / `RGB` / `HSL` (`Shift` cycles, `C` copies color, `Alt+C` copies coordinates), **Figma-style Smart Pixel Ruler (`D`)** with toolbar-aware z-order, 4-way edge rays, T-endcaps & two-point cyan caliper (`Δ(dx,dy) · L · θ° · ratio`) |
| **7-Format Export, `.slna`, Beautify & 2× Upscale** | `PNG` (`libpng`), **true vector `SVG` (`cairo-svg`)**, `JPEG` / `WebP` / `AVIF` / `BMP` (`gdk-pixbuf` + Glycin), single & multi-page `PDF` (`cairo-pdf`), filename template expansion; **non-destructive `.slna` sidecar re-editing** (`sholuna reedit <png>`, Gallery `↻ 重新编辑矢量标注`); **8 Beautify presets (`Shift+B` cycles, `B` toggles)** incl. rounded corners + 3-pass Gaussian shadow, gradient cards & **macOS window mockup (traffic lights + corner watermark)**; native separable **Lanczos-3 + unsharp mask** 2× crisp upscale (192 DPI) |
| **17+ Vector Annotations** | **Compact primary pearl pill toolbar (~678px)** + **2-column `···` More popover** (`进阶标注` / `AI 与效率`, glowing active indicator dot, full-pill pointer-notch tooltips, sliding hover pill & 60fps ease-out slide+fade animations), GUI button customization dialog (`Preferences → 截图与美化`, 64-bit mask) & contextual subbars (incl. Text `− / +` font-size steppers): Select/Move (`Ctrl+E`/`V`), Rect/Ellipse (`Shift+1`/`1`), Line (`Shift+2`/`2`), **Polyline**, Arrow (`Shift+3`/`3`), **Quadratic Bézier Curve Arrow (3 draggable handles)**, **dashed stroke & double-arrow styles**, Auto-Number ① (`Shift+4`/`4`), smooth Pen (`Shift+5`/`5`), Highlighter rect/brush (`Shift+6`/`6`), **5-level Mosaic/Blur (box + brush), regex Auto-Mosaic PII & VLM `AI脱敏`** (`Shift+7`/`7`), **rich styled Text** (font, size `−/+`, Bold, Italic, Outline, bg pill; `Shift+8`/`8`), **true partial stroke Eraser** (`Shift+9`/`9`), Spotlight (`Shift+0`/`0`), Magnifier Callout (`Shift+=`/`M`), **Overlay Custom Actions menu (`⚡` / `Shift+A`)**, `Ctrl+Z/Y`, `Ctrl+Shift+Z` Clear All, `Delete`/`BackSpace` |
| **Floating Pin (`贴图`) & Workspaces** | Alpha-preserving `ARGB32` pins (`10px` rounded corners), **direct OCR text selection & In-Pin `Ctrl+F` live OCR search bar** (true RGBA alpha-rounded HUD, amber/orange highlights, `Enter`/`Shift+Enter` cycle), **8px magnetic Pin-to-Pin & screen-edge snapping (`#22D3EE` guide lines, hold `Alt` to bypass)**, **Pin Groups** (`默认`/`参考`/`待办`/custom), **Persistent Pin Workspaces** (`ws-save` / `ws-load` / `ws-list` saving PNG + `.slna` + manifest), **19-tool alpha-rounded HUD edit bar with theme-aware swatch buttons & live active highlights**, **rounded grouped context menu** (`识别与 AI` / `图像变换与外观` / `多贴图与工作区`), **In-Pin Crop (`K`)**, **Merge Visible Pins** (H/V), **two-pin Visual Diff (`sholuna diff`)**, **animated GIF/WebP playback (`Space` pause/play)**, **UTF-8 Chinese Markdown Pango cards**, **Whiteboard Pin (`800×520`)**, configurable border hex/width, soft drop shadow (`Y`), wheel zoom (`10%–500%`), opacity, rotate/flip/grayscale/invert/brightness, lock, hide marks/others, click-through, Trash restore (`Ctrl+3`), **5 FPS live region mirror pin**, `Shift+Drag` lossless PNG drag-out |
| **Pure-C QR & 1D Barcode** | Zero external deps (`src/qr.c`): integral-image adaptive threshold, `1:1:3:1:1` finder detection, 8×8 homography, BCH(15,5) & BCH(18,6) decoding, **ISO/IEC 18004 QR Versions 1–40** with **GF(256) Reed-Solomon** ECC, plus **4-direction (0°/90°/180°/270°) 1D Code 128 (A/B/C), EAN-13 / UPC-A & Code 39**; unified detection banner + **QR generator** (`dlopen("libqrencode.so.4")`) |
| **Vertical & Horizontal Longshot** | **Runtime AVX2 SIMD** (`src/simd.c`) + hybrid 1:1 row-signature + 1/2-scale pyramid + texture `cmpMask` matcher (`ΔRGB > 6`), **Vertical & Horizontal scrolling** (`纵向`/`横向` HUD toggle, XTest wheel), static sidebar freeze, **dynamic mid-scroll sticky header guard**, right scrollbar cleanup, scroll-back auto-trim, **orientation-aware live preview strip**, **`surface_auto_trim_margins()`** & post-longshot **Crop / Split PNG / Multi-page PDF** dialog |
| **Area Screen Recorder (VAAPI GPU)** | Lossless multi-segment `.mkv` capture via `ffmpeg x11grab`, **VAAPI GPU H.264 hardware encoding** (`h264_vaapi` with auto-probe & `libx264` fallback), **pre-record countdown (`0s`/`3s`/`5s`)**, **hide/show cursor toggle**, **PipeWire/PulseAudio System Audio + Mic device selectors & mixing** (`amix`, AAC/FLAC), **Pause/Resume** (lossless `-f concat -c copy`), **Live Drawing overlay**, **Webcam PiP** (`/dev/video*`, auto-disabled when absent), XInput2 keystroke pill & click ripples, **post-record preview with start/end trim & spatial Crop**, exports **GIF**, **H.264 MP4**, **lossless RGB MP4**, **animated WebP**, or **APNG** |
| **Offline OCR, Ask AI, Formula, Table & Translate** | `tesseract chi_sim+eng` (`--oem 1 --dpi 300`) with dark-mode luminance inversion, adaptive ink scaling & TSV boxes; OpenAI-compatible Vision API (`src/ai_vision.c`) for **`Ask AI` Visual Copilot (`Ctrl+K`)** (5 presets, multi-turn chat, code-block extract, pin-as-Markdown), **`AI脱敏` semantic PII redaction** (catches CJK names + emails/phones mapped to OCR word boxes), **Formula Recognition** (**live Pango Unicode math preview** + pure-C `LaTeX` → `Typst` / `AsciiMath` / `MathML`), **Table Recognition** (Vision API + offline Tesseract TSV fallback → `GtkTreeView`, TSV/MD copy, `.csv` & pure-C `.xlsx` OpenXML ZIP via `zlib`, LibreOffice-verified), and **layout-aware AI Translate** (`Ctrl+Q`, median border sampling + binary-searched word-wrap font fitting) |
| **Visual Diff & Region Change Monitor** | **Visual Diff Comparator** (`src/diff.c`, `sholuna diff [imgA imgB]`): Swipe curtain / Onion skin / Heatmap modes with live pixel count, % change & cyan bbox stats, Copy/Pin; **Region Change Monitor** (`src/watch.c`, `sholuna watch`): click-through green border, dark pulsing HUD with live threshold spin, AVX2 `simd_diff_count_rgb24`, debounce auto-save & auto-OCR-index |
| **SQLite FTS5 Gallery, Actions & Moonlight Pearl UI** | **2-tab Visual History & Pin/Diff/Workspace Gallery** (`880×580`, floating pill tabs, **3-column `16px`-radius `.sholuna-card` grid**, **SQLite FTS5 trigram full-text OCR search** + short-query `LIKE` fallback, stars, tags, async background indexer, `重建索引`, `↻ 重新编辑矢量标注 (.slna)`, `Esc` close); **Custom Actions** (`~/.config/sholuna/actions.ini`, `{file}/{dir}/{w}/{h}` shell-quoted templates + GUI editor + Overlay `···` / `Shift+A`); **true RGBA alpha-rounded Recorder/Watch/Longshot/Pin HUDs** (soft drop shadows, monospace timer, coral-rose gradient Start button, dimmed disabled states), Ayatana AppIndicator tray menu, draggable `44×44` quick-capture ball, **Moonlight Pearl Light default + live-reloadable Midnight Frost Dark theme** (`10–18px` pill/squircle geometry, 60fps ease-out micro-animations with 0% idle CPU) & **7-tab card-grouped sidebar Preferences** (`sholuna prefs`, `840×620`, slide-up-down transitions, theme selector, emerald `✓` hotkey status badges) |

---

## Dependencies / 依赖安装

Runtime tools used on demand: `tesseract` (+ `chi_sim`/`eng` traineddata), `ffmpeg`, `ffprobe`, `curl`, `notify-send`, `xdg-open`, `pactl` (PipeWire/PulseAudio audio recording), and optional `libqrencode.so.4` (`qrencode` for QR generation & self-test #16).

### Fedora
```bash
sudo dnf install gcc make pkg-config \
  gtk3-devel cairo-devel pango-devel libpng-devel zlib-devel sqlite-devel \
  libX11-devel libXext-devel libXfixes-devel libXrandr-devel \
  libXcomposite-devel libXtst-devel libXi-devel \
  at-spi2-core-devel libayatana-appindicator-gtk3-devel \
  tesseract tesseract-langpack-chi_sim tesseract-langpack-eng \
  ffmpeg curl libnotify pulseaudio-utils qrencode-libs
```

### Ubuntu / Debian
```bash
sudo apt install build-essential pkg-config \
  libgtk-3-dev libcairo2-dev libpango1.0-dev libpng-dev zlib1g-dev libsqlite3-dev \
  libx11-dev libxext-dev libxfixes-dev libxrandr-dev \
  libxcomposite-dev libxtst-dev libxi-dev \
  libatspi2.0-dev libayatana-appindicator3-dev \
  tesseract-ocr tesseract-ocr-chi-sim tesseract-ocr-eng \
  ffmpeg curl libnotify-bin pulseaudio-utils libqrencode4
```

### Arch Linux
```bash
sudo pacman -S --needed base-devel pkgconf gtk3 cairo pango libpng zlib sqlite \
  libx11 libxext libxfixes libxrandr libxcomposite libxtst libxi \
  at-spi2-core libayatana-appindicator \
  tesseract tesseract-data-chi_sim tesseract-data-eng \
  ffmpeg curl libnotify libpulse qrencode
```

> Note: `cairo-svg` is bundled with `cairo-devel` / `libcairo2-dev` / `cairo`.

---

## Build, Test & Install / 构建、测试与安装

```bash
git clone https://github.com/KFCheems/Sholuna.git
cd Sholuna
make
make test       # Runs 30/30 built-in automated self-tests
make install    # Installs binary, icon & desktop entry to ~/.local
```

Start the background tray + native X11 hotkey + IPC daemon:
```bash
sholuna daemon
```

---

## CLI Usage & Default Hotkeys

```bash
sholuna daemon                 # Start background tray + X11 hotkey + IPC daemon
sholuna snip | snip-copy | delay [sec] | pin | restore-pin | pin-window
sholuna long | record | ocr | translate | ask | watch | color | ball
sholuna diff [imgA imgB] | reedit <png> | search <query>
sholuna ws-save <name> | ws-load <name> | ws-list
sholuna gallery | prefs | whiteboard | formula | table | qrgen | action <name>
sholuna close-pins | toggle-pins | toggle-hotkeys | unclickthrough | quit
sholuna full [--auto|--file|--image] [--2x] [--beautify] [--fmt ext] [output]
sholuna copy <path>            # Smart lossless copy (chat URI / app PNG)
sholuna copy-file <path>       # Serve lossless PNG file URI only
sholuna copy-image <path>      # Serve lossless PNG image bytes only
sholuna --bench                # Run built-in 1080p performance benchmark suite
sholuna --self-test            # Run automated verification suite (30/30)
sholuna --version
```

Default global hotkeys (grabbed natively by `sholuna daemon` via X11 `XGrabKey`; editable in Preferences → 快捷键):

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+1` | Interactive lossless screenshot (anti-compression default) |
| `Alt+1` | Delayed screenshot (default 3s) |
| `Ctrl+Alt+1` | Capture & immediately copy |
| `Ctrl+2` | Pin clipboard image / text / Markdown / HEX color card |
| `Ctrl+3` | Restore last closed pin |
| `Alt+2` | Close all unlocked pins (to restore trash) |
| `Ctrl+Shift+2` | Show / hide all floating pins |
| `Ctrl+Alt+O` | Area offline Chinese + English OCR |
| `Ctrl+Alt+G` | Area GIF / MP4 / WebP / APNG recorder |
| `Ctrl+Alt+Q` | AI screenshot translation (+ in-place pin) |

Inside capture overlay:
- **Tools**: `Ctrl+E`/`V` Select/Move, `Shift+1`/`1` Rect↔Ellipse, `Shift+2`/`2` Line, `Shift+3`/`3` Arrow, `Shift+4`/`4` Number, `Shift+5`/`5` Pen, `Shift+6`/`6` Highlighter, `Shift+7`/`7` Mosaic↔Blur, `Shift+8`/`8` Text, `Shift+9`/`9` Eraser, `Shift+0`/`0` Spotlight, `Shift+=`/`M` Magnifier (+ toolbar buttons for Polyline, Curve Arrow, Formula `Σ`, Table `田`).
- **Actions**: `L` Longshot, `G` Record, `Shift+C`/`O` OCR, `Ctrl+Q` AI Translate, `Ctrl+K` Ask AI Visual Copilot, `D` Figma Smart Pixel Ruler (when selected), `Q` QR/Barcode, `B` Beautify, `Shift+B` Cycle Beautify Preset, `Shift+A` Custom Actions Menu, `Tab`/`Ctrl+T` Pin, `Ctrl+S` Multi-format Save (incl. `.svg`), `Ctrl+Shift+S` Quick Save (+ `.slna` sidecar), `Ctrl+C`/`Enter` Copy, `Ctrl+Shift+C` Anti-compress file copy, `Ctrl+Alt+C` PNG image copy, `Ctrl+Z`/`Ctrl+Y`/`Ctrl+Shift+Z` Undo/Redo/Clear, `Space` Hide/Show toolbar, `Esc`/`Ctrl+W` Cancel.
- **Precision**: `F` Cycle capture shape (Rect/RoundRect/Ellipse/Lasso), `Shift+F` Cycle preset size, double-click highlighted element to copy, `W/A/S/D` 1px cursor nudge, `R` repeat last region, scroll-wheel / `[`/`]` parent/child element stepping, `Tab` mode cycle (before select), Arrow move / `Shift+Arrow` shrink / `Ctrl+Arrow` expand, `,`/`.` snapshot history, `Alt` toggle loupe, `Shift` cycle color format, `C` copy color, `Alt+C` copy coords.

Inside floating Pin:
- **Transforms**: `1`/`2` rotate ±90°, `3`/`4` flip H/V, `5` grayscale, `6` invert, `7`/`8` brightness ±10%, `0` reset, `=`/`-` zoom ±10%, `K` in-pin crop, Arrow move 1px.
- **State**: `Ctrl+F` in-pin live OCR search (`Enter`/`Shift+Enter` cycle), `Space` annotate (or pause/play animated GIF/WebP), `E` annotate, `R`/double-click thumbnail, `L` lock, `H` hide marks, `Y` shadow, `V` hide other pins, `Tab` switch pin, `X` click-through, `Ctrl+V` replace from clipboard, `Ctrl+Shift+S` quick save, `Ctrl+Shift+P` preferences, `Esc`/`Ctrl+W` close to trash, `Ctrl+D`/`Shift+Esc`/`Delete` permanently destroy.

---

## Architecture / 源码结构

```text
src/
├── sholuna.h      # Shared types, config struct, module APIs (v5.3.0)
├── main.c         # Unix-socket IPC daemon, CLI, --bench & 30-part --self-test suite
├── hotkey.c       # Native X11 XGrabKey engine + fullscreen active-window guard
├── theme.c        # Unified dark-frosted GTK3 CSS & draggable quick-capture ball
├── config.c       # Atomic INI config loader/saver & multi-format history scanner
├── simd.c         # Runtime AVX2 SIMD kernels (row SAD, RGB24 diff count, gray)
├── index.c        # SQLite3 FTS5 trigram OCR full-text index, stars, tags & async queue
├── actions.c      # Custom Actions loader/runner ({file}/{dir}/{w}/{h}) & editor
├── capture.c      # MIT-SHM X11 capture, window rect probing & 5-frame snapshot ring
├── detect.c       # Hybrid AT-SPI2 (8ms cap) + pure-C pixel UI element detector
├── png_io.c       # libpng/cairo-svg/Glycin/cairo-pdf export, shape masks, Lanczos-3 & 8 beautify presets
├── clipboard.c    # Native X11 smart per-app SelectionRequest + INCR clipboard owner
├── qr.c           # Pure-C ISO/IEC 18004 QR v1–40 + Code128/EAN-13/UPC-A/Code39 + QR gen
├── annotate.c     # 17+ vector annotations, Bezier arrows, styled text, partial eraser & .slna sidecar
├── ocr.c          # Tesseract LSTM wrapper (dark-mode invert, adaptive scaling, TSV boxes)
├── ai_vision.c    # OpenAI-compatible Vision API: Ask AI copilot, AI redact, Formula & Table (.xlsx/CSV/MD)
├── translate.c    # Layout-aware AI translate (median bg sampling + binary-searched wrap)
├── diff.c         # Visual Diff Comparator (Swipe / Onion / Heatmap + bbox stats)
├── workspace.c    # Persistent Pin Workspaces (manifest + PNG + .slna sidecars)
├── watch.c        # Region Change Monitor (click-through border, SIMD diff, auto-save)
├── overlay.c      # Fullscreen overlay, Figma pixel ruler, .slna re-edit, subbars, loupe & QR banner
├── pin.c          # Floating pins: Ctrl+F OCR find, groups, 19-tool bar, crop, diff, merge, GIF/MD/whiteboard
├── longshot.c     # Vertical/horizontal AVX2 pyramid+cmpMask stitcher, sticky guard, crop/split/PDF
├── recorder.c     # ffmpeg x11grab + VAAPI H.264 GPU + Pulse/PipeWire audio + pause/draw/webcam/APNG/crop
├── gallery.c      # Dark 2-tab 3-column FTS5 Visual History, .slna re-edit & Pin/Diff/Workspace Manager
└── tray.c         # Ayatana AppIndicator tray & 7-tab sidebar Preferences
```

## License

[MIT](LICENSE) © 2026 KFCheems

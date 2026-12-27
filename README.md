# Sholuna

**Pure C11 lossless screenshot, Pin-to-screen, scrolling capture, screen recorder, pure-C QR decoder, offline OCR & AI translate suite for Linux X11.**

> Native open-source screenshot & floating Pin suite written from scratch in pure C for Linux X11 desktops.
>
> 从零编写的纯 C 原生 Linux X11 高清无损截图、贴图、长截图、录屏与 OCR 工具。

---

## Why `Sholuna`?

- **~298 KB stripped native ELF binary** (`gcc -O2 -s`), **~17 MB anonymous heap / ~28 MB initial RSS** (`malloc_trim(0)` reclamation) — zero Python, zero Electron, zero Qt runtime bloat.
- **Native X11 `XGrabKey` global hotkeys**: Built directly into `sholuna daemon` (no `xbindkeys` required), editable from Preferences → 快捷键 or `~/.config/sholuna/config.ini`.
- **Single Copy button, smart per-app X11 clipboard (`COPY_MODE_AUTO` + `INCR`)**: Inspects the pasting window's `WM_CLASS` / `_NET_WM_PID` on every `SelectionRequest`. Chat apps that re-compress bitmaps (WeChat / QQ / Feishu / DingTalk / wxwork) automatically receive **only** `text/uri-list` + `x-special/gnome-copied-files` (omitting `image/png`) so they send the **lossless `.png` file**; browsers, editors & other apps receive **bit-exact lossless `image/png`** (with ICCCM `INCR` chunked transfer for large 2× PNGs).
- **Bit-exact lossless capture**: Direct X11 `MIT-SHM` framebuffer capture encoded with `libpng` (8-bit RGB or un-premultiplied 32-bit RGBA with `sRGB` and `pHYs` DPI metadata).

---

## Features / 核心功能

| Module | Capabilities |
| :--- | :--- |
| **Native Global Hotkeys** | Built-in X11 `XGrabKey` daemon (`src/hotkey.c`), handles Lock/NumLock masks, conflict detection & live reload from Preferences |
| **Smart Capture** | MIT-SHM X11 root capture, async snapshot saving (~48–50ms launch), override-redirect `GTK_WINDOW_POPUP` + `XGrabKeyboard` instant focus, true Z-order `_NET_CLIENT_LIST_STACKING` window detection (`_NET_CURRENT_DESKTOP` filtered), **pure-C pixel-level UI element detector** (`src/detect.c`, ~11–12ms across Electron/browser/chat/GTK apps: XY-Cut structural split + rounded/sharp geometric H/V L-corner card detector + local-contrast filled-element detector), mouse-wheel & `[`/`]` parent/child hierarchy stepping, 3-mode `Tab` cycle (`Smart Element` → `Window Only` → `Free Crosshair`), 8-handle + border-edge resize, dynamic semantic cursors, `W/A/S/D` 1px cursor nudge, Arrow move / `Shift` shrink / `Ctrl` expand, `R` repeat last region, delayed countdown (`sholuna delay`), 5-frame fullscreen snapshot history (`,` / `.`) |
| **Magnifier & Color Picker** | Crosshair guide lines + 11×11 nearest-neighbor 12× pixel loupe (`Alt` toggles) with pixel grid, crosshair bars & shortcut footer, live `HEX` / `RGB` / `HSL` (`Shift` cycles, `C` copies color, `Alt+C` copies coordinates) |
| **Beautify & 2× Upscale** | One-click rounded corners + 3-pass Gaussian drop shadow (`B`) with transparent RGBA PNG export (alpha preserved when pinned) or gradient backdrop; native separable **Lanczos-3 + unsharp mask** 2× crisp upscale (192 DPI) |
| **14 Vector Annotations** | Frosted 40px toolbar with rounded active pills & hover tooltips; smooth quadratic Bézier Pen/Highlighter, subtle drop shadows & rounded Rect; **non-destructive outside clicks, selection box with corner/endpoint resize handles, live recolor/rethickness/fill, double-click text re-edit & auto-growing multiline `GtkTextView`** (`Ctrl+Enter` commits); Select/Move (`Ctrl+E`/`V`), Rect/Ellipse (`Shift+1`/`1`), Line (`Shift+2`/`2`), Arrow (`Shift+3`/`3`), Auto-Number ① (`Shift+4`/`4`), Pen (`Shift+5`/`5`), Highlighter (`Shift+6`/`6`), Mosaic/Blur (`Shift+7`/`7`), Text (`Shift+8`/`8`), Eraser (`Shift+9`/`9`), Spotlight (`Shift+0`/`0`), Magnifier Callout (`Shift+=`/`M`), `Ctrl+Z/Y`, `Ctrl+Shift+Z` Clear All, `Delete`/`BackSpace` |
| **Floating Pin (`贴图`)** | Alpha-preserving `ARGB32` pins, **direct text selection on Pin** via background TSV OCR (I-beam cursor, highlight & `Ctrl+C`), soft rounded RGBA drop shadow (`Y`), wheel zoom (`10%–500%`, `=`/`-`), `Ctrl+wheel` opacity, `1/2` rotate ±90°, `3/4` flip H/V, `5` grayscale, `6` invert, `7/8` brightness ±10%, `0` reset, `R`/double-click thumbnail, `L` lock, `H` hide marks, `V` hide others, `Tab` switch pin, `X` click-through, `Ctrl+V` replace from clipboard, `Ctrl+D`/`Shift+Esc` permanent destroy, Trash restore (`Ctrl+3`), **5 FPS live region mirror pin**, `Shift+Drag` lossless PNG file drag-out, drag-in local images, **tracking edit bar with full tools, 6 colors & 3 thicknesses** (`Space`/`E`) |
| **Pure-C QR Decoder** | Zero external deps (`src/qr.c`): integral-image adaptive threshold, `1:1:3:1:1` finder detection, 8×8 homography, BCH(15,5) format correction, ISO/IEC 18004 Versions 1–10 block de-interleaving & **GF(256) Reed-Solomon** ECC (Byte/UTF-8, Alphanumeric, Numeric). Auto-shows Copy/Open banner after selection |
| **Scrolling Long Screenshot** | Dynamic `diffROI` (ignores blinking carets & moving scrollbars), texture `cmpMask`, hybrid **1:1 row-signature + 1/2-scale pyramid** matcher refined at 1:1 native RGB (`ΔRGB > 6`), static left-sidebar freeze/extension, auto-detected right scrollbar track cleanup, **scroll-back auto-trim**, non-overlapping auto-fitted side preview popup, smooth `XTest` auto-scroll (`A`) + manual scroll, `Space`/`Enter` finish |
| **Area Screen Recorder** | Lossless temp `.mkv` capture via `ffmpeg x11grab`, **XInput2** live keystroke pill & mouse click ripples, **post-record preview & start/end trim window**, exports palette-optimized **GIF**, **H.264 MP4**, **lossless RGB MP4**, or **animated WebP** and auto-copies as lossless file URI |
| **Offline OCR & AI Translate** | `tesseract chi_sim+eng` (`--oem 1 --dpi 300`) with **auto dark-mode luminance inversion, adaptive ink-band height scaling** & TSV word bounding boxes; OpenAI-compatible AI translation (`Ctrl+Q`) with editable dialog and **in-place background-sampled overlay Pin** |
| **System UI** | Ayatana AppIndicator tray menu, screenshot history submenu, optional draggable **44×44 quick-capture floating ball** (`sholuna ball`), unified dark-frosted GTK3 CSS theme, 6-tab sidebar Preferences with editable hotkeys |

---

## Dependencies / 依赖安装

Runtime tools used on demand: `tesseract` (+ `chi_sim`/`eng` traineddata), `ffmpeg`, `ffprobe`, `curl`, `notify-send`, `xdg-open`.

### Fedora
```bash
sudo dnf install gcc make pkg-config \
  gtk3-devel cairo-devel pango-devel libpng-devel \
  libX11-devel libXext-devel libXfixes-devel libXrandr-devel \
  libXcomposite-devel libXtst-devel libXi-devel \
  libayatana-appindicator-gtk3-devel \
  tesseract tesseract-langpack-chi_sim tesseract-langpack-eng ffmpeg curl libnotify
```

### Ubuntu / Debian
```bash
sudo apt install build-essential pkg-config \
  libgtk-3-dev libcairo2-dev libpango1.0-dev libpng-dev \
  libx11-dev libxext-dev libxfixes-dev libxrandr-dev \
  libxcomposite-dev libxtst-dev libxi-dev \
  libayatana-appindicator3-dev \
  tesseract-ocr tesseract-ocr-chi-sim tesseract-ocr-eng ffmpeg curl libnotify-bin
```

### Arch Linux
```bash
sudo pacman -S --needed base-devel pkgconf gtk3 cairo pango libpng \
  libx11 libxext libxfixes libxrandr libxcomposite libxtst libxi \
  libayatana-appindicator tesseract tesseract-data-chi_sim tesseract-data-eng \
  ffmpeg curl libnotify
```

*(Optional for self-test #5 QR encoding verification: `qrencode` / `libqrencode.so.4`.)*

---

## Build, Test & Install / 构建、测试与安装

```bash
git clone https://github.com/KFCheems/Sholuna.git
cd Sholuna
make
make test       # Runs 11/11 built-in automated self-tests
make install    # Installs binary, icon & desktop entry to ~/.local
```

Start the background tray + native X11 hotkey + IPC daemon:
```bash
sholuna daemon
```

---

## CLI Usage & Default Hotkeys

```bash
sholuna snip | snip-copy | delay [sec] | pin | restore-pin | pin-window
sholuna long | record | ocr | translate | color | ball
sholuna close-pins | toggle-pins | toggle-hotkeys | unclickthrough | quit
sholuna full [--auto|--file|--image] [--2x] [--beautify] [output.png]
sholuna copy <path>           # Smart lossless copy (chat URI / app PNG)
sholuna copy-file <path>      # Force file URI only
sholuna copy-image <path>     # Force PNG bytes only
sholuna --self-test
```

Default global hotkeys (grabbed natively by `sholuna daemon` via X11 `XGrabKey`; editable in Preferences → 快捷键):

| Shortcut | Action |
| :--- | :--- |
| `Ctrl+1` | Interactive lossless screenshot (anti-compression default) |
| `Alt+1` | Delayed screenshot (default 3s) |
| `Ctrl+Alt+1` | Capture & immediately copy |
| `Ctrl+2` | Pin clipboard image / text / HEX color card |
| `Ctrl+3` | Restore last closed pin |
| `Alt+2` | Close all unlocked pins (to restore trash) |
| `Ctrl+Shift+2` | Show / hide all floating pins |
| `Ctrl+Alt+O` | Area offline Chinese + English OCR |
| `Ctrl+Alt+G` | Area GIF / MP4 / WebP recorder |
| `Ctrl+Alt+Q` | AI screenshot translation (+ in-place pin) |

Inside capture overlay:
- **Tools**: `Ctrl+E`/`V` Select/Move, `Shift+1`/`1` Rect↔Ellipse, `Shift+2`/`2` Line, `Shift+3`/`3` Arrow, `Shift+4`/`4` Number, `Shift+5`/`5` Pen, `Shift+6`/`6` Highlighter, `Shift+7`/`7` Mosaic↔Blur, `Shift+8`/`8` Text, `Shift+9`/`9` Eraser, `Shift+0`/`0` Spotlight, `Shift+=`/`M` Magnifier.
- **Actions**: `L` Longshot, `G` Record, `Shift+C`/`O` OCR, `Ctrl+Q` AI Translate, `Q` QR, `B` Beautify, `Tab`/`Ctrl+T` Pin, `Ctrl+S` Save, `Ctrl+Shift+S` Quick Save, `Ctrl+C`/`Enter` Copy, `Ctrl+Shift+C` Anti-compress file copy, `Ctrl+Alt+C` PNG image copy, `Ctrl+Z`/`Ctrl+Y`/`Ctrl+Shift+Z` Undo/Redo/Clear, `Space` Hide/Show toolbar, `Esc`/`Ctrl+W` Cancel.
- **Precision**: `W/A/S/D` 1px cursor nudge (before select), `R` repeat last region, scroll-wheel / `[`/`]` parent/child element stepping, `Tab` 3-mode cycle (`Smart Element` / `Window Only` / `Free`, before select), Arrow move / `Shift+Arrow` shrink / `Ctrl+Arrow` expand, `,`/`.` snapshot history, `Alt` toggle loupe, `Shift` cycle color format, `C` copy color, `Alt+C` copy coords.

Inside floating Pin:
- **Transforms**: `1`/`2` rotate ±90°, `3`/`4` flip H/V, `5` grayscale, `6` invert, `7`/`8` brightness ±10%, `0` reset, `=`/`-` zoom ±10%, Arrow move 1px.
- **State**: `Space`/`E` annotate, `R`/double-click thumbnail, `L` lock, `H` hide marks, `Y` shadow, `V` hide other pins, `Tab` switch pin, `X` click-through, `Ctrl+V` replace from clipboard, `Ctrl+Shift+S` quick save, `Ctrl+Shift+P` preferences, `Esc`/`Ctrl+W` close to trash, `Ctrl+D`/`Shift+Esc`/`Delete` permanently destroy.

---

## Architecture / 源码结构

```text
src/
├── sholuna.h      # Shared types, config struct, module APIs
├── main.c         # Unix-socket IPC daemon, CLI & 11-part --self-test suite
├── hotkey.c       # Native X11 XGrabKey global hotkey engine (zero xbindkeys)
├── theme.c        # Unified dark-frosted GTK3 CSS & draggable quick-capture ball
├── config.c       # Atomic INI config loader/saver & capture history manager
├── capture.c      # MIT-SHM X11 capture, window rect probing & 5-frame snapshot ring
├── detect.c       # Pure-C pixel UI element detector (XY-Cut, geometric H/V corners & contrast boxes)
├── png_io.c       # libpng RGB/RGBA encoder, Lanczos-3 2× upscale & Gaussian beautify
├── clipboard.c    # Native X11 smart per-app SelectionRequest + INCR clipboard owner
├── qr.c           # Pure-C ISO/IEC 18004 QR decoder (GF(256) Reed-Solomon ECC)
├── annotate.c     # 14 non-destructive vector annotations + unified spotlight veil
├── ocr.c          # Tesseract LSTM wrapper (dark-mode invert, adaptive scaling, TSV boxes)
├── translate.c    # OpenAI-compatible AI translate + in-place background-sampled Pin
├── overlay.c      # Fullscreen capture overlay, loupe, QR banner, toolbar & countdown
├── pin.c          # Floating pins: direct OCR text selection, filters, trash, live 5 FPS mirror
├── longshot.c     # Scrolling stitcher (+ scroll-back trim) & side thumbnail preview
├── recorder.c     # ffmpeg x11grab + XInput2 keymouse FX + post-record trim dialog
└── tray.c         # Ayatana AppIndicator tray & 6-tab sidebar Preferences (editable hotkeys)
```

## License

[MIT](LICENSE) © 2026 KFCheems

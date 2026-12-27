# Sholuna

**Pure C11 lossless screenshot, Pin-to-screen, scrolling capture, screen recorder, pure-C QR decoder, offline OCR & AI translate suite for Linux X11.**

> Native open-source screenshot & floating Pin suite written from scratch in pure C for Linux X11 desktops.
>
> 从零编写的纯 C 原生 Linux X11 高清无损截图、贴图、长截图、录屏与 OCR 工具。

---

## Why `Sholuna`?

- **~226 KB stripped native ELF binary** (`gcc -O2 -s`), **~28 MB idle RSS** — zero Python, zero Electron, zero Qt runtime bloat.
- **Solves blurry chat pastes (WeChat / QQ / Feishu)**: In default `COPY_MODE_FILE` mode, the clipboard advertises **only** `text/uri-list` and `x-special/gnome-copied-files` (intentionally omitting `image/png`), forcing Electron/Qt chat apps to paste the **lossless `.png` file** instead of re-encoding an inline bitmap into blurry JPEG.
- **Bit-exact lossless capture**: Direct X11 `MIT-SHM` framebuffer capture encoded with `libpng` (8-bit RGB or un-premultiplied 32-bit RGBA with `sRGB` and `pHYs` DPI metadata).

---

## Features / 核心功能

| Module | Capabilities |
| :--- | :--- |
| **Smart Capture** | MIT-SHM X11 root capture, `_NET_CLIENT_LIST_STACKING` window & subwindow auto-highlight, 8-handle resize, 1px arrow-key nudge, delayed countdown (`sholuna delay`), 5-frame fullscreen snapshot history (`,` / `.`) |
| **Magnifier & Color Picker** | 11×11 nearest-neighbor 12× pixel loupe, live `HEX` / `RGB` / `HSL` (`Shift` cycles, `C` copies) |
| **Beautify & 2× Upscale** | One-click rounded corners + 3-pass Gaussian drop shadow (`B`) with transparent RGBA PNG export or gradient backdrop; native separable **Lanczos-3 + unsharp mask** 2× crisp upscale (192 DPI) |
| **14 Vector Annotations** | Select/Move (`V`), Rect (`1`), Ellipse (`2`), Line (`-`), Arrow (`3`), Pen (`4`), Highlighter (`5`), Text with Fcitx5/IME (`6`), Mosaic (`7`), Gaussian Box Blur (`8`), **Spotlight** (`S`), **Magnifier Callout** (`M`), Auto-Number ① (`9`), Eraser (`0`), Undo/Redo, `Delete` |
| **Floating Pin (`贴图`)** | **Direct text selection on Pin** via background TSV OCR (I-beam cursor, highlight & `Ctrl+C` selected text), soft rounded RGBA drop shadow, wheel zoom (`10%–500%`), `Ctrl+wheel` opacity, rotate/flip, double-click thumbnail, click-through (`X`), hide others, **Trash restore** (`Ctrl+Alt+B`), **5 FPS live region mirror pin**, `Shift+Drag` lossless PNG file drag-out, drag-in local images, in-place annotation (`E`) |
| **Pure-C QR Decoder** | Zero external deps (`src/qr.c`): integral-image adaptive threshold, `1:1:3:1:1` finder detection, 8×8 homography, BCH(15,5) format correction, ISO/IEC 18004 Versions 1–10 block de-interleaving & **GF(256) Reed-Solomon** ECC (Byte/UTF-8, Alphanumeric, Numeric). Auto-shows Copy/Open banner after selection |
| **Scrolling Long Screenshot** | Dynamic static header/footer lock, 2-stage signature + RGB SAD stitching, **scroll-back auto-trim**, live 160px side preview strip, auto-scroll (`XTest`) + manual scroll |
| **Area Screen Recorder** | Lossless temp `.mkv` capture via `ffmpeg x11grab`, **XInput2** live keystroke pill & mouse click ripples, **post-record preview & start/end trim window**, exports palette-optimized **GIF**, **H.264 MP4**, **lossless RGB MP4**, or **animated WebP** and auto-copies as lossless file URI |
| **Offline OCR & AI Translate** | `tesseract chi_sim+eng` (`--oem 1 --dpi 300`) with 3× upscale for small UI text + TSV word bounding boxes; OpenAI-compatible AI translation (`Ctrl+Q`) with editable dialog and **in-place background-sampled overlay Pin** |
| **System UI** | Ayatana AppIndicator tray menu, screenshot history submenu, optional draggable **44×44 quick-capture floating ball** (`sholuna ball`), unified dark-frosted GTK3 CSS theme, 6-tab sidebar Preferences |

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
make test       # Runs 7/7 built-in automated self-tests
make install    # Installs binary, icon & desktop entry to ~/.local
```

Start the background tray + clipboard IPC daemon:
```bash
sholuna daemon
```

---

## CLI Usage & Recommended Hotkeys

```bash
sholuna snip | delay [sec] | pin | restore-pin | pin-window
sholuna long | record | ocr | translate | color | ball
sholuna toggle-pins | unclickthrough | quit
sholuna full [--file|--image|--both] [--2x] [--beautify] [output.png]
sholuna copy-file <path>      # Anti-compression file URI only (no image/png)
sholuna copy-image <path>     # Lossless PNG image bytes
sholuna --self-test
```

Suggested bindings (e.g., via `xbindkeys` or DE shortcuts):

| Shortcut | Command | Action |
| :--- | :--- | :--- |
| `Ctrl+Alt+S` / `Print` | `sholuna snip` | Lossless capture (anti-compression default) |
| `Ctrl+Alt+V` | `sholuna pin` | Pin clipboard image / text / HEX color card |
| `Ctrl+Alt+B` | `sholuna restore-pin` | Restore last closed pin |
| `Shift+Print` | `sholuna long` | Scrolling long screenshot |
| `Ctrl+Alt+G` / `Alt+Print` | `sholuna record` | Area GIF/MP4/WebP recorder |
| `Ctrl+Alt+O` | `sholuna ocr` | Offline Chinese + English OCR |
| `Ctrl+Alt+Q` | `sholuna translate` | AI screenshot translation (+ in-place pin) |
| `Ctrl+Alt+H` | `sholuna toggle-pins` | Toggle visibility of all pins |

Inside capture overlay: `V` Select/Move, `1` Rect, `2` Ellipse, `-` Line, `3` Arrow, `4` Pen, `5` Highlighter, `6` Text, `7` Mosaic, `8` Blur, `S` Spotlight, `M` Magnifier, `9` Number, `0` Eraser, `B` Beautify, `Q` QR, `,`/`.` Snapshot history, `Tab` Pin, `Ctrl+S` Save, `Ctrl+Shift+C` Anti-compress file copy, `Ctrl+Alt+C` PNG image copy, `Enter` Done, `Esc` Cancel.

---

## Architecture / 源码结构

```text
src/
├── sholuna.h      # Shared types, config struct, module APIs
├── main.c         # Unix-socket IPC daemon, CLI & 7-part --self-test suite
├── theme.c        # Unified dark-frosted GTK3 CSS & draggable quick-capture ball
├── config.c       # Atomic INI config loader/saver & capture history manager
├── capture.c      # MIT-SHM X11 capture, window rect probing & 5-frame snapshot ring
├── png_io.c       # libpng RGB/RGBA encoder, Lanczos-3 2× upscale & Gaussian beautify
├── clipboard.c    # Anti-compression file URI vs lossless image/png clipboard owner
├── qr.c           # Pure-C ISO/IEC 18004 QR decoder (GF(256) Reed-Solomon ECC)
├── annotate.c     # 14 non-destructive vector annotations + unified spotlight veil
├── ocr.c          # Tesseract LSTM wrapper with 3× small-text upscale & TSV word boxes
├── translate.c    # OpenAI-compatible AI translate + in-place background-sampled Pin
├── overlay.c      # Fullscreen capture overlay, loupe, QR banner, toolbar & countdown
├── pin.c          # Floating pins: direct OCR text selection, trash, live 5 FPS mirror
├── longshot.c     # Scrolling stitcher (+ scroll-back trim) & side thumbnail preview
├── recorder.c     # ffmpeg x11grab + XInput2 keymouse FX + post-record trim dialog
└── tray.c         # Ayatana AppIndicator tray & 6-tab sidebar Preferences UI
```

## License

[MIT](LICENSE) © 2026 KFCheems

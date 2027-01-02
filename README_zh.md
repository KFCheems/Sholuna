# Sholuna

[English](README.md) | **简体中文**

**纯 C11 编写的 Linux X11 高清无损截图、贴图、纵/横向长截图、VAAPI GPU 录屏、纯 C 二维码/条形码识别、SQLite FTS5 全文 OCR 检索、本地多模态 `Ask AI` 视觉副驾与视觉 Diff 对比套件。**

> 从零编写的纯 C 原生 Linux X11 桌面截图与悬浮贴图工具，追求极致轻量、低内存与像素级无损。

---

## 为什么选择 `Sholuna`？

- **约 792 KB 剥离后原生 ELF 二进制**（`gcc -O3 -flto=auto -fno-plt -s`），内置 **16 个运行时 AVX2 SIMD 加速核**，常驻匿名堆约 **17 MB** —— 默认 **月光琉璃（Moonlight Pearl）浅色磨砂主题**（与 Breeze Light 标题栏自然融合），支持在「偏好设置 → 常规 → 外观主题」实时热切换至**暗夜磨砂（Midnight Frost）深色主题**，零 Python、零 Electron、零 Qt 运行时开销。
- **原生 X11 `XGrabKey` 全局快捷键**：直接内置于 `sholuna daemon`（无需 `xbindkeys`），可在「偏好设置 → 快捷键」或 `~/.config/sholuna/config.ini` 实时编辑重载，支持全屏应用/游戏激活时自动禁用（`_NET_WM_STATE_FULLSCREEN`）。
- **单按钮智能防压缩剪贴板（`COPY_MODE_AUTO` + `INCR`）**：在每次 `SelectionRequest` 时检测粘贴目标窗口的 `WM_CLASS` / `_NET_WM_PID`。对会重压缩位图的聊天软件（微信 / QQ / 飞书 / 钉钉 / 企业微信）仅提供 `text/uri-list` + `x-special/gnome-copied-files`（省略 `image/png`）以发送**无损 `.png` 原图文件**；浏览器、编辑器等其他应用则接收**逐比特无损 `image/png`**（大图自动走 ICCCM `INCR` 分块传输）。
- **像素级无损采集与非破坏性重编**：通过 X11 `MIT-SHM` 直采显存帧并由 `libpng` 编码（8-bit RGB 或非预乘 32-bit RGBA，写入 `sRGB` 与 `pHYs` DPI 元数据），支持 7 种导出格式（`PNG` / 真矢量 `SVG` / `JPEG` / `WebP` / `AVIF` / `BMP` / `PDF`）及 `.slna` 矢量标注工程侧车文件。

### Turbo Core (v5.3.0) — 实测 `sholuna --bench` 数据（1920×1080，AVX2）

| 工作负载 | 基线 | 优化后 | 加速比 |
| :--- | ---: | ---: | ---: |
| 视觉差异热力图（直扫 `simd_diff_row_bgra`，零 RGB24 拷贝） | 7.88 ms | 0.85 ms | **9.30×** |
| 长截图边缘掩码 + 掩码匹配 + 行 SAD | 2.84 ms | 0.20 ms | **14.15×** |
| RGB24→灰度 + 差异计数 | 2.94 ms | 0.45 ms | **6.50×** |
| PNG 编码 1080p（L6 对比 L1 + AVX2 打包/SUB 滤波） | 11.90 ms | 2.22 ms | **5.36×** |
| 二维码自适应阈值（`uint64_t`+除法 对比 `uint32_t`+AVX2） | 4.82 ms | 1.08 ms | **4.44×** |
| X11 1080p 采集（`XGetImage` 对比持久化 `MIT-SHM`） | 3.40 ms | 1.17 ms | **2.92×** |
| 2× Lanczos-3 放大 960×540→1920×1080（单线程 对比 多线程） | 9.24 ms | 4.15 ms | **2.23×** |
| 浮层暗化 + 3 趟箱式模糊（标量 对比 AVX2 Q16） | 17.48 ms | 12.27 ms | **1.42×** |

其他 v5.3.0 内部优化：`overlay.c` 预渲染 `bg_dim` 遮罩 + 选区级注释缓存 `annot_cache`（FNV-1a 指纹）+ Pango 字体缓存、UI 元素探测与二维码解码异步移出 GTK 主循环、马赛克/模糊画笔单 tile 渲染；`detect.c` 32px 空间桶 L 角配对 + 可复用 5-bit 直方图 scratch 缓冲；`gallery.c` 128 槽 LRU 异步缩略图池 + 80ms 搜索防抖；`index.c` 7 条预编译 SQLite 语句缓存 + `mmap_size`/`cache_size` PRAGMA；`run_daemon()` 退出时调用 `capture_cleanup_shm()` 清理持久共享内存段。

---

## 核心功能

| 模块 | 能力说明 |
| :--- | :--- |
| **原生全局快捷键** | 内置 X11 `XGrabKey` 引擎（`src/hotkey.c`），自动处理 Lock/NumLock 掩码、冲突探测、热重载与全屏自动避让（`_NET_WM_STATE_FULLSCREEN`） |
| **混合智能选区捕获** | `MIT-SHM` 根窗口直采（约 52ms 启动）、`GTK_WINDOW_POPUP` + `XGrabKeyboard` 浮层、`_NET_CLIENT_LIST_STACKING` Z 序窗口探测并支持 **`_GTK_FRAME_EXTENTS` CSD 阴影裁切与 `_NET_FRAME_EXTENTS` SSD 边框元数据**、**窗口边缘 / SSD 标题栏 / CSD 空白标题栏整窗磁吸选中（`· 整窗`）**、**AT-SPI2（主线程 12ms 预算，深度 ≤ 6）+ 纯 C 像素 UI 元素融合探测**（`src/detect.c`：XY-Cut、圆角/直角几何 L 角、实心对比框与无边框工具栏微图标聚类），支持**自定义形状（`F`：矩形 / 圆角矩形 / 椭圆 / 自由套索）**、**预设尺寸（`Shift+F`）**、双击元素直复制、滚轮与 `[`/`]` 层级步进、`Tab` 探测模式切换、8 控制点调框、`W/A/S/D` 1px 微调、`R` 重复上次选区、延时倒计时与 5 帧快照环（`,` / `.`） |
| **像素放大镜、取色与智能测距** | 十字辅助线 + **13×13** 最近邻 12× 像素放大镜（`Alt` 开关，网格 + 完整不裁切快捷键底栏），实时 `HEX` / `RGB` / `HSL`（`Shift` 切格式、`C` 复制颜色、`Alt+C` 复制坐标）；**Figma 风格智能像素测距（`D`）**，自动位于工具栏下层并避让徽章遮挡，提供四向边缘射线、T 型端帽及两点青色卡尺（`Δ(dx,dy) · L · θ° · 比例`） |
| **7 格式导出、`.slna`、美化与 2× 超分** | `PNG`（`libpng`）、**真矢量 `SVG`（`cairo-svg`）**、`JPEG` / `WebP` / `AVIF` / `BMP`（`gdk-pixbuf` + Glycin）、单/多页 `PDF`（`cairo-pdf`）与文件名模板；**非破坏性 `.slna` 侧车二次重编**（`sholuna reedit <png>`，图库 `↻ 重新编辑矢量标注`）；**8 套美化预设（`Shift+B` 切换、`B` 开关）**含圆角 + 三趟高斯阴影、渐变卡片及 **macOS 窗口套壳（红黄绿灯 + 角标水印）**；原生可分离 **Lanczos-3 + 非锐化掩模** 2× 超清放大（192 DPI） |
| **17+ 矢量标注工具** | **精简主珠光胶囊工具栏（约 678px）** + **双列 `···` 更多浮层**（`进阶标注` / `AI 与效率`，带激活蓝点指示、全胶囊尖角悬停提示、滑动悬停高亮胶囊与 60fps ease-out 滑入淡出微动效），支持 GUI 自定义按钮显隐（`偏好设置 → 截图与美化`，64 位掩码）与上下文二级属性栏（含文字 `− / +` 字号步进器）：选择/移动（`Ctrl+E`/`V`）、矩形/椭圆（`Shift+1`/`1`）、直线（`Shift+2`/`2`）、**折线**、箭头（`Shift+3`/`3`）、**二次贝塞尔曲线箭头（3 个可拖控制点）**、**虚线与双头箭头样式**、自动序号 ①（`Shift+4`/`4`）、平滑画笔（`Shift+5`/`5`）、荧光笔矩形/画笔（`Shift+6`/`6`）、**5 档马赛克/模糊（框选 + 画笔）、正则自动打码与 VLM `AI脱敏`**（`Shift+7`/`7`）、**富样式文字**（字体、字号 `−/+`、粗体、斜体、描边、底色胶囊；`Shift+8`/`8`）、**真局部笔画橡皮擦**（`Shift+9`/`9`）、聚光灯高亮（`Shift+0`/`0`）、局部放大镜标注（`Shift+=`/`M`）、**浮层自定义动作菜单（`⚡` / `Shift+A`）**、`Ctrl+Z/Y`、`Ctrl+Shift+Z` 清空、`Delete`/`BackSpace` |
| **悬浮贴图与持久化工作区** | 保留透明通道的 `ARGB32` 贴图（`10px` 圆角）、**贴图内直接 OCR 划词与 `Ctrl+F` 实时搜字高亮条**（真 RGBA 透明圆角悬浮条，橙色高亮，`Enter`/`Shift+Enter` 跳转）、**8px 贴图间及屏幕边缘磁吸对齐（`#22D3EE` 辅助线，按住 `Alt` 临时旁路）**、**贴图分组**（`默认`/`参考`/`待办`/自定义）、**持久化贴图工作区**（`ws-save` / `ws-load` / `ws-list`，保存 PNG + `.slna` + 清单）、**19 工具透明圆角标注栏（双主题自适应色块按钮与实时高亮）**、**圆角分组右键菜单**（`识别与 AI` / `图像变换与外观` / `多贴图与工作区`）、**贴图内裁剪（`K`）**、**可见贴图横/纵向合并**、**双贴图视觉对比（`sholuna diff`）**、**GIF/WebP 动图播放（`Space` 暂停/播放）**、**UTF-8 中文 Markdown Pango 卡片**、**白板贴图（`800×520`）**、自定义边框色/粗细、柔和阴影（`Y`）、滚轮缩放（`10%–500%`）、透明度、旋转/翻转/灰度/反色/亮度、锁定、隐藏标注/其他贴图、鼠标穿透、回收站还原（`Ctrl+3`）、**5 FPS 实时区域镜像贴图**与 `Shift+拖动` 无损 PNG 拖出 |
| **纯 C 二维码与一维条码** | 零外部依赖（`src/qr.c`）：积分图自适应二值化、`1:1:3:1:1` 定位符检测、8×8 单应性变换、BCH(15,5) 与 BCH(18,6) 解码、**ISO/IEC 18004 QR 版本 1–40** 及 **GF(256) Reed-Solomon** 纠错，外加 **4 方向（0°/90°/180°/270°）一维码 Code 128（A/B/C）、EAN-13 / UPC-A 与 Code 39**；统一识别横幅与**二维码生成器**（按需 `dlopen("libqrencode.so.4")`） |
| **纵/横向滚动长截图** | **运行时 AVX2 SIMD**（`src/simd.c`）+ 1:1 行特征 + 1/2 缩放金字塔 + 纹理 `cmpMask` 混合匹配（`ΔRGB > 6`），支持**纵向与横向滚动**（HUD 一键切换，XTest 滚轮驱动）、静态侧栏冻结、**滚动中动态吸顶栏保护**、右侧滚动条清理、回滚自动裁剪、**方向自适应实时预览条**、**`surface_auto_trim_margins()`** 与长截图后**裁剪 / 分段 PNG / 多页 PDF** 导出窗口 |
| **区域录屏（VAAPI GPU 加速）** | 基于 `ffmpeg x11grab` 的多段无损 `.mkv` 录制，支持 **VAAPI GPU H.264 硬件编码**（自动探测设备并支持 `libx264` 自动回退）、**录前倒计时（`0s`/`3s`/`5s`）**、**指针显隐开关**、**PipeWire/PulseAudio 系统音频 + 麦克风设备选择与混音**（`amix`，AAC/FLAC）、**暂停/继续**（无损 `-f concat -c copy`）、**录屏实时画笔批注**、**摄像头画中画**（`/dev/video*`，无设备自动置灰）、XInput2 按键浮窗与点击波纹、**录后预览/起止裁剪/空间裁切窗口**，支持导出 **GIF**、**H.264 MP4**、**无损 RGB MP4**、**动图 WebP** 或 **APNG** |
| **离线 OCR、`Ask AI`、公式、表格与翻译** | `tesseract chi_sim+eng`（`--oem 1 --dpi 300`），支持深色模式亮度反转、自适应墨迹缩放与 TSV 词框；兼容 OpenAI 格式的视觉 API（`src/ai_vision.c`）：**`Ask AI` 视觉副驾（`Ctrl+K`）**（5 个快捷预设、多轮对话、代码块提取、贴图为 Markdown 卡片）、**`AI脱敏` 语义隐私打码**（结合 OCR 词框精准遮挡中文姓名、邮箱与手机号）、**公式识别**（**实时 Pango Unicode 数学预览** + 纯 C `LaTeX` → `Typst` / `AsciiMath` / `MathML`）、**表格识别**（视觉 API + 离线 Tesseract TSV 回退 → `GtkTreeView`、TSV/MD 复制、`.csv` 与纯 C `zlib` `.xlsx` OpenXML 导出，经 LibreOffice 验证）以及**保留排版的 AI 截图翻译**（`Ctrl+Q`，边缘中值取色 + 二分字号自动换行拟合） |
| **视觉 Diff 与区域变动监控** | **视觉 Diff 对比器**（`src/diff.c`，`sholuna diff [imgA imgB]`）：卷帘对比 / 洋葱皮 / 热力图三种模式，实时显示变动像素数、百分比与青色 bbox，支持复制/贴图；**区域变动监控**（`src/watch.c`，`sholuna watch`）：点击穿透绿框、深色脉冲 HUD 与阈值微调框、AVX2 `simd_diff_count_rgb24` 检测、防抖自动保存并异步写入 OCR 索引 |
| **SQLite FTS5 图库、动作与月光琉璃 UI** | 双分页**历史图库与贴图/Diff/工作区管理器**（`880×580`、悬浮胶囊分页标签、**3 列 `16px` 圆角 `.sholuna-card` 网格**、**SQLite FTS5 trigram 全文 OCR 检索** + 短词 `LIKE` 回退、星标收藏、标签、异步后台索引器、`重建索引`、`↻ 重新编辑矢量标注 (.slna)`、`Esc` 关闭）；**自定义动作**（`~/.config/sholuna/actions.ini`，`{file}/{dir}/{w}/{h}` 安全转义模板 + GUI 编辑器 + 浮层 `···` / `Shift+A`）；**真 RGBA 透明圆角悬浮 HUD**（录屏 / 区域监控 / 长截图 / 贴图工具栏与搜字条，柔和弥散阴影、等宽计时、珊瑚渐变开始钮、禁用态置灰）、Ayatana AppIndicator 托盘、可拖动 `44×44` 快捷悬浮球、**默认月光琉璃浅色 + 实时热切换暗夜磨砂深色主题**（`10–18px` 圆角胶囊/超椭圆设计、60fps ease-out 零空载微动效）及 **7 分页卡片化侧栏偏好设置**（`sholuna prefs`，`840×620`，上下滑动切页、主题切换、快捷键状态翠绿 `✓` 着色） |

---

## 依赖安装

按需调用的运行时工具：`tesseract`（含 `chi_sim`/`eng` 语言包）、`ffmpeg`、`ffprobe`、`curl`、`notify-send`、`xdg-open`、`pactl`（PipeWire/PulseAudio 音频录制），以及可选的 `libqrencode.so.4`（`qrencode`，用于二维码生成与自测 #16）。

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

> 说明：`cairo-svg` 已随 `cairo-devel` / `libcairo2-dev` / `cairo` 一并提供。

---

## 构建、测试与安装

```bash
git clone https://github.com/KFCheems/Sholuna.git
cd Sholuna
make
make test       # 运行 30/30 内置自动化自测
make install    # 安装可执行文件、图标与桌面项至 ~/.local
```

启动后台托盘、原生 X11 全局快捷键与 IPC 守护进程：
```bash
sholuna daemon
```

---

## 命令行用法与默认快捷键

```bash
sholuna daemon                 # 启动后台托盘 + X11 全局快捷键 + IPC 守护进程
sholuna snip | snip-copy | delay [秒] | pin | restore-pin | pin-window
sholuna long | record | ocr | translate | ask | watch | color | ball
sholuna diff [图A 图B] | reedit <png> | search <关键词>
sholuna ws-save <名称> | ws-load <名称> | ws-list
sholuna gallery | prefs | whiteboard | formula | table | qrgen | action <名称>
sholuna close-pins | toggle-pins | toggle-hotkeys | unclickthrough | quit
sholuna full [--auto|--file|--image] [--2x] [--beautify] [--fmt ext] [输出路径]
sholuna copy <路径>            # 智能无损复制（聊天发文件 / 网页与编辑器直贴 PNG）
sholuna copy-file <路径>       # 仅以无损 PNG 文件 URI 写入剪贴板
sholuna copy-image <路径>      # 仅以无损 PNG 图像字节写入剪贴板
sholuna --bench                # 运行内置 1080p 性能基准测试套装
sholuna --self-test            # 运行自动化验证套件（30/30）
sholuna --version
```

默认全局快捷键（由 `sholuna daemon` 通过原生 X11 `XGrabKey` 捕获，可在「偏好设置 → 快捷键」修改）：

| 快捷键 | 功能 |
| :--- | :--- |
| `Ctrl+1` | 交互式无损截图（默认防压缩） |
| `Alt+1` | 延时截图（默认 3 秒） |
| `Ctrl+Alt+1` | 截屏并直接复制 |
| `Ctrl+2` | 贴图剪贴板图片 / 文本 / Markdown / HEX 色卡 |
| `Ctrl+3` | 还原上次关闭的贴图 |
| `Alt+2` | 关闭全部未锁定贴图（移入回收站） |
| `Ctrl+Shift+2` | 显示 / 隐藏全部悬浮贴图 |
| `Ctrl+Alt+O` | 区域离线中英文 OCR |
| `Ctrl+Alt+G` | 区域 GIF / MP4 / WebP / APNG 录屏 |
| `Ctrl+Alt+Q` | AI 截图翻译（支持原地贴图） |

截图浮层内快捷键：
- **标注工具**：`Ctrl+E`/`V` 选择/移动、`Shift+1`/`1` 矩形↔椭圆、`Shift+2`/`2` 直线、`Shift+3`/`3` 箭头、`Shift+4`/`4` 序号、`Shift+5`/`5` 画笔、`Shift+6`/`6` 荧光笔、`Shift+7`/`7` 马赛克↔模糊、`Shift+8`/`8` 文字、`Shift+9`/`9` 橡皮擦、`Shift+0`/`0` 聚光灯、`Shift+=`/`M` 放大镜（折线、曲线箭头、公式 `Σ`、表格 `田` 等位于工具栏及 `···` 更多浮层）。
- **动作操作**：`L` 长截图、`G` 录屏、`Shift+C`/`O` OCR、`Ctrl+Q` AI 翻译、`Ctrl+K` Ask AI 视觉副驾、`D` Figma 智能像素测距（选定区域后）、`Q` 二维码/条码、`B` 美化开关、`Shift+B` 切换美化预设、`Shift+A` 自定义动作菜单、`Tab`/`Ctrl+T` 贴图、`Ctrl+S` 多格式保存（含 `.svg`）、`Ctrl+Shift+S` 快速保存（自动生成 `.slna` 侧车）、`Ctrl+C`/`Enter` 复制、`Ctrl+Shift+C` 防压缩文件复制、`Ctrl+Alt+C` PNG 图像复制、`Ctrl+Z`/`Ctrl+Y`/`Ctrl+Shift+Z` 撤销/重做/清空、`Space` 隐/显工具栏、`Esc`/`Ctrl+W` 取消。
- **精确控制**：`F` 切换选区形状（矩形/圆角/椭圆/套索）、`Shift+F` 切换预设尺寸、双击高亮元素直复制、`W/A/S/D` 1px 光标微调、`R` 重复上次选区、滚轮与 `[`/`]` 切换父/子元素层级、选区前 `Tab` 切换探测模式、方向键移动 / `Shift+方向键` 缩小 / `Ctrl+方向键` 扩展、`,`/`.` 切换快照、`Alt` 显/隐放大镜、`Shift` 切换颜色格式、`C` 复制颜色、`Alt+C` 复制坐标。

悬浮贴图内快捷键：
- **图像变换**：`1`/`2` 旋转 ±90°、`3`/`4` 水平/垂直翻转、`5` 灰度、`6` 反色、`7`/`8` 亮度 ±10%、`0` 重置、`=`/`-` 缩放 ±10%、`K` 贴图内裁剪、方向键 1px 移动。
- **状态交互**：`Ctrl+F` 贴图内实时 OCR 搜索（`Enter`/`Shift+Enter` 跳转）、`Space` 进入标注（或暂停/播放动图）、`E` 标注、`R`/双击切换缩略图、`L` 锁定、`H` 隐藏标注、`Y` 阴影开关、`V` 隐藏其他贴图、`Tab` 切换贴图、`X` 鼠标穿透、`Ctrl+V` 从剪贴板替换、`Ctrl+Shift+S` 快存、`Ctrl+Shift+P` 偏好设置、`Esc`/`Ctrl+W` 关闭至回收站、`Ctrl+D`/`Shift+Esc`/`Delete` 彻底销毁。

---

## 源码结构

```text
src/
├── sholuna.h      # 公共数据结构、配置定义与模块接口 (v5.3.0)
├── main.c         # Unix-socket IPC 守护进程、CLI 与 --bench/30 项 --self-test 自测
├── hotkey.c       # 原生 X11 XGrabKey 快捷键引擎与全屏窗口保护
├── theme.c        # 统一深色磨砂 GTK3 CSS、暗色窗口/菜单辅助与快捷悬浮球
├── config.c       # 原子写入 INI 配置与多格式历史扫描
├── simd.c         # 16 个运行时 AVX2 SIMD 加速核（行 SAD、模糊、差异热力、二维码阈值等）
├── index.c        # SQLite3 FTS5 trigram OCR 全文索引、收藏、标签与异步队列
├── actions.c      # 自定义动作加载/执行（{file}/{dir}/{w}/{h}）与编辑器
├── capture.c      # MIT-SHM X11 屏幕采集、窗口矩形探测与 5 帧快照环
├── detect.c       # AT-SPI2（8ms 预算）+ 纯 C 像素 UI 元素融合探测
├── png_io.c       # libpng/cairo-svg/Glycin/cairo-pdf 导出、遮罩、Lanczos-3 与 8 套美化预设
├── clipboard.c    # 原生 X11 智能分应用 SelectionRequest + INCR 剪贴板拥有者
├── qr.c           # 纯 C ISO/IEC 18004 QR v1–40 + Code128/EAN-13/UPC-A/Code39 + 二维码生成
├── annotate.c     # 17+ 矢量标注、贝塞尔曲线箭头、富样式文字、局部橡皮与 .slna 侧车
├── ocr.c          # Tesseract LSTM 封装（深色反色、自适应缩放与 TSV 词框）
├── ai_vision.c    # OpenAI 兼容视觉 API：Ask AI 副驾、AI脱敏、公式与表格（.xlsx/CSV/MD）
├── translate.c    # 排版感知 AI 翻译（背景中值采样 + 二分自动换行拟合）
├── diff.c         # 视觉 Diff 对比器（卷帘 / 洋葱皮 / 热力图 + bbox 统计）
├── workspace.c    # 持久化贴图工作区（清单 + PNG + .slna 侧车）
├── watch.c        # 区域变动监控（穿透绿框、SIMD 差异检测、自动保存）
├── overlay.c      # 全屏截图浮层、精简主栏 + ··· 浮层、测距、.slna 重编、放大镜与扫码横幅
├── pin.c          # 悬浮贴图：Ctrl+F 搜字、分组、19 工具栏、裁剪、Diff、合并、动图/MD/白板
├── longshot.c     # 纵/横向 AVX2 金字塔 + cmpMask 拼接、吸顶栏保护与裁剪/分段/PDF
├── recorder.c     # ffmpeg x11grab + VAAPI H.264 GPU + 音频混音 + 暂停/画笔/摄像头/APNG/裁剪
├── gallery.c      # 深色双分页 3 列 FTS5 历史图库、.slna 重编与贴图/Diff/工作区管理器
└── tray.c         # Ayatana AppIndicator 托盘与 7 分页卡片化偏好设置
```

## 开源协议

[MIT](LICENSE) © 2026 KFCheems

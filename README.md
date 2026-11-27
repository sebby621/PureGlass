# PureGlass

A minimal, zero-bloat native **Windows 11 (x64)** image viewer inspired by ImageGlass — built in C++20 directly on **Win32 + Direct2D + DirectWrite + Windows Imaging Component (WIC)**.

- **Built specifically for Windows 11 (x64)** (`PerMonitorV2` DPI-aware, Windows 11 dark titlebar via DWM, native WIC + Direct2D `ID2D1DeviceContext5` SVG rendering)
- **Zero ads, zero telemetry, zero network calls**
- **Zero external runtime dependencies** (no .NET, no WebView2, no ImageMagick DLLs — a single portable `PureGlass.exe`)
- **Instant cold startup** — decodes the requested image in parallel with window/GPU init before scanning the folder
- **Bottom Thumbnail Strip** — asynchronous GPU-cached thumbnail gallery strip (`G` to toggle) with smooth wheel scrolling and hover filename tooltips
- **Native SVG Support** — renders crisp scalable `.svg` vector graphics via Windows Direct2D SVG without Chromium/WebView2
- **Interactive Crop Tool** — rule-of-thirds overlay, 8 drag/resize handles (`Shift` = 1:1 square lock), live pixel dimension readout, **Save As** (PNG/JPEG/BMP/TIFF) or **Copy** to clipboard (`C` to toggle)
- **Multi-threaded neighbor pre-caching & non-locking file reads** — rename, edit, or delete files while viewing them
- **Broad native format support** — JPG, PNG, GIF (animated with full frame compositing), BMP, ICO, TIFF, WebP, HEIC/HEIF, AVIF, **SVG**, JXR, DDS, plus any Windows WIC codec extensions installed on your PC
- **EXIF auto-orientation** — vertical phone photos automatically display upright

---

## Download & Quick Start

1. Download `PureGlass.exe` (or `PureGlass-Portable-x64.zip`) from the [**Releases**](https://github.com/sebby621/PureGlass/releases) page, or build from source below.
2. Run `PureGlass.exe` directly — or drag and drop any image or folder onto it.
   - *Windows SmartScreen note:* Because this is an unsigned indie executable, Windows may show *"Windows protected your PC"* on first launch. Click **More info → Run anyway**, or inspect and compile from source using `build.ps1`.
3. *(Optional)* Register in Windows **Open With** and **Default Apps** (current user only, no Admin needed):
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\register-file-associations.ps1
   ```
   To remove associations later:
   ```powershell
   powershell -ExecutionPolicy Bypass -File .\scripts\unregister-file-associations.ps1
   ```

---

## Building from Source

Requires WinLibs MinGW-w64 UCRT (`winget install BrechtSanders.WinLibs.POSIX.UCRT`):

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

Output: `build\PureGlass.exe` (64-bit PE32+ executable)

---

## Keyboard & Mouse Controls

| Action | Shortcut |
| :--- | :--- |
| Previous / Next image | `Left` / `Right`, `A` / `D`, `PgUp` / `PgDn`, Mouse Back/Forward, `Alt + Wheel` |
| First / Last image | `Home` / `End` |
| Zoom at cursor | `Mouse Wheel`, `+` / `-` |
| Pan zoomed image | `Left Drag`, `Ctrl + Wheel` (vertical), `Shift + Wheel` (horizontal) |
| Toggle Fit ↔ 100% | `Double-Click` |
| Fit to Window / 100% Actual Size | `0` / `1` *(hold `Shift+0` to scale small images up)* |
| Reset View | `Middle-Click` |
| Rotate CW / CCW | `R` / `L` (or `Ctrl + Right` / `Ctrl + Left`) |
| Flip Horizontal / Vertical | `H` / `V` |
| **Crop Mode** (Save / Copy / Cancel; `Shift` = 1:1) | `C` (`Enter` / `Ctrl+C` / `Esc`) |
| **Toggle Thumbnail Strip** | `G` *(scroll wheel over strip to scroll thumbnails)* |
| **Toggle Checkerboard Grid** | `B` |
| Toggle Floating Toolbar | `T` |
| Fullscreen / Frameless | `F` or `F11` (or `Alt+Enter`) / `F10` |
| Always on Top | `Ctrl + T` |
| Animated GIF Play/Pause / Step Frame | `Space` / `.` & `,` |
| Open File / Reveal in Explorer | `Ctrl + O` / `Ctrl + E` |
| Copy Image / Copy Path / Paste Image | `Ctrl + C` / `Ctrl + Shift + C` / `Ctrl + V` |
| Reload from Disk | `F5` |
| Move to Recycle Bin | `Delete` |
| Right-Click Context Menu | `Right-Click` |
| Shortcuts Overlay | `F1` or `?` |
| Exit Fullscreen / Frameless / Crop / Close App | `Esc` |

---

## License

Licensed under the [MIT License](LICENSE). Inspired by the clean viewing workflow of ImageGlass, built from scratch in native C++20 for Windows 11.

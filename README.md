# PureGlass

A minimal, zero-bloat native Windows 11 image viewer inspired by ImageGlass — built in C++20 directly on **Win32 + Direct2D + DirectWrite + Windows Imaging Component (WIC)**.

- **Zero ads, zero telemetry, zero network calls**
- **Zero external runtime dependencies** (no .NET, no WebView2, no ImageMagick DLLs — a single portable `PureGlass.exe`)
- **Instant cold startup** — decodes the requested image first before asynchronously scanning the folder
- **Multi-threaded neighbor pre-caching** — pre-decodes adjacent images in the background for instant folder browsing
- **Non-locking file reads** — rename, edit, or delete files while viewing them
- **Broad native format support** — JPG, PNG, GIF (animated with full frame compositing), BMP, ICO, TIFF, WebP, HEIC/HEIF, AVIF, JXR, DDS, plus any Windows WIC codec extensions installed on your PC
- **EXIF auto-orientation** — vertical phone photos automatically display upright
- **GPU-accelerated rendering** — smooth cursor-anchored zoom, crisp pixel view at >= 300% zoom, toggleable checkerboard grid, and Kobe Dark UI

---

## Quick Start

1. Run `build\PureGlass.exe` (or drop any image/folder onto it).
2. *(Optional)* Register in Windows **Open With** and **Default Apps** (current user only, no Admin needed):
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

Output: `build\PureGlass.exe`

---

## Keyboard & Mouse Controls

| Action | Shortcut |
| :--- | :--- |
| Previous / Next image | `Left` / `Right`, `A` / `D`, `PgUp` / `PgDn`, Mouse Back/Forward, `Alt + Wheel` |
| First / Last image | `Home` / `End` |
| Zoom at cursor | `Mouse Wheel`, `+` / `-` |
| Pan zoomed image | `Left Drag`, `Ctrl + Wheel` (vertical), `Shift + Wheel` (horizontal) |
| Toggle Fit ↔ 100% | `Double-Click` |
| Fit to Window / 100% Actual Size | `0` (or `B`) / `1` *(hold `Shift+0` to scale small images up)* |
| Reset View | `Middle-Click` |
| Rotate CW / CCW | `R` / `L` (or `Ctrl + Right` / `Ctrl + Left`) |
| Flip Horizontal / Vertical | `H` / `V` |
| Fullscreen / Frameless | `F` or `F11` (or `Alt+Enter`) / `F10` |
| Toggle HUD Toolbar / Checkerboard | `T` / `G` |
| Always on Top | `Ctrl + T` |
| Animated GIF Play/Pause / Step Frame | `Space` / `.` & `,` |
| Open File / Reveal in Explorer | `Ctrl + O` / `Ctrl + E` |
| Copy Image / Copy Path / Paste Image | `Ctrl + C` / `Ctrl + Shift + C` / `Ctrl + V` |
| Reload from Disk | `F5` |
| Move to Recycle Bin | `Delete` |
| Right-Click Context Menu | `Right-Click` |
| Shortcuts Overlay | `F1` or `?` |
| Exit Fullscreen / Frameless / Close App | `Esc` |

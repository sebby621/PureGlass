#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

#include "image_loader.h"
#include "renderer.h"

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

namespace {

constexpr wchar_t kWindowClass[] = L"PureGlassMainWindow";
constexpr UINT_PTR kTimerAnim  = 1;
constexpr UINT_PTR kTimerToast = 2;

enum MenuCmd : UINT {
    IDM_OPEN = 1001,
    IDM_REVEAL,
    IDM_NEXT,
    IDM_PREV,
    IDM_FIT,
    IDM_ACTUAL,
    IDM_ROT_CW,
    IDM_ROT_CCW,
    IDM_FLIP_H,
    IDM_FLIP_V,
    IDM_COPY_IMG,
    IDM_COPY_PATH,
    IDM_PASTE_IMG,
    IDM_TOGGLE_HUD,
    IDM_TOGGLE_GRID,
    IDM_FULLSCREEN,
    IDM_FRAMELESS,
    IDM_TOPMOST,
    IDM_REFRESH,
    IDM_DELETE,
    IDM_HELP,
    IDM_EXIT
};

std::wstring GetParentDir(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    return path.substr(0, pos);
}

std::wstring GetFileNameOnly(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return path;
    return path.substr(pos + 1);
}

std::wstring NormalizeFullPath(const std::wstring& input) {
    if (input.empty()) return L"";
    DWORD needed = GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
    if (needed == 0) return input;
    std::wstring buf(needed, L'\0');
    DWORD written = GetFullPathNameW(input.c_str(), needed, buf.data(), nullptr);
    if (written == 0) return input;
    buf.resize(written);
    return buf;
}

std::wstring FormatSizeText(uint64_t bytes) {
    wchar_t buf[64];
    if (bytes < 1024ull) swprintf(buf, 64, L"%llu B", static_cast<unsigned long long>(bytes));
    else if (bytes < 1024ull * 1024ull) swprintf(buf, 64, L"%.1f KB", bytes / 1024.0);
    else swprintf(buf, 64, L"%.2f MB", bytes / (1024.0 * 1024.0));
    return buf;
}

std::wstring GetIniPath() {
    wchar_t appData[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\PureGlass";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\pureglass.ini";
    }
    return L"";
}

class PureGlassApp {
public:
    LARGE_INTEGER startQpc{};
    LARGE_INTEGER qpcFreq{};
    bool benchMode = false;
    std::wstring benchOutputFile;

    HWND hwnd = nullptr;
    Renderer renderer;
    ImageLoaderService loader;

    std::vector<std::wstring> folderFiles;
    std::wstring currentFolder;
    std::wstring currentPath;
    int currentIndex = -1;
    uint64_t generation = 0;

    std::shared_ptr<DecodedImage> currentImage;
    size_t currentFrame = 0;
    bool animPaused = false;
    bool isLoading = false;
    std::wstring errorText;

    // Window mode states
    bool isFullscreen = false;
    bool isFrameless = false;
    bool isTopMost = false;
    DWORD savedStyle = WS_OVERLAPPEDWINDOW;
    DWORD savedExStyle = 0;
    WINDOWPLACEMENT savedPlacement{};

    // Mouse interaction state
    bool isDragging = false;
    bool trackingMouse = false;
    POINT dragLastPt{};
    bool hudBeforeFullscreen = true;

    void LoadPrefs(int& outW, int& outH) {
        outW = 1180;
        outH = 760;
        std::wstring ini = GetIniPath();
        if (ini.empty()) return;
        outW = std::clamp<int>(GetPrivateProfileIntW(L"Window", L"Width", 1180, ini.c_str()), 480, 3840);
        outH = std::clamp<int>(GetPrivateProfileIntW(L"Window", L"Height", 760, ini.c_str()), 360, 2160);
        renderer.SetShowHud(GetPrivateProfileIntW(L"View", L"ShowHud", 1, ini.c_str()) != 0);
        renderer.SetShowCheckerboard(GetPrivateProfileIntW(L"View", L"Checkerboard", 1, ini.c_str()) != 0);
    }

    void SavePrefs() {
        if (benchMode) return;
        std::wstring ini = GetIniPath();
        if (ini.empty()) return;
        if (!isFullscreen && !isFrameless && hwnd && !IsIconic(hwnd) && !IsZoomed(hwnd)) {
            RECT rc{};
            if (GetWindowRect(hwnd, &rc)) {
                wchar_t buf[32];
                swprintf(buf, 32, L"%d", static_cast<int>(rc.right - rc.left));
                WritePrivateProfileStringW(L"Window", L"Width", buf, ini.c_str());
                swprintf(buf, 32, L"%d", static_cast<int>(rc.bottom - rc.top));
                WritePrivateProfileStringW(L"Window", L"Height", buf, ini.c_str());
            }
        }
        WritePrivateProfileStringW(L"View", L"ShowHud", renderer.GetShowHud() ? L"1" : L"0", ini.c_str());
        WritePrivateProfileStringW(L"View", L"Checkerboard", renderer.GetShowCheckerboard() ? L"1" : L"0", ini.c_str());
    }

    RenderStatusInfo BuildStatus() const {
        RenderStatusInfo s;
        s.fileName = GetFileNameOnly(currentPath);
        if (currentImage && currentImage->ok) {
            s.formatName = currentImage->formatName;
            s.imgWidth = currentImage->width;
            s.imgHeight = currentImage->height;
            s.fileSize = currentImage->fileSize;
            s.isAnimated = currentImage->IsAnimated();
            s.isAnimPaused = animPaused;
            s.currentFrame = currentFrame;
            s.totalFrames = currentImage->frames.size();
        }
        s.currentIndex = currentIndex;
        s.totalCount = static_cast<int>(folderFiles.size());
        s.isFullscreen = isFullscreen;
        s.isFrameless = isFrameless;
        s.isLoading = isLoading;
        s.errorText = errorText;
        return s;
    }

    void UpdateTitle() {
        if (!hwnd) return;
        if (!currentImage || !currentImage->ok) {
            if (!currentPath.empty() && isLoading) {
                std::wstring t = GetFileNameOnly(currentPath) + L"  —  PureGlass";
                SetWindowTextW(hwnd, t.c_str());
            } else {
                SetWindowTextW(hwnd, L"PureGlass");
            }
            return;
        }

        wchar_t buf[512];
        int zoomPct = static_cast<int>(std::round(renderer.GetZoom() * 100.0f));
        std::wstring fname = GetFileNameOnly(currentPath);
        std::wstring sizeStr = FormatSizeText(currentImage->fileSize);

        if (currentIndex >= 0 && !folderFiles.empty()) {
            swprintf(buf, 512, L"%ls  [%d/%zu]  %u\u00D7%u  %ls  %d%%  \u2014  PureGlass",
                     fname.c_str(), currentIndex + 1, folderFiles.size(),
                     currentImage->width, currentImage->height, sizeStr.c_str(), zoomPct);
        } else {
            swprintf(buf, 512, L"%ls  %u\u00D7%u  %ls  %d%%  \u2014  PureGlass",
                     fname.c_str(), currentImage->width, currentImage->height, sizeStr.c_str(), zoomPct);
        }
        SetWindowTextW(hwnd, buf);
    }

    void RequestRedraw() {
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    }

    void TriggerToast(const std::wstring& msg) {
        renderer.ShowToast(msg, 1250);
        SetTimer(hwnd, kTimerToast, 1300, nullptr);
        RequestRedraw();
    }

    void StopAnimTimer() {
        if (hwnd) KillTimer(hwnd, kTimerAnim);
    }

    void ScheduleNextAnimFrame() {
        StopAnimTimer();
        if (!currentImage || !currentImage->IsAnimated() || animPaused) return;
        uint32_t delay = currentImage->frames[currentFrame % currentImage->frames.size()].delayMs;
        SetTimer(hwnd, kTimerAnim, std::max<UINT>(20u, delay), nullptr);
    }

    void QueueNeighborPrefetch() {
        if (folderFiles.size() <= 1 || currentIndex < 0) return;
        std::vector<std::wstring> neighbors;
        int n = static_cast<int>(folderFiles.size());
        static const int offsets[] = { 1, -1, 2, -2 };
        for (int off : offsets) {
            int idx = (currentIndex + off) % n;
            if (idx < 0) idx += n;
            if (idx != currentIndex) {
                neighbors.push_back(folderFiles[idx]);
            }
        }
        loader.Prefetch(neighbors);
    }

    void ApplyLoadedImage(const std::shared_ptr<DecodedImage>& img) {
        isLoading = false;
        StopAnimTimer();
        currentFrame = 0;
        animPaused = false;

        if (img && img->ok) {
            currentImage = img;
            errorText.clear();
            renderer.SetImage(img, true);
            if (img->IsAnimated()) {
                ScheduleNextAnimFrame();
            }
        } else {
            currentImage.reset();
            renderer.ClearImage();
            errorText = img && !img->error.empty() ? img->error : L"Unable to open image";
        }

        UpdateTitle();
        RequestRedraw();
        QueueNeighborPrefetch();
    }

    void OpenPath(const std::wstring& rawPath, bool rescanFolder = true) {
        if (rawPath.empty()) return;
        std::wstring path = NormalizeFullPath(rawPath);
        DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            errorText = L"File not found: " + GetFileNameOnly(path);
            RequestRedraw();
            return;
        }

        // If user dropped or passed a directory, scan it and open the first image!
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
            ++generation;
            currentFolder = path;
            currentPath.clear();
            folderFiles.clear();
            currentIndex = -1;
            isLoading = true;
            errorText.clear();
            loader.RequestFolderScan(path, L"", generation);
            UpdateTitle();
            RequestRedraw();
            return;
        }

        ++generation;
        currentPath = path;
        errorText.clear();

        // Check LRU cache for 0ms instant hit!
        auto cached = loader.GetCached(path);
        if (cached && cached->ok) {
            ApplyLoadedImage(cached);
        } else {
            isLoading = true;
            loader.RequestLoad(path, generation);
            UpdateTitle();
        }

        std::wstring dir = GetParentDir(path);
        if (rescanFolder || _wcsicmp(dir.c_str(), currentFolder.c_str()) != 0 || folderFiles.empty()) {
            currentFolder = dir;
            folderFiles.clear();
            currentIndex = -1;
            loader.RequestFolderScan(dir, path, generation);
        }
    }

    void NavigateBy(int delta) {
        if (folderFiles.empty()) return;
        int n = static_cast<int>(folderFiles.size());
        if (n <= 1) return;
        int nextIdx = currentIndex < 0 ? 0 : (currentIndex + delta) % n;
        if (nextIdx < 0) nextIdx += n;
        currentIndex = nextIdx;
        OpenPath(folderFiles[currentIndex], false);
    }

    void NavigateToIndex(int idx) {
        if (folderFiles.empty()) return;
        int n = static_cast<int>(folderFiles.size());
        currentIndex = std::clamp(idx, 0, n - 1);
        OpenPath(folderFiles[currentIndex], false);
    }

    void OpenFileDialog() {
        std::wstring filter = BuildOpenFileFilter();
        std::vector<wchar_t> fileBuf(32768, L'\0');
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd;
        ofn.lpstrFilter = filter.c_str();
        ofn.lpstrFile = fileBuf.data();
        ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
        ofn.lpstrInitialDir = currentFolder.empty() ? nullptr : currentFolder.c_str();
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
        if (GetOpenFileNameW(&ofn)) {
            OpenPath(fileBuf.data(), true);
        }
    }

    void RevealInExplorer() {
        if (currentPath.empty() || currentPath == L"Clipboard") return;
        std::wstring args = L"/select,\"" + currentPath + L"\"";
        ShellExecuteW(hwnd, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
    }

    void CopyPathToClipboard() {
        if (currentPath.empty() || currentPath == L"Clipboard") return;
        if (!OpenClipboard(hwnd)) return;
        EmptyClipboard();
        size_t bytes = (currentPath.size() + 1) * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hMem) {
            void* dst = GlobalLock(hMem);
            if (dst) {
                memcpy(dst, currentPath.c_str(), bytes);
                GlobalUnlock(hMem);
                SetClipboardData(CF_UNICODETEXT, hMem);
            } else {
                GlobalFree(hMem);
            }
        }
        CloseClipboard();
        TriggerToast(L"Copied file path");
    }

    void CopyImageToClipboard() {
        if (!currentImage || !currentImage->ok || currentImage->frames.empty()) return;
        const DecodedFrame& f = currentImage->frames[currentFrame % currentImage->frames.size()];
        if (f.width == 0 || f.height == 0 || f.pixels.empty()) return;

        // Convert premultiplied top-down PBGRA to standard bottom-up 32bpp BI_RGB DIB
        size_t pixelBytes = static_cast<size_t>(f.width) * f.height * 4;
        size_t totalBytes = sizeof(BITMAPINFOHEADER) + pixelBytes;
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, totalBytes);
        if (!hMem) return;

        uint8_t* ptr = static_cast<uint8_t*>(GlobalLock(hMem));
        if (!ptr) {
            GlobalFree(hMem);
            return;
        }

        BITMAPINFOHEADER bih{};
        bih.biSize = sizeof(BITMAPINFOHEADER);
        bih.biWidth = static_cast<LONG>(f.width);
        bih.biHeight = static_cast<LONG>(f.height); // bottom-up
        bih.biPlanes = 1;
        bih.biBitCount = 32;
        bih.biCompression = BI_RGB;
        bih.biSizeImage = static_cast<DWORD>(pixelBytes);
        memcpy(ptr, &bih, sizeof(bih));

        uint8_t* dstPixels = ptr + sizeof(bih);
        for (uint32_t y = 0; y < f.height; ++y) {
            const uint8_t* srcRow = f.pixels.data() + static_cast<size_t>(f.height - 1 - y) * f.width * 4;
            uint8_t* dstRow = dstPixels + static_cast<size_t>(y) * f.width * 4;
            for (uint32_t x = 0; x < f.width; ++x) {
                uint8_t a = srcRow[3];
                if (a == 255 || a == 0) {
                    dstRow[0] = srcRow[0];
                    dstRow[1] = srcRow[1];
                    dstRow[2] = srcRow[2];
                    dstRow[3] = a;
                } else {
                    dstRow[0] = static_cast<uint8_t>(std::min<int>(255, (srcRow[0] * 255 + a / 2) / a));
                    dstRow[1] = static_cast<uint8_t>(std::min<int>(255, (srcRow[1] * 255 + a / 2) / a));
                    dstRow[2] = static_cast<uint8_t>(std::min<int>(255, (srcRow[2] * 255 + a / 2) / a));
                    dstRow[3] = a;
                }
                srcRow += 4;
                dstRow += 4;
            }
        }
        GlobalUnlock(hMem);

        if (OpenClipboard(hwnd)) {
            EmptyClipboard();
            if (!SetClipboardData(CF_DIB, hMem)) {
                GlobalFree(hMem);
            }
            CloseClipboard();
            TriggerToast(L"Copied image");
        } else {
            GlobalFree(hMem);
        }
    }

    void PasteImageFromClipboard() {
        auto img = DecodeImageFromClipboard(hwnd);
        if (img && img->ok) {
            ++generation;
            currentPath = L"Clipboard";
            currentFolder.clear();
            folderFiles.clear();
            currentIndex = -1;
            ApplyLoadedImage(img);
            TriggerToast(L"Pasted clipboard image");
        } else {
            TriggerToast(L"No image in clipboard");
        }
    }

    void MoveCurrentToRecycleBin() {
        if (currentPath.empty() || currentPath == L"Clipboard") return;

        std::wstring pathDoubleNull = currentPath;
        pathDoubleNull.push_back(L'\0');
        pathDoubleNull.push_back(L'\0');

        SHFILEOPSTRUCTW op{};
        op.hwnd = hwnd;
        op.wFunc = FO_DELETE;
        op.pFrom = pathDoubleNull.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;

        if (SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted) {
            loader.Invalidate(currentPath);
            if (currentIndex >= 0 && currentIndex < static_cast<int>(folderFiles.size())) {
                folderFiles.erase(folderFiles.begin() + currentIndex);
                if (folderFiles.empty()) {
                    currentPath.clear();
                    currentIndex = -1;
                    currentImage.reset();
                    renderer.ClearImage();
                    UpdateTitle();
                    TriggerToast(L"Moved to Recycle Bin");
                } else {
                    if (currentIndex >= static_cast<int>(folderFiles.size())) {
                        currentIndex = static_cast<int>(folderFiles.size()) - 1;
                    }
                    OpenPath(folderFiles[currentIndex], false);
                    TriggerToast(L"Moved to Recycle Bin");
                }
            } else {
                currentPath.clear();
                currentImage.reset();
                renderer.ClearImage();
                UpdateTitle();
                TriggerToast(L"Moved to Recycle Bin");
            }
        }
    }

    void ToggleFullscreen() {
        if (!isFullscreen) {
            if (!isFrameless) {
                savedStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
                savedExStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
                savedPlacement.length = sizeof(savedPlacement);
                GetWindowPlacement(hwnd, &savedPlacement);
            }
            hudBeforeFullscreen = renderer.GetShowHud();
            renderer.SetShowHud(false);
            isFullscreen = true;
            isFrameless = false;

            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
            SetWindowLongPtrW(hwnd, GWL_STYLE, savedStyle & ~(WS_CAPTION | WS_THICKFRAME));
            SetWindowPos(hwnd, isTopMost ? HWND_TOPMOST : HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            TriggerToast(L"Fullscreen (F or Esc to exit)");
        } else {
            isFullscreen = false;
            renderer.SetShowHud(hudBeforeFullscreen);
            SetWindowLongPtrW(hwnd, GWL_STYLE, savedStyle);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, savedExStyle);
            SetWindowPlacement(hwnd, &savedPlacement);
            SetWindowPos(hwnd, isTopMost ? HWND_TOPMOST : HWND_NOTOPMOST,
                         0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        }
        if (renderer.IsFitMode()) renderer.FitToWindow(false);
        RequestRedraw();
    }

    void ToggleFrameless() {
        if (isFullscreen) ToggleFullscreen();
        if (!isFrameless) {
            savedStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
            savedExStyle = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
            savedPlacement.length = sizeof(savedPlacement);
            GetWindowPlacement(hwnd, &savedPlacement);
            isFrameless = true;
            SetWindowLongPtrW(hwnd, GWL_STYLE, (savedStyle & ~(WS_CAPTION | WS_SYSMENU)) | WS_POPUP | WS_THICKFRAME);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            TriggerToast(L"Frameless Mode (F10 or Esc to exit)");
        } else {
            isFrameless = false;
            SetWindowLongPtrW(hwnd, GWL_STYLE, savedStyle);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, savedExStyle);
            SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            TriggerToast(L"Standard Window");
        }
        RequestRedraw();
    }

    void ToggleTopMost() {
        isTopMost = !isTopMost;
        SetWindowPos(hwnd, isTopMost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        TriggerToast(isTopMost ? L"Always on Top: On" : L"Always on Top: Off");
    }

    void ExecuteHudAction(HudAction act) {
        switch (act) {
            case HudAction::OpenFile:    OpenFileDialog(); break;
            case HudAction::Prev:        NavigateBy(-1); break;
            case HudAction::Next:        NavigateBy(1); break;
            case HudAction::ZoomOut:     renderer.ZoomByCenter(1.0f / 1.25f); UpdateTitle(); RequestRedraw(); break;
            case HudAction::ZoomIn:      renderer.ZoomByCenter(1.25f); UpdateTitle(); RequestRedraw(); break;
            case HudAction::ActualSize:  renderer.SetActualSize(); UpdateTitle(); TriggerToast(L"100% Actual Size"); break;
            case HudAction::Fit:         renderer.FitToWindow(false); UpdateTitle(); TriggerToast(L"Fit to Window"); break;
            case HudAction::RotateLeft:  renderer.RotateCCW(); UpdateTitle(); RequestRedraw(); break;
            case HudAction::RotateRight: renderer.RotateCW(); UpdateTitle(); RequestRedraw(); break;
            case HudAction::FlipH:       renderer.FlipHorizontal(); RequestRedraw(); break;
            case HudAction::Checkerboard:
                renderer.SetShowCheckerboard(!renderer.GetShowCheckerboard());
                TriggerToast(renderer.GetShowCheckerboard() ? L"Checkerboard: On" : L"Checkerboard: Off");
                break;
            case HudAction::Fullscreen:  ToggleFullscreen(); break;
            case HudAction::Help:
                renderer.SetShowHelp(!renderer.GetShowHelp());
                RequestRedraw();
                break;
            default: break;
        }
    }

    void ShowContextMenu(POINT screenPt) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;

        bool hasImg = renderer.HasImage();
        bool hasFile = !currentPath.empty() && currentPath != L"Clipboard";
        bool hasMulti = folderFiles.size() > 1;

        AppendMenuW(menu, MF_STRING, IDM_OPEN, L"Open File...\tCtrl+O");
        AppendMenuW(menu, MF_STRING | (hasFile ? 0 : MF_GRAYED), IDM_REVEAL, L"Reveal in Explorer\tCtrl+E");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (hasMulti ? 0 : MF_GRAYED), IDM_NEXT, L"Next Image\tRight");
        AppendMenuW(menu, MF_STRING | (hasMulti ? 0 : MF_GRAYED), IDM_PREV, L"Previous Image\tLeft");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (hasImg ? 0 : MF_GRAYED), IDM_FIT, L"Fit to Window\t0");
        AppendMenuW(menu, MF_STRING | (hasImg ? 0 : MF_GRAYED), IDM_ACTUAL, L"Actual Size (100%)\t1");
        AppendMenuW(menu, MF_STRING | (hasImg ? 0 : MF_GRAYED), IDM_ROT_CW, L"Rotate Clockwise\tR");
        AppendMenuW(menu, MF_STRING | (hasImg ? 0 : MF_GRAYED), IDM_ROT_CCW, L"Rotate Counter-Clockwise\tL");
        AppendMenuW(menu, MF_STRING | (hasImg ? 0 : MF_GRAYED), IDM_FLIP_H, L"Flip Horizontal\tH");
        AppendMenuW(menu, MF_STRING | (hasImg ? 0 : MF_GRAYED), IDM_FLIP_V, L"Flip Vertical\tV");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (hasImg ? 0 : MF_GRAYED), IDM_COPY_IMG, L"Copy Image\tCtrl+C");
        AppendMenuW(menu, MF_STRING | (hasFile ? 0 : MF_GRAYED), IDM_COPY_PATH, L"Copy File Path\tCtrl+Shift+C");
        AppendMenuW(menu, MF_STRING, IDM_PASTE_IMG, L"Paste Image\tCtrl+V");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (renderer.GetShowHud() ? MF_CHECKED : 0), IDM_TOGGLE_HUD, L"Show Toolbar\tT");
        AppendMenuW(menu, MF_STRING | (renderer.GetShowCheckerboard() ? MF_CHECKED : 0), IDM_TOGGLE_GRID, L"Checkerboard Grid\tG");
        AppendMenuW(menu, MF_STRING | (isFullscreen ? MF_CHECKED : 0), IDM_FULLSCREEN, L"Fullscreen\tF");
        AppendMenuW(menu, MF_STRING | (isFrameless ? MF_CHECKED : 0), IDM_FRAMELESS, L"Frameless Window\tF10");
        AppendMenuW(menu, MF_STRING | (isTopMost ? MF_CHECKED : 0), IDM_TOPMOST, L"Always on Top\tCtrl+T");
        AppendMenuW(menu, MF_STRING | (hasFile ? 0 : MF_GRAYED), IDM_REFRESH, L"Reload from Disk\tF5");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (hasFile ? 0 : MF_GRAYED), IDM_DELETE, L"Move to Recycle Bin\tDel");
        AppendMenuW(menu, MF_STRING, IDM_HELP, L"Keyboard Shortcuts\tF1");
        AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit\tEsc");

        UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, screenPt.x, screenPt.y, 0, hwnd, nullptr);
        DestroyMenu(menu);
        HandleCommand(cmd);
    }

    void HandleCommand(UINT cmd) {
        switch (cmd) {
            case IDM_OPEN:        OpenFileDialog(); break;
            case IDM_REVEAL:      RevealInExplorer(); break;
            case IDM_NEXT:        NavigateBy(1); break;
            case IDM_PREV:        NavigateBy(-1); break;
            case IDM_FIT:         renderer.FitToWindow(false); UpdateTitle(); TriggerToast(L"Fit to Window"); break;
            case IDM_ACTUAL:      renderer.SetActualSize(); UpdateTitle(); TriggerToast(L"100% Actual Size"); break;
            case IDM_ROT_CW:      renderer.RotateCW(); UpdateTitle(); RequestRedraw(); break;
            case IDM_ROT_CCW:     renderer.RotateCCW(); UpdateTitle(); RequestRedraw(); break;
            case IDM_FLIP_H:      renderer.FlipHorizontal(); RequestRedraw(); break;
            case IDM_FLIP_V:      renderer.FlipVertical(); RequestRedraw(); break;
            case IDM_COPY_IMG:    CopyImageToClipboard(); break;
            case IDM_COPY_PATH:   CopyPathToClipboard(); break;
            case IDM_PASTE_IMG:   PasteImageFromClipboard(); break;
            case IDM_TOGGLE_HUD:
                renderer.SetShowHud(!renderer.GetShowHud());
                if (renderer.IsFitMode()) renderer.FitToWindow(false);
                RequestRedraw();
                break;
            case IDM_TOGGLE_GRID:
                renderer.SetShowCheckerboard(!renderer.GetShowCheckerboard());
                TriggerToast(renderer.GetShowCheckerboard() ? L"Checkerboard: On" : L"Checkerboard: Off");
                break;
            case IDM_FULLSCREEN:  ToggleFullscreen(); break;
            case IDM_FRAMELESS:   ToggleFrameless(); break;
            case IDM_TOPMOST:     ToggleTopMost(); break;
            case IDM_REFRESH:
                if (!currentPath.empty() && currentPath != L"Clipboard") {
                    loader.Invalidate(currentPath);
                    OpenPath(currentPath, true);
                    TriggerToast(L"Reloaded");
                }
                break;
            case IDM_DELETE:      MoveCurrentToRecycleBin(); break;
            case IDM_HELP:
                renderer.SetShowHelp(!renderer.GetShowHelp());
                RequestRedraw();
                break;
            case IDM_EXIT:        PostMessageW(hwnd, WM_CLOSE, 0, 0); break;
            default: break;
        }
    }

    void OnKeyDown(WPARAM vk) {
        const bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;

        if (renderer.GetShowHelp()) {
            if (vk == VK_ESCAPE || vk == VK_F1 || vk == VK_OEM_2) {
                renderer.SetShowHelp(false);
                RequestRedraw();
            }
            return;
        }

        if (ctrl && vk == 'O') { OpenFileDialog(); return; }
        if (ctrl && shift && vk == 'C') { CopyPathToClipboard(); return; }
        if (ctrl && vk == 'C') { CopyImageToClipboard(); return; }
        if (ctrl && vk == 'V') { PasteImageFromClipboard(); return; }
        if (ctrl && vk == 'E') { RevealInExplorer(); return; }
        if (ctrl && vk == 'T') { ToggleTopMost(); return; }
        if (ctrl && vk == VK_RIGHT) { renderer.RotateCW(); UpdateTitle(); RequestRedraw(); return; }
        if (ctrl && vk == VK_LEFT)  { renderer.RotateCCW(); UpdateTitle(); RequestRedraw(); return; }
        if (alt && vk == VK_RETURN) { ToggleFullscreen(); return; }

        switch (vk) {
            case VK_RIGHT:
            case VK_NEXT:
            case 'D':
                NavigateBy(1);
                break;
            case VK_LEFT:
            case VK_PRIOR:
            case 'A':
                NavigateBy(-1);
                break;
            case VK_HOME:
                NavigateToIndex(0);
                break;
            case VK_END:
                if (!folderFiles.empty()) NavigateToIndex(static_cast<int>(folderFiles.size()) - 1);
                break;
            case VK_OEM_PLUS:
            case VK_ADD:
                renderer.ZoomByCenter(1.25f);
                UpdateTitle();
                RequestRedraw();
                break;
            case VK_OEM_MINUS:
            case VK_SUBTRACT:
                renderer.ZoomByCenter(1.0f / 1.25f);
                UpdateTitle();
                RequestRedraw();
                break;
            case '0':
            case VK_NUMPAD0:
            case 'B':
                renderer.FitToWindow(shift);
                UpdateTitle();
                TriggerToast(shift ? L"Scale to Fit" : L"Fit to Window");
                break;
            case '1':
            case VK_NUMPAD1:
                renderer.SetActualSize();
                UpdateTitle();
                TriggerToast(L"100% Actual Size");
                break;
            case 'R':
                renderer.RotateCW();
                UpdateTitle();
                RequestRedraw();
                break;
            case 'L':
                renderer.RotateCCW();
                UpdateTitle();
                RequestRedraw();
                break;
            case 'H':
                renderer.FlipHorizontal();
                RequestRedraw();
                break;
            case 'V':
                renderer.FlipVertical();
                RequestRedraw();
                break;
            case 'F':
            case VK_F11:
                ToggleFullscreen();
                break;
            case VK_F10:
                ToggleFrameless();
                break;
            case 'T':
                renderer.SetShowHud(!renderer.GetShowHud());
                if (renderer.IsFitMode()) renderer.FitToWindow(false);
                RequestRedraw();
                break;
            case 'G':
                renderer.SetShowCheckerboard(!renderer.GetShowCheckerboard());
                TriggerToast(renderer.GetShowCheckerboard() ? L"Checkerboard: On" : L"Checkerboard: Off");
                break;
            case VK_F5:
                HandleCommand(IDM_REFRESH);
                break;
            case VK_DELETE:
                MoveCurrentToRecycleBin();
                break;
            case VK_SPACE:
                if (currentImage && currentImage->IsAnimated()) {
                    animPaused = !animPaused;
                    if (animPaused) {
                        StopAnimTimer();
                        TriggerToast(L"Animation Paused");
                    } else {
                        ScheduleNextAnimFrame();
                        TriggerToast(L"Animation Playing");
                    }
                } else {
                    NavigateBy(1);
                }
                break;
            case VK_OEM_PERIOD:
                if (currentImage && currentImage->IsAnimated()) {
                    animPaused = true;
                    StopAnimTimer();
                    currentFrame = (currentFrame + 1) % currentImage->frames.size();
                    renderer.SetFrameIndex(currentFrame);
                    RequestRedraw();
                }
                break;
            case VK_OEM_COMMA:
                if (currentImage && currentImage->IsAnimated()) {
                    animPaused = true;
                    StopAnimTimer();
                    currentFrame = (currentFrame + currentImage->frames.size() - 1) % currentImage->frames.size();
                    renderer.SetFrameIndex(currentFrame);
                    RequestRedraw();
                }
                break;
            case VK_F1:
            case VK_OEM_2: // '?' / '/'
                renderer.SetShowHelp(!renderer.GetShowHelp());
                RequestRedraw();
                break;
            case VK_ESCAPE:
                if (isFullscreen) ToggleFullscreen();
                else if (isFrameless) ToggleFrameless();
                else PostMessageW(hwnd, WM_CLOSE, 0, 0);
                break;
            default:
                break;
        }
    }

    void FinishBenchmarkIfNeeded() {
        if (!benchMode) return;
        LARGE_INTEGER endQpc{};
        QueryPerformanceCounter(&endQpc);
        double elapsedMs = static_cast<double>(endQpc.QuadPart - startQpc.QuadPart) * 1000.0 /
                           static_cast<double>(qpcFreq.QuadPart);

        char report[512];
        int len = snprintf(report, sizeof(report),
                           "PureGlass Benchmark\n"
                           "Startup-to-First-GPU-Frame: %.2f ms\n"
                           "Image: %ux%u (%s)\n"
                           "Frames: %zu\n",
                           elapsedMs,
                           currentImage ? currentImage->width : 0u,
                           currentImage ? currentImage->height : 0u,
                           currentImage && currentImage->ok ? "OK" : "FAILED",
                           currentImage ? currentImage->frames.size() : 0u);

        if (!benchOutputFile.empty()) {
            HANDLE h = CreateFileW(benchOutputFile.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                WriteFile(h, report, static_cast<DWORD>(len), &written, nullptr);
                CloseHandle(h);
            }
        }
        benchMode = false;
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }

    LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
            case WM_ERASEBKGND:
                return 1;

            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                renderer.Render(BuildStatus());
                EndPaint(hwnd, &ps);
                if (benchMode && (currentImage || !errorText.empty())) {
                    FinishBenchmarkIfNeeded();
                }
                return 0;
            }

            case WM_SIZE: {
                UINT w = LOWORD(lParam);
                UINT h = HIWORD(lParam);
                if (w > 0 && h > 0) {
                    UINT dpi = GetDpiForWindow(hwnd);
                    renderer.Resize(w, h, dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f);
                    UpdateTitle();
                    RequestRedraw();
                }
                return 0;
            }

            case WM_DPICHANGED: {
                UINT newDpi = HIWORD(wParam);
                const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left, suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                renderer.Resize(static_cast<uint32_t>(rc.right - rc.left),
                                static_cast<uint32_t>(rc.bottom - rc.top),
                                static_cast<float>(newDpi) / 96.0f);
                RequestRedraw();
                return 0;
            }

            case WM_APP_IMAGE_READY: {
                auto* holder = reinterpret_cast<std::shared_ptr<DecodedImage>*>(lParam);
                uint64_t msgGen = static_cast<uint64_t>(wParam);
                if (holder) {
                    if (msgGen == generation) {
                        ApplyLoadedImage(*holder);
                    }
                    delete holder;
                }
                return 0;
            }

            case WM_APP_FOLDER_READY: {
                auto* res = reinterpret_cast<FolderScanResult*>(lParam);
                if (res) {
                    if (_wcsicmp(res->folderPath.c_str(), currentFolder.c_str()) == 0) {
                        folderFiles = std::move(res->files);
                        currentIndex = res->targetIndex;
                        // If user opened a directory directly, load its first image
                        if (currentPath.empty() && !folderFiles.empty()) {
                            currentIndex = 0;
                            OpenPath(folderFiles[0], false);
                        } else if (currentPath.empty() && folderFiles.empty()) {
                            isLoading = false;
                            errorText = L"No supported images found in this folder";
                        }
                        UpdateTitle();
                        RequestRedraw();
                        QueueNeighborPrefetch();
                    }
                    delete res;
                }
                return 0;
            }

            case WM_TIMER: {
                if (wParam == kTimerAnim) {
                    if (currentImage && currentImage->IsAnimated() && !animPaused) {
                        currentFrame = (currentFrame + 1) % currentImage->frames.size();
                        renderer.SetFrameIndex(currentFrame);
                        RequestRedraw();
                        ScheduleNextAnimFrame();
                    } else {
                        StopAnimTimer();
                    }
                } else if (wParam == kTimerToast) {
                    KillTimer(hwnd, kTimerToast);
                    RequestRedraw();
                }
                return 0;
            }

            case WM_KEYDOWN:
            case WM_SYSKEYDOWN: {
                if (msg == WM_SYSKEYDOWN && wParam == VK_F4) {
                    return DefWindowProcW(hwnd, msg, wParam, lParam);
                }
                OnKeyDown(wParam);
                return 0;
            }

            case WM_MOUSEWHEEL: {
                int delta = GET_WHEEL_DELTA_WPARAM(wParam);
                const bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                const bool alt   = (GetKeyState(VK_MENU) & 0x8000) != 0;

                if (alt) {
                    NavigateBy(delta > 0 ? -1 : 1);
                } else if (ctrl) {
                    renderer.PanBy(0.0f, static_cast<float>(delta) * 0.5f);
                    RequestRedraw();
                } else if (shift) {
                    renderer.PanBy(static_cast<float>(delta) * 0.5f, 0.0f);
                    RequestRedraw();
                } else {
                    POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                    ScreenToClient(hwnd, &pt);
                    float steps = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
                    float factor = std::pow(1.16f, steps);
                    renderer.ZoomBy(factor, static_cast<float>(pt.x), static_cast<float>(pt.y));
                    UpdateTitle();
                    RequestRedraw();
                }
                return 0;
            }

            case WM_MOUSEMOVE: {
                float x = static_cast<float>(GET_X_LPARAM(lParam));
                float y = static_cast<float>(GET_Y_LPARAM(lParam));
                if (!trackingMouse) {
                    TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                    TrackMouseEvent(&tme);
                    trackingMouse = true;
                }
                renderer.SetMousePos(x, y, true);

                if (isDragging) {
                    float dx = x - static_cast<float>(dragLastPt.x);
                    float dy = y - static_cast<float>(dragLastPt.y);
                    dragLastPt.x = static_cast<LONG>(x);
                    dragLastPt.y = static_cast<LONG>(y);
                    renderer.PanBy(dx, dy);
                }
                RequestRedraw();
                return 0;
            }

            case WM_MOUSELEAVE:
                trackingMouse = false;
                renderer.SetMousePos(-1000.0f, -1000.0f, false);
                RequestRedraw();
                return 0;

            case WM_SETCURSOR: {
                if (LOWORD(lParam) == HTCLIENT) {
                    POINT pt{};
                    GetCursorPos(&pt);
                    ScreenToClient(hwnd, &pt);
                    if (isDragging) {
                        SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                    } else if (renderer.HitTest(static_cast<float>(pt.x), static_cast<float>(pt.y)) != HudAction::None) {
                        SetCursor(LoadCursorW(nullptr, IDC_HAND));
                    } else {
                        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                    }
                    return TRUE;
                }
                return DefWindowProcW(hwnd, msg, wParam, lParam);
            }

            case WM_LBUTTONDOWN: {
                float x = static_cast<float>(GET_X_LPARAM(lParam));
                float y = static_cast<float>(GET_Y_LPARAM(lParam));
                HudAction act = renderer.HitTest(x, y);
                if (act != HudAction::None) {
                    ExecuteHudAction(act);
                    return 0;
                }
                // In frameless mode, Alt+LeftDrag or dragging a fitted image moves the window
                if (isFrameless && (((GetKeyState(VK_MENU) & 0x8000) != 0) || renderer.IsFitMode())) {
                    ReleaseCapture();
                    SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
                    return 0;
                }
                if (renderer.HasImage()) {
                    isDragging = true;
                    dragLastPt = { static_cast<LONG>(x), static_cast<LONG>(y) };
                    SetCapture(hwnd);
                }
                return 0;
            }

            case WM_LBUTTONUP:
                if (isDragging) {
                    isDragging = false;
                    ReleaseCapture();
                }
                return 0;

            case WM_LBUTTONDBLCLK: {
                float x = static_cast<float>(GET_X_LPARAM(lParam));
                float y = static_cast<float>(GET_Y_LPARAM(lParam));
                if (renderer.IsPointOverUi(x, y)) return 0;
                if (renderer.HasImage()) {
                    renderer.ToggleFitAndActual();
                    UpdateTitle();
                    RequestRedraw();
                } else {
                    OpenFileDialog();
                }
                return 0;
            }

            case WM_MBUTTONDOWN:
                if (renderer.HasImage()) {
                    renderer.ResetTransform();
                    UpdateTitle();
                    TriggerToast(L"Reset View");
                }
                return 0;

            case WM_XBUTTONDOWN: {
                UINT btn = GET_XBUTTON_WPARAM(wParam);
                if (btn == XBUTTON1) NavigateBy(-1);
                else if (btn == XBUTTON2) NavigateBy(1);
                return TRUE;
            }

            case WM_RBUTTONUP: {
                POINT pt{ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
                ClientToScreen(hwnd, &pt);
                ShowContextMenu(pt);
                return 0;
            }

            case WM_DROPFILES: {
                HDROP hDrop = reinterpret_cast<HDROP>(wParam);
                UINT len = DragQueryFileW(hDrop, 0, nullptr, 0);
                if (len > 0) {
                    std::wstring dropped(len + 1, L'\0');
                    DragQueryFileW(hDrop, 0, dropped.data(), len + 1);
                    dropped.resize(len);
                    OpenPath(dropped, true);
                }
                DragFinish(hDrop);
                return 0;
            }

            case WM_CLOSE:
                SavePrefs();
                StopAnimTimer();
                loader.Stop();
                DestroyWindow(hwnd);
                return 0;

            case WM_DESTROY:
                renderer.Shutdown();
                PostQuitMessage(0);
                return 0;

            default:
                return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }
};

LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    PureGlassApp* app = reinterpret_cast<PureGlassApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<PureGlassApp*>(cs->lpCreateParams);
        app->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (app) {
        return app->WndProc(msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    PureGlassApp app;
    QueryPerformanceFrequency(&app.qpcFreq);
    QueryPerformanceCounter(&app.startQpc);

    // Parse command line arguments first so we can start decoding the image
    // in parallel with Win32 window + Direct2D initialization!
    std::wstring initialTarget;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (arg == L"--bench" && i + 1 < argc) {
                app.benchMode = true;
                app.benchOutputFile = argv[++i];
            } else if (arg == L"--bench") {
                app.benchMode = true;
            } else if (initialTarget.empty()) {
                initialTarget = arg;
            }
        }
        LocalFree(argv);
    }

    // Parallel cold-start pre-decode of the target image file
    struct PreloadState {
        std::mutex mtx;
        std::condition_variable cv;
        std::shared_ptr<DecodedImage> img;
        bool done = false;
        HWND notifyHwnd = nullptr;
        uint64_t notifyGen = 0;
    };
    std::shared_ptr<PreloadState> preload;
    std::wstring initialFullPath;
    bool initialIsFile = false;

    if (!initialTarget.empty()) {
        initialFullPath = NormalizeFullPath(initialTarget);
        DWORD attrs = GetFileAttributesW(initialFullPath.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            initialIsFile = true;
            preload = std::make_shared<PreloadState>();
            std::thread([preload, path = initialFullPath]() {
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                auto decoded = DecodeImageFromFile(path, 16384);
                CoUninitialize();

                HWND targetHwnd = nullptr;
                uint64_t gen = 0;
                {
                    std::lock_guard<std::mutex> lock(preload->mtx);
                    preload->img = decoded;
                    preload->done = true;
                    targetHwnd = preload->notifyHwnd;
                    gen = preload->notifyGen;
                }
                preload->cv.notify_one();

                if (targetHwnd && IsWindow(targetHwnd)) {
                    auto* holder = new std::shared_ptr<DecodedImage>(decoded);
                    if (!PostMessageW(targetHwnd, WM_APP_IMAGE_READY,
                                      static_cast<WPARAM>(gen),
                                      reinterpret_cast<LPARAM>(holder))) {
                        delete holder;
                    }
                }
            }).detach();
        }
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int winW = 1180, winH = 760;
    app.LoadPrefs(winW, winH);

    // Center on primary monitor work area
    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    int screenW = workArea.right - workArea.left;
    int screenH = workArea.bottom - workArea.top;
    winW = std::min(winW, screenW - 40);
    winH = std::min(winH, screenH - 40);
    int posX = workArea.left + (screenW - winW) / 2;
    int posY = workArea.top + (screenH - winH) / 2;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(0x15, 0x1b, 0x1f));
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        kWindowClass,
        L"PureGlass",
        WS_OVERLAPPEDWINDOW,
        posX, posY, winW, winH,
        nullptr, nullptr, hInstance, &app);

    if (!hwnd) {
        CoUninitialize();
        return 1;
    }

    // Native Windows 11 dark titlebar BEFORE showing window (zero white flash!)
    BOOL darkMode = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));

    if (!app.renderer.Initialize(hwnd)) {
        DestroyWindow(hwnd);
        CoUninitialize();
        return 1;
    }

    app.loader.Start(hwnd, app.renderer.GetMaxBitmapSize());

    if (initialIsFile && preload) {
        app.generation = 1;
        app.currentPath = initialFullPath;
        app.currentFolder = GetParentDir(initialFullPath);

        std::shared_ptr<DecodedImage> readyImg;
        {
            std::unique_lock<std::mutex> lock(preload->mtx);
            // Wait briefly for the parallel decode that started at process launch
            if (!preload->done) {
                preload->cv.wait_for(lock, std::chrono::milliseconds(60), [&]() { return preload->done; });
            }
            if (preload->done) {
                readyImg = preload->img;
            } else {
                // Still decoding a huge file: let it post WM_APP_IMAGE_READY when done
                preload->notifyHwnd = hwnd;
                preload->notifyGen = app.generation;
                app.isLoading = true;
            }
        }
        if (readyImg) {
            app.ApplyLoadedImage(readyImg);
        }
    } else if (!initialTarget.empty()) {
        app.OpenPath(initialTarget, true);
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // Kick off sibling folder scan & extra WIC codec discovery AFTER first paint
    if (initialIsFile && !app.currentFolder.empty()) {
        app.loader.RequestFolderScan(app.currentFolder, app.currentPath, app.generation);
    }
    if (!app.benchMode) {
        DiscoverExtraWicExtensionsAsync();
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (wc.hbrBackground) DeleteObject(wc.hbrBackground);
    CoUninitialize();
    return static_cast<int>(msg.wParam);
}

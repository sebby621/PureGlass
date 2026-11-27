#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <cstdint>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "crop_controller.h"
#include "image_loader.h"

enum class HudAction {
    None = 0,
    OpenFile,
    Prev,
    Next,
    ZoomOut,
    ZoomIn,
    ActualSize,
    Fit,
    RotateLeft,
    RotateRight,
    FlipH,
    ToggleCrop,
    ToggleGallery,
    Checkerboard,
    Fullscreen,
    Help,
    CropSave,
    CropCopy,
    CropCancel
};

struct HudButton {
    HudAction action = HudAction::None;
    D2D1_RECT_F rect{};
    bool active = false;
    bool enabled = true;
    bool primary = false;
    const wchar_t* label = nullptr;
};

struct RenderStatusInfo {
    std::wstring fileName;
    std::wstring formatName;
    uint32_t imgWidth = 0;
    uint32_t imgHeight = 0;
    uint64_t fileSize = 0;
    int currentIndex = -1;
    int totalCount = 0;
    bool isFullscreen = false;
    bool isFrameless = false;
    bool isAnimated = false;
    bool isAnimPaused = false;
    size_t currentFrame = 0;
    size_t totalFrames = 0;
    bool isLoading = false;
    bool isCropActive = false;
    std::wstring errorText;
};

class Renderer {
public:
    Renderer();
    ~Renderer();

    bool Initialize(HWND hwnd);
    void Shutdown();

    void Resize(uint32_t width, uint32_t height, float dpiScale);
    uint32_t GetMaxBitmapSize() const { return m_maxBitmapSize; }
    float GetDpiScale() const { return m_dpiScale; }

    // Image management
    void SetImage(const std::shared_ptr<DecodedImage>& img, bool resetView = true);
    void SetFrameIndex(size_t frameIdx);
    void ClearImage();
    bool HasImage() const { return m_image != nullptr && m_image->ok && !m_image->frames.empty(); }

    // Viewport transforms
    void FitToWindow(bool allowUpscale = false);
    void SetActualSize();
    void ToggleFitAndActual();
    void ZoomBy(float factor, float anchorX, float anchorY);
    void ZoomByCenter(float factor);
    void PanBy(float dx, float dy);
    void RotateCW();
    void RotateCCW();
    void FlipHorizontal();
    void FlipVertical();
    void ResetTransform();

    float GetZoom() const { return m_zoom; }
    bool IsFitMode() const { return m_fitMode; }
    int GetRotation() const { return m_rotationDeg; }
    bool GetFlipH() const { return m_flipH; }
    bool GetFlipV() const { return m_flipV; }

    void GetDisplayImageSize(float& outW, float& outH) const;
    D2D1_RECT_F GetImageScreenRect() const;

    // UI state
    void SetShowHud(bool show) { m_showHud = show; }
    bool GetShowHud() const { return m_showHud; }
    void SetShowThumbStrip(bool show) { m_showThumbStrip = show; }
    bool GetShowThumbStrip() const { return m_showThumbStrip; }
    bool IsThumbStripShown(bool isFullscreen, bool isCropActive) const;
    void SetShowCheckerboard(bool show) { m_showCheckerboard = show; }
    bool GetShowCheckerboard() const { return m_showCheckerboard; }
    void SetShowHelp(bool show) { m_showHelp = show; }
    bool GetShowHelp() const { return m_showHelp; }

    // Thumbnail strip management
    void SetThumbnailList(const std::vector<std::wstring>* files, int currentIndex,
                          bool isFullscreen = false, bool isCropActive = false);
    void UpdateStripState(bool isFullscreen, bool isCropActive);
    void UploadThumbnail(const std::shared_ptr<DecodedThumbnail>& thumb);
    void InvalidateThumbnail(const std::wstring& path);
    void ClearThumbnails();
    void ScrollThumbStrip(float deltaPx);
    void EnsureActiveThumbVisible();
    int HitTestThumbnail(float x, float y) const;
    bool IsPointInThumbStrip(float x, float y) const;
    void GetNeededThumbnailPaths(std::vector<std::wstring>& outPaths) const;

    void ShowToast(const std::wstring& message, uint32_t durationMs = 1250);
    bool IsToastActive() const;

    // Pointer hover & hit testing (returns true only if UI state requires a redraw)
    bool SetMousePos(float x, float y, bool insideWindow, const RenderStatusInfo& status);
    HudAction HitTest(float x, float y) const;
    bool IsPointOverUi(float x, float y, const RenderStatusInfo& status) const;

    // Renders a full frame to the window via Direct2D.
    void Render(const RenderStatusInfo& status, const CropController* crop = nullptr);

private:
    struct GpuThumbEntry {
        ID2D1Bitmap* bmp = nullptr;
        uint32_t width = 0;
        uint32_t height = 0;
    };

    bool EnsureDeviceResources();
    void DiscardDeviceResources();
    bool UploadCurrentFrameBitmap();
    void CreateCheckerboardBrush();

    void ClampPan();
    void ClampThumbScroll();
    void GetThumbStripMetrics(float& outCellW, float& outCellH, float& outGap, float& outSidePad, float& outStartX) const;
    void LayoutUi(const RenderStatusInfo& status);

    void DrawEmptyState();
    void DrawErrorState(const std::wstring& msg);
    void DrawImage(const RenderStatusInfo& status);
    void DrawCropOverlay(const CropController& crop);
    void DrawHud(const RenderStatusInfo& status);
    void DrawCropActionBar(const CropController& crop);
    void DrawHudIcon(HudAction action, const D2D1_RECT_F& rect, ID2D1SolidColorBrush* brush);
    void DrawThumbStrip();
    void DrawEdgeNavArrows();
    void DrawHelpOverlay();
    void DrawToast();

    static constexpr size_t MAX_GPU_THUMBS = 160;

    HWND m_hwnd = nullptr;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    float m_dpiScale = 1.0f;
    uint32_t m_maxBitmapSize = 16384;
    int m_recreateRetries = 0;

    // Device-independent resources
    ID2D1Factory* m_d2dFactory = nullptr;
    IDWriteFactory* m_dwriteFactory = nullptr;
    IDWriteTextFormat* m_fontSmall = nullptr;
    IDWriteTextFormat* m_fontBody = nullptr;
    IDWriteTextFormat* m_fontTitle = nullptr;
    IDWriteTextFormat* m_fontMono = nullptr;

    // Device-dependent resources
    ID2D1HwndRenderTarget* m_rt = nullptr;
    ID2D1Bitmap* m_bitmap = nullptr;
    ID2D1BitmapBrush* m_checkerBrush = nullptr;
    ID2D1SolidColorBrush* m_brushText = nullptr;
    ID2D1SolidColorBrush* m_brushMuted = nullptr;
    ID2D1SolidColorBrush* m_brushAccent = nullptr;
    ID2D1SolidColorBrush* m_brushHudBg = nullptr;
    ID2D1SolidColorBrush* m_brushHudBorder = nullptr;
    ID2D1SolidColorBrush* m_brushHover = nullptr;
    ID2D1SolidColorBrush* m_brushActiveBg = nullptr;
    ID2D1SolidColorBrush* m_brushStripBg = nullptr;
    ID2D1SolidColorBrush* m_brushDimMask = nullptr;
    ID2D1SolidColorBrush* m_brushDarkText = nullptr;

    // GPU thumbnail bitmap LRU cache
    std::list<std::pair<std::wstring, GpuThumbEntry>> m_gpuThumbList;
    std::unordered_map<std::wstring, decltype(m_gpuThumbList)::iterator> m_gpuThumbMap;

    // Current image & frame
    std::shared_ptr<DecodedImage> m_image;
    size_t m_frameIndex = 0;
    bool m_bitmapDirty = false;

    // Viewport state
    float m_zoom = 1.0f;
    float m_panX = 0.0f;
    float m_panY = 0.0f;
    int m_rotationDeg = 0; // 0, 90, 180, 270
    bool m_flipH = false;
    bool m_flipV = false;
    bool m_fitMode = true;
    bool m_fitAllowUpscale = false;

    // UI chrome state
    bool m_showHud = true;
    bool m_showThumbStrip = true;
    bool m_showCheckerboard = true;
    bool m_showHelp = false;
    float m_mouseX = -1000.0f;
    float m_mouseY = -1000.0f;
    bool m_mouseInside = false;

    // Thumbnail strip state
    const std::vector<std::wstring>* m_folderFiles = nullptr;
    int m_folderIndex = -1;
    float m_thumbScrollX = 0.0f;
    bool m_thumbStripVisibleNow = false;
    D2D1_RECT_F m_thumbStripRect{};

    D2D1_RECT_F m_hudBarRect{};
    D2D1_RECT_F m_leftArrowRect{};
    D2D1_RECT_F m_rightArrowRect{};
    bool m_leftArrowVisible = false;
    bool m_rightArrowVisible = false;
    std::vector<HudButton> m_buttons;

    // Toast
    std::wstring m_toastText;
    ULONGLONG m_toastExpireTick = 0;
};

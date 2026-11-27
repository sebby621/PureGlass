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
#include <memory>
#include <string>
#include <vector>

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
    Checkerboard,
    Fullscreen,
    Help
};

struct HudButton {
    HudAction action = HudAction::None;
    D2D1_RECT_F rect{};
    bool active = false;
    bool enabled = true;
    const wchar_t* tooltip = L"";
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

    // UI state
    void SetShowHud(bool show) { m_showHud = show; }
    bool GetShowHud() const { return m_showHud; }
    void SetShowCheckerboard(bool show) { m_showCheckerboard = show; }
    bool GetShowCheckerboard() const { return m_showCheckerboard; }
    void SetShowHelp(bool show) { m_showHelp = show; }
    bool GetShowHelp() const { return m_showHelp; }

    void ShowToast(const std::wstring& message, uint32_t durationMs = 1250);
    bool IsToastActive() const;

    // Pointer hover & hit testing
    void SetMousePos(float x, float y, bool insideWindow);
    HudAction HitTest(float x, float y) const;
    bool IsPointOverUi(float x, float y) const;

    // Renders a full frame to the window via Direct2D.
    void Render(const RenderStatusInfo& status);

private:
    bool EnsureDeviceResources();
    void DiscardDeviceResources();
    bool UploadCurrentFrameBitmap();
    void CreateCheckerboardBrush();

    void GetTransformedImageSize(float& outW, float& outH) const;
    void ClampPan();
    void LayoutHud(const RenderStatusInfo& status);

    void DrawEmptyState();
    void DrawErrorState(const std::wstring& msg);
    void DrawImage(const RenderStatusInfo& status);
    void DrawHud(const RenderStatusInfo& status);
    void DrawHudIcon(HudAction action, const D2D1_RECT_F& rect, ID2D1SolidColorBrush* brush);
    void DrawEdgeNavArrows(const RenderStatusInfo& status);
    void DrawHelpOverlay();
    void DrawToast();

    static std::wstring FormatFileSize(uint64_t bytes);

    HWND m_hwnd = nullptr;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    float m_dpiScale = 1.0f;
    uint32_t m_maxBitmapSize = 16384;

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
    bool m_showCheckerboard = true;
    bool m_showHelp = false;
    float m_mouseX = -1000.0f;
    float m_mouseY = -1000.0f;
    bool m_mouseInside = false;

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

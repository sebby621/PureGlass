#include "renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

namespace {

template <typename T>
void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

inline bool PointInRect(float x, float y, const D2D1_RECT_F& r) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

inline D2D1_COLOR_F HexColor(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        ((rgb >> 16) & 0xFF) / 255.0f,
        ((rgb >> 8) & 0xFF) / 255.0f,
        (rgb & 0xFF) / 255.0f,
        a);
}

} // namespace

Renderer::Renderer() = default;

Renderer::~Renderer() {
    Shutdown();
}

bool Renderer::Initialize(HWND hwnd) {
    m_hwnd = hwnd;

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), &opts,
                                 reinterpret_cast<void**>(&m_d2dFactory)))) {
        return false;
    }

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&m_dwriteFactory)))) {
        return false;
    }

    UINT dpi = GetDpiForWindow(hwnd);
    m_dpiScale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    m_width = std::max<uint32_t>(1, static_cast<uint32_t>(rc.right - rc.left));
    m_height = std::max<uint32_t>(1, static_cast<uint32_t>(rc.bottom - rc.top));

    auto createFonts = [this]() {
        SafeRelease(m_fontSmall);
        SafeRelease(m_fontBody);
        SafeRelease(m_fontTitle);
        SafeRelease(m_fontMono);
        if (!m_dwriteFactory) return;

        m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * m_dpiScale, L"en-us", &m_fontSmall);
        m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.5f * m_dpiScale, L"en-us", &m_fontBody);
        m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_LIGHT,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 26.0f * m_dpiScale, L"en-us", &m_fontTitle);
        m_dwriteFactory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f * m_dpiScale, L"en-us", &m_fontMono);
    };
    createFonts();

    return EnsureDeviceResources();
}

void Renderer::Shutdown() {
    DiscardDeviceResources();
    SafeRelease(m_fontSmall);
    SafeRelease(m_fontBody);
    SafeRelease(m_fontTitle);
    SafeRelease(m_fontMono);
    SafeRelease(m_dwriteFactory);
    SafeRelease(m_d2dFactory);
}

bool Renderer::EnsureDeviceResources() {
    if (m_rt) return true;
    if (!m_d2dFactory || !m_hwnd) return false;

    D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
        m_hwnd,
        D2D1::SizeU(std::max<uint32_t>(1, m_width), std::max<uint32_t>(1, m_height)),
        D2D1_PRESENT_OPTIONS_NONE);

    if (FAILED(m_d2dFactory->CreateHwndRenderTarget(rtProps, hwndProps, &m_rt))) {
        return false;
    }

    m_rt->SetDpi(96.0f, 96.0f);
    m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    m_maxBitmapSize = m_rt->GetMaximumBitmapSize();
    if (m_maxBitmapSize == 0) m_maxBitmapSize = 8192;

    m_rt->CreateSolidColorBrush(HexColor(0xe6edf3, 1.0f), &m_brushText);
    m_rt->CreateSolidColorBrush(HexColor(0x8b9aa8, 1.0f), &m_brushMuted);
    m_rt->CreateSolidColorBrush(HexColor(0x4cc2ff, 1.0f), &m_brushAccent);
    m_rt->CreateSolidColorBrush(HexColor(0x1a2127, 0.90f), &m_brushHudBg);
    m_rt->CreateSolidColorBrush(HexColor(0xffffff, 0.11f), &m_brushHudBorder);
    m_rt->CreateSolidColorBrush(HexColor(0xffffff, 0.12f), &m_brushHover);
    m_rt->CreateSolidColorBrush(HexColor(0x4cc2ff, 0.18f), &m_brushActiveBg);

    CreateCheckerboardBrush();

    if (m_image && m_image->ok) {
        m_bitmapDirty = true;
    }
    return true;
}

void Renderer::DiscardDeviceResources() {
    SafeRelease(m_bitmap);
    SafeRelease(m_checkerBrush);
    SafeRelease(m_brushText);
    SafeRelease(m_brushMuted);
    SafeRelease(m_brushAccent);
    SafeRelease(m_brushHudBg);
    SafeRelease(m_brushHudBorder);
    SafeRelease(m_brushHover);
    SafeRelease(m_brushActiveBg);
    SafeRelease(m_rt);
}

void Renderer::CreateCheckerboardBrush() {
    SafeRelease(m_checkerBrush);
    if (!m_rt) return;

    constexpr uint32_t tile = 16;
    constexpr uint32_t sz = tile * 2;
    std::vector<uint32_t> pixels(sz * sz);
    const uint32_t c1 = 0xFF2B333A; // BGRA premul (#2b333a -> B=3a, G=33, R=2b, A=ff) -> 0xAARRGGBB in little endian!
    const uint32_t c2 = 0xFF20262C;
    for (uint32_t y = 0; y < sz; ++y) {
        for (uint32_t x = 0; x < sz; ++x) {
            bool alt = ((x / tile) + (y / tile)) % 2 == 0;
            pixels[y * sz + x] = alt ? c1 : c2;
        }
    }

    ID2D1Bitmap* tileBmp = nullptr;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (SUCCEEDED(m_rt->CreateBitmap(D2D1::SizeU(sz, sz), pixels.data(), sz * 4, props, &tileBmp))) {
        D2D1_BITMAP_BRUSH_PROPERTIES bbProps = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        m_rt->CreateBitmapBrush(tileBmp, bbProps, &m_checkerBrush);
        tileBmp->Release();
    }
}

void Renderer::Resize(uint32_t width, uint32_t height, float dpiScale) {
    m_width = std::max<uint32_t>(1, width);
    m_height = std::max<uint32_t>(1, height);

    if (std::fabs(dpiScale - m_dpiScale) > 0.01f && dpiScale > 0.25f) {
        m_dpiScale = dpiScale;
        SafeRelease(m_fontSmall);
        SafeRelease(m_fontBody);
        SafeRelease(m_fontTitle);
        SafeRelease(m_fontMono);
        if (m_dwriteFactory) {
            m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.0f * m_dpiScale, L"en-us", &m_fontSmall);
            m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 13.5f * m_dpiScale, L"en-us", &m_fontBody);
            m_dwriteFactory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_LIGHT,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 26.0f * m_dpiScale, L"en-us", &m_fontTitle);
            m_dwriteFactory->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_MEDIUM,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 11.5f * m_dpiScale, L"en-us", &m_fontMono);
        }
    }

    if (m_rt) {
        m_rt->Resize(D2D1::SizeU(m_width, m_height));
    }

    if (m_fitMode && HasImage()) {
        FitToWindow(m_fitAllowUpscale);
    } else {
        ClampPan();
    }
}

void Renderer::SetImage(const std::shared_ptr<DecodedImage>& img, bool resetView) {
    m_image = img;
    m_frameIndex = 0;
    m_bitmapDirty = true;

    if (resetView) {
        m_rotationDeg = 0;
        m_flipH = false;
        m_flipV = false;
        m_panX = 0.0f;
        m_panY = 0.0f;
        m_fitMode = true;
        m_fitAllowUpscale = false;
        if (HasImage()) {
            FitToWindow(false);
        }
    }
}

void Renderer::SetFrameIndex(size_t frameIdx) {
    if (!HasImage()) return;
    size_t clamped = frameIdx % m_image->frames.size();
    if (clamped != m_frameIndex) {
        m_frameIndex = clamped;
        m_bitmapDirty = true;
    }
}

void Renderer::ClearImage() {
    m_image.reset();
    m_frameIndex = 0;
    m_bitmapDirty = false;
    SafeRelease(m_bitmap);
}

bool Renderer::UploadCurrentFrameBitmap() {
    if (!m_rt || !HasImage()) {
        SafeRelease(m_bitmap);
        m_bitmapDirty = false;
        return false;
    }

    const DecodedFrame& frame = m_image->frames[m_frameIndex % m_image->frames.size()];
    if (frame.width == 0 || frame.height == 0 || frame.pixels.empty()) {
        SafeRelease(m_bitmap);
        m_bitmapDirty = false;
        return false;
    }

    // Reuse existing ID2D1Bitmap when dimensions match (super fast for animated GIFs!).
    if (m_bitmap) {
        D2D1_SIZE_U sz = m_bitmap->GetPixelSize();
        if (sz.width == frame.width && sz.height == frame.height) {
            D2D1_RECT_U dst = D2D1::RectU(0, 0, frame.width, frame.height);
            if (SUCCEEDED(m_bitmap->CopyFromMemory(&dst, frame.pixels.data(), frame.width * 4))) {
                m_bitmapDirty = false;
                return true;
            }
        }
        SafeRelease(m_bitmap);
    }

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    HRESULT hr = m_rt->CreateBitmap(D2D1::SizeU(frame.width, frame.height),
                                    frame.pixels.data(), frame.width * 4, props, &m_bitmap);
    m_bitmapDirty = false;
    return SUCCEEDED(hr);
}

void Renderer::GetTransformedImageSize(float& outW, float& outH) const {
    if (!HasImage()) {
        outW = outH = 0.0f;
        return;
    }
    const DecodedFrame& f = m_image->frames[0];
    if (m_rotationDeg == 90 || m_rotationDeg == 270) {
        outW = static_cast<float>(f.height);
        outH = static_cast<float>(f.width);
    } else {
        outW = static_cast<float>(f.width);
        outH = static_cast<float>(f.height);
    }
}

void Renderer::FitToWindow(bool allowUpscale) {
    m_fitMode = true;
    m_fitAllowUpscale = allowUpscale;
    m_panX = 0.0f;
    m_panY = 0.0f;

    float imgW = 0.0f, imgH = 0.0f;
    GetTransformedImageSize(imgW, imgH);
    if (imgW <= 0.0f || imgH <= 0.0f) {
        m_zoom = 1.0f;
        return;
    }

    float padX = 20.0f * m_dpiScale;
    float padTop = 16.0f * m_dpiScale;
    float padBottom = m_showHud ? (70.0f * m_dpiScale) : (16.0f * m_dpiScale);

    float availW = std::max(32.0f, static_cast<float>(m_width) - padX * 2.0f);
    float availH = std::max(32.0f, static_cast<float>(m_height) - padTop - padBottom);

    float fitScale = std::min(availW / imgW, availH / imgH);
    if (!allowUpscale && fitScale > 1.0f) {
        fitScale = 1.0f;
    }
    m_zoom = std::clamp(fitScale, 0.02f, 64.0f);

    // Slightly nudge vertical center above the HUD pill in fit mode for visual balance.
    if (m_showHud) {
        float idealCenterY = padTop + availH * 0.5f;
        m_panY = idealCenterY - static_cast<float>(m_height) * 0.5f;
    }
}

void Renderer::SetActualSize() {
    m_fitMode = false;
    m_zoom = 1.0f;
    m_panX = 0.0f;
    m_panY = 0.0f;
    ClampPan();
}

void Renderer::ToggleFitAndActual() {
    if (!HasImage()) return;
    if (m_fitMode && std::fabs(m_zoom - 1.0f) > 0.01f) {
        SetActualSize();
    } else if (!m_fitMode) {
        FitToWindow(false);
    } else {
        // Already at 100% in auto-fit (small image) -> toggle Scale-to-Fit vs 100%
        if (!m_fitAllowUpscale) {
            FitToWindow(true);
        } else {
            FitToWindow(false);
        }
    }
}

void Renderer::ZoomBy(float factor, float anchorX, float anchorY) {
    if (!HasImage()) return;
    float oldZoom = m_zoom;
    float newZoom = std::clamp(oldZoom * factor, 0.02f, 64.0f);
    if (std::fabs(newZoom - oldZoom) < 1e-6f) return;

    float ratio = newZoom / oldZoom;
    float cx = static_cast<float>(m_width) * 0.5f;
    float cy = static_cast<float>(m_height) * 0.5f;

    m_panX = (anchorX - cx) - (anchorX - (cx + m_panX)) * ratio;
    m_panY = (anchorY - cy) - (anchorY - (cy + m_panY)) * ratio;
    m_zoom = newZoom;
    m_fitMode = false;
    ClampPan();
}

void Renderer::ZoomByCenter(float factor) {
    ZoomBy(factor, static_cast<float>(m_width) * 0.5f, static_cast<float>(m_height) * 0.5f);
}

void Renderer::PanBy(float dx, float dy) {
    if (!HasImage()) return;
    m_fitMode = false;
    m_panX += dx;
    m_panY += dy;
    ClampPan();
}

void Renderer::RotateCW() {
    m_rotationDeg = (m_rotationDeg + 90) % 360;
    if (m_fitMode) FitToWindow(m_fitAllowUpscale);
    else ClampPan();
}

void Renderer::RotateCCW() {
    m_rotationDeg = (m_rotationDeg + 270) % 360;
    if (m_fitMode) FitToWindow(m_fitAllowUpscale);
    else ClampPan();
}

void Renderer::FlipHorizontal() {
    m_flipH = !m_flipH;
}

void Renderer::FlipVertical() {
    m_flipV = !m_flipV;
}

void Renderer::ResetTransform() {
    m_rotationDeg = 0;
    m_flipH = false;
    m_flipV = false;
    FitToWindow(false);
}

void Renderer::ClampPan() {
    float imgW = 0.0f, imgH = 0.0f;
    GetTransformedImageSize(imgW, imgH);
    if (imgW <= 0.0f || imgH <= 0.0f) return;

    float scaledW = imgW * m_zoom;
    float scaledH = imgH * m_zoom;
    float maxPanX = std::max(0.0f, (scaledW - static_cast<float>(m_width)) * 0.5f) + static_cast<float>(m_width) * 0.25f;
    float maxPanY = std::max(0.0f, (scaledH - static_cast<float>(m_height)) * 0.5f) + static_cast<float>(m_height) * 0.25f;

    if (scaledW <= static_cast<float>(m_width) && scaledH <= static_cast<float>(m_height)) {
        // Keep small/fitted images centered gently
        maxPanX = static_cast<float>(m_width) * 0.25f;
        maxPanY = static_cast<float>(m_height) * 0.25f;
    }

    m_panX = std::clamp(m_panX, -maxPanX, maxPanX);
    m_panY = std::clamp(m_panY, -maxPanY, maxPanY);
}

void Renderer::ShowToast(const std::wstring& message, uint32_t durationMs) {
    m_toastText = message;
    m_toastExpireTick = GetTickCount64() + durationMs;
}

bool Renderer::IsToastActive() const {
    return !m_toastText.empty() && GetTickCount64() < m_toastExpireTick;
}

void Renderer::SetMousePos(float x, float y, bool insideWindow) {
    m_mouseX = x;
    m_mouseY = y;
    m_mouseInside = insideWindow;
}

HudAction Renderer::HitTest(float x, float y) const {
    if (m_showHelp) return HudAction::Help;

    if (m_leftArrowVisible && PointInRect(x, y, m_leftArrowRect)) {
        return HudAction::Prev;
    }
    if (m_rightArrowVisible && PointInRect(x, y, m_rightArrowRect)) {
        return HudAction::Next;
    }
    if (m_showHud && PointInRect(x, y, m_hudBarRect)) {
        for (const auto& btn : m_buttons) {
            if (btn.enabled && PointInRect(x, y, btn.rect)) {
                return btn.action;
            }
        }
    }
    return HudAction::None;
}

bool Renderer::IsPointOverUi(float x, float y) const {
    if (m_showHelp) return true;
    if (m_showHud && PointInRect(x, y, m_hudBarRect)) return true;
    if (m_leftArrowVisible && PointInRect(x, y, m_leftArrowRect)) return true;
    if (m_rightArrowVisible && PointInRect(x, y, m_rightArrowRect)) return true;
    return false;
}

std::wstring Renderer::FormatFileSize(uint64_t bytes) {
    wchar_t buf[64];
    if (bytes < 1024ull) {
        swprintf(buf, 64, L"%llu B", static_cast<unsigned long long>(bytes));
    } else if (bytes < 1024ull * 1024ull) {
        swprintf(buf, 64, L"%.1f KB", bytes / 1024.0);
    } else {
        swprintf(buf, 64, L"%.2f MB", bytes / (1024.0 * 1024.0));
    }
    return buf;
}

void Renderer::LayoutHud(const RenderStatusInfo& status) {
    m_buttons.clear();
    const float s = m_dpiScale;
    const float btnW = 34.0f * s;
    const float btnH = 32.0f * s;
    const float gap = 3.0f * s;
    const float sepW = 11.0f * s;
    const float padX = 10.0f * s;
    const float barH = 44.0f * s;
    const float marginBottom = 14.0f * s;

    bool hasImg = HasImage();
    bool hasMulti = status.totalCount > 1;

    struct Spec { HudAction act; bool active; bool enabled; bool isSep; };
    Spec specs[] = {
        { HudAction::OpenFile,     false, true, false },
        { HudAction::None,         false, false, true },
        { HudAction::Prev,         false, hasMulti, false },
        { HudAction::Next,         false, hasMulti, false },
        { HudAction::None,         false, false, true },
        { HudAction::ZoomOut,      false, hasImg, false },
        { HudAction::ZoomIn,       false, hasImg, false },
        { HudAction::ActualSize,   hasImg && !m_fitMode && std::fabs(m_zoom - 1.0f) < 0.015f, hasImg, false },
        { HudAction::Fit,          hasImg && m_fitMode, hasImg, false },
        { HudAction::None,         false, false, true },
        { HudAction::RotateLeft,   false, hasImg, false },
        { HudAction::RotateRight,  false, hasImg, false },
        { HudAction::FlipH,        m_flipH, hasImg, false },
        { HudAction::None,         false, false, true },
        { HudAction::Checkerboard, m_showCheckerboard, true, false },
        { HudAction::Fullscreen,   status.isFullscreen, true, false },
        { HudAction::Help,         m_showHelp, true, false },
    };

    float contentW = 0.0f;
    for (const auto& sp : specs) {
        contentW += sp.isSep ? sepW : (btnW + gap);
    }
    if (contentW > gap) contentW -= gap;

    // Optional compact metadata text inside the pill if window is wide enough
    bool showInlineMeta = hasImg && (m_width >= static_cast<uint32_t>(780.0f * s));
    float metaW = showInlineMeta ? (185.0f * s) : 0.0f;

    float totalW = padX * 2.0f + contentW + (showInlineMeta ? (sepW + metaW) : 0.0f);
    float barLeft = (static_cast<float>(m_width) - totalW) * 0.5f;
    float barTop = static_cast<float>(m_height) - marginBottom - barH;
    m_hudBarRect = D2D1::RectF(barLeft, barTop, barLeft + totalW, barTop + barH);

    float x = barLeft + padX;
    float y = barTop + (barH - btnH) * 0.5f;
    for (const auto& sp : specs) {
        if (sp.isSep) {
            x += sepW;
        } else {
            HudButton b;
            b.action = sp.act;
            b.rect = D2D1::RectF(x, y, x + btnW, y + btnH);
            b.active = sp.active;
            b.enabled = sp.enabled;
            m_buttons.push_back(b);
            x += btnW + gap;
        }
    }

    // Edge navigation circular buttons
    float arrowSz = 44.0f * s;
    float edgePad = 18.0f * s;
    float arrowY = (static_cast<float>(m_height) - arrowSz) * 0.5f;
    m_leftArrowRect = D2D1::RectF(edgePad, arrowY, edgePad + arrowSz, arrowY + arrowSz);
    m_rightArrowRect = D2D1::RectF(static_cast<float>(m_width) - edgePad - arrowSz, arrowY,
                                   static_cast<float>(m_width) - edgePad, arrowY + arrowSz);

    float edgeZone = 96.0f * s;
    m_leftArrowVisible = hasMulti && m_mouseInside && !m_showHelp && (m_mouseX <= edgeZone);
    m_rightArrowVisible = hasMulti && m_mouseInside && !m_showHelp && (m_mouseX >= static_cast<float>(m_width) - edgeZone);
}

void Renderer::Render(const RenderStatusInfo& status) {
    if (!EnsureDeviceResources()) return;
    if (m_bitmapDirty) {
        UploadCurrentFrameBitmap();
    }

    LayoutHud(status);

    m_rt->BeginDraw();
    m_rt->SetTransform(D2D1::Matrix3x2F::Identity());

    // Kobe Dark canvas (#151b1f in windowed, pure deep #0b0e11 in fullscreen)
    m_rt->Clear(status.isFullscreen ? HexColor(0x0b0e11) : HexColor(0x151b1f));

    if (HasImage() && m_bitmap) {
        DrawImage(status);
    } else if (!status.errorText.empty()) {
        DrawErrorState(status.errorText);
    } else if (!status.isLoading) {
        DrawEmptyState();
    }

    if (m_showHud && !m_showHelp) {
        DrawHud(status);
    }

    if (m_leftArrowVisible || m_rightArrowVisible) {
        DrawEdgeNavArrows(status);
    }

    if (m_showHelp) {
        DrawHelpOverlay();
    }

    if (IsToastActive()) {
        DrawToast();
    }

    HRESULT hr = m_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        DiscardDeviceResources();
    }
}

void Renderer::DrawImage(const RenderStatusInfo&) {
    if (!m_bitmap) return;

    D2D1_SIZE_F bmpSize = m_bitmap->GetSize();
    float cx = static_cast<float>(m_width) * 0.5f;
    float cy = static_cast<float>(m_height) * 0.5f;

    D2D1::Matrix3x2F transform =
        D2D1::Matrix3x2F::Translation(-bmpSize.width * 0.5f, -bmpSize.height * 0.5f) *
        D2D1::Matrix3x2F::Scale(m_flipH ? -1.0f : 1.0f, m_flipV ? -1.0f : 1.0f) *
        D2D1::Matrix3x2F::Rotation(static_cast<float>(m_rotationDeg)) *
        D2D1::Matrix3x2F::Scale(m_zoom, m_zoom) *
        D2D1::Matrix3x2F::Translation(std::round(cx + m_panX), std::round(cy + m_panY));

    m_rt->SetTransform(transform);
    D2D1_RECT_F imgRect = D2D1::RectF(0.0f, 0.0f, bmpSize.width, bmpSize.height);

    // Draw subtle checkerboard strictly behind the image bounds if enabled
    if (m_showCheckerboard && m_checkerBrush) {
        // Keep checkerboard tile size steady in screen space regardless of zoom
        float invZoom = m_zoom > 0.001f ? (1.0f / m_zoom) : 1.0f;
        m_checkerBrush->SetTransform(D2D1::Matrix3x2F::Scale(invZoom, invZoom));
        m_rt->FillRectangle(imgRect, m_checkerBrush);
    }

    // Crisp nearest-neighbor when zoomed in >= 300% for pixel inspection; smooth linear otherwise
    D2D1_BITMAP_INTERPOLATION_MODE interp = (m_zoom >= 3.0f)
        ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
        : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;

    m_rt->DrawBitmap(m_bitmap, imgRect, 1.0f, interp);
    m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Renderer::DrawEmptyState() {
    const float s = m_dpiScale;
    const float cx = static_cast<float>(m_width) * 0.5f;
    const float cy = static_cast<float>(m_height) * 0.5f - 28.0f * s;

    // Minimalist glass-frame emblem
    const float box = 66.0f * s;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(cx - box * 0.5f, cy - 64.0f * s, cx + box * 0.5f, cy - 64.0f * s + box),
        14.0f * s, 14.0f * s);
    m_rt->FillRoundedRectangle(rr, m_brushHudBg);
    m_rt->DrawRoundedRectangle(rr, m_brushAccent, 1.8f * s);

    // Simple mountain & sun motif inside frame
    float bx = rr.rect.left, by = rr.rect.top;
    m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx + box * 0.32f, by + box * 0.34f), 5.5f * s, 5.5f * s), m_brushAccent);
    m_rt->DrawLine(D2D1::Point2F(bx + box * 0.18f, by + box * 0.74f),
                   D2D1::Point2F(bx + box * 0.44f, by + box * 0.48f), m_brushText, 2.0f * s);
    m_rt->DrawLine(D2D1::Point2F(bx + box * 0.44f, by + box * 0.48f),
                   D2D1::Point2F(bx + box * 0.62f, by + box * 0.65f), m_brushText, 2.0f * s);
    m_rt->DrawLine(D2D1::Point2F(bx + box * 0.55f, by + box * 0.58f),
                   D2D1::Point2F(bx + box * 0.70f, by + box * 0.43f), m_brushAccent, 2.0f * s);
    m_rt->DrawLine(D2D1::Point2F(bx + box * 0.70f, by + box * 0.43f),
                   D2D1::Point2F(bx + box * 0.84f, by + box * 0.74f), m_brushAccent, 2.0f * s);

    if (m_fontTitle) {
        m_fontTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        const wchar_t* title = L"PureGlass";
        D2D1_RECT_F tr = D2D1::RectF(0.0f, cy + 16.0f * s, static_cast<float>(m_width), cy + 56.0f * s);
        m_rt->DrawTextW(title, static_cast<UINT32>(wcslen(title)), m_fontTitle, tr, m_brushText);
    }
    if (m_fontBody) {
        m_fontBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        const wchar_t* sub = L"Drop an image here, paste with Ctrl+V, or press Ctrl+O to open";
        D2D1_RECT_F sr = D2D1::RectF(24.0f * s, cy + 58.0f * s, static_cast<float>(m_width) - 24.0f * s, cy + 88.0f * s);
        m_rt->DrawTextW(sub, static_cast<UINT32>(wcslen(sub)), m_fontBody, sr, m_brushMuted);
    }
    if (m_fontSmall) {
        m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        const wchar_t* hints = L"Scroll: Zoom   \u00B7   Drag: Pan   \u00B7   \u2190 \u2192: Browse   \u00B7   F: Fullscreen   \u00B7   F1: Shortcuts";
        D2D1_RECT_F hr = D2D1::RectF(24.0f * s, cy + 92.0f * s, static_cast<float>(m_width) - 24.0f * s, cy + 120.0f * s);
        m_rt->DrawTextW(hints, static_cast<UINT32>(wcslen(hints)), m_fontSmall, hr, m_brushMuted);
    }
}

void Renderer::DrawErrorState(const std::wstring& msg) {
    const float s = m_dpiScale;
    const float cy = static_cast<float>(m_height) * 0.5f;
    if (m_fontBody) {
        m_fontBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        D2D1_RECT_F r = D2D1::RectF(24.0f * s, cy - 20.0f * s, static_cast<float>(m_width) - 24.0f * s, cy + 28.0f * s);
        m_rt->DrawTextW(msg.c_str(), static_cast<UINT32>(msg.size()), m_fontBody, r, m_brushMuted);
    }
}

void Renderer::DrawHud(const RenderStatusInfo& status) {
    const float s = m_dpiScale;
    D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(m_hudBarRect, 11.0f * s, 11.0f * s);
    m_rt->FillRoundedRectangle(pill, m_brushHudBg);
    m_rt->DrawRoundedRectangle(pill, m_brushHudBorder, 1.0f);

    // Draw buttons & separators
    for (size_t i = 0; i < m_buttons.size(); ++i) {
        const auto& btn = m_buttons[i];
        bool hovered = btn.enabled && m_mouseInside && PointInRect(m_mouseX, m_mouseY, btn.rect);

        if (btn.active) {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(btn.rect, 7.0f * s, 7.0f * s), m_brushActiveBg);
        } else if (hovered) {
            m_rt->FillRoundedRectangle(D2D1::RoundedRect(btn.rect, 7.0f * s, 7.0f * s), m_brushHover);
        }

        ID2D1SolidColorBrush* iconBrush = !btn.enabled ? m_brushMuted : (btn.active ? m_brushAccent : m_brushText);
        DrawHudIcon(btn.action, btn.rect, iconBrush);

        // Draw thin vertical divider whenever next button starts after a separator gap
        if (i + 1 < m_buttons.size()) {
            float dx = m_buttons[i + 1].rect.left - btn.rect.right;
            if (dx > 8.0f * s) {
                float sx = btn.rect.right + dx * 0.5f;
                m_rt->DrawLine(D2D1::Point2F(sx, m_hudBarRect.top + 11.0f * s),
                               D2D1::Point2F(sx, m_hudBarRect.bottom - 11.0f * s),
                               m_brushHudBorder, 1.0f);
            }
        }
    }

    // Inline status readout on right side of pill when wide enough
    if (HasImage() && m_width >= static_cast<uint32_t>(780.0f * s) && !m_buttons.empty() && m_fontSmall) {
        float sepX = m_buttons.back().rect.right + 6.0f * s;
        m_rt->DrawLine(D2D1::Point2F(sepX, m_hudBarRect.top + 11.0f * s),
                       D2D1::Point2F(sepX, m_hudBarRect.bottom - 11.0f * s),
                       m_brushHudBorder, 1.0f);

        wchar_t infoBuf[128];
        int zoomPct = static_cast<int>(std::round(m_zoom * 100.0f));
        if (status.totalCount > 0 && status.currentIndex >= 0) {
            swprintf(infoBuf, 128, L"%u\u00D7%u  \u00B7  %d%%  \u00B7  %d/%d",
                     status.imgWidth, status.imgHeight, zoomPct, status.currentIndex + 1, status.totalCount);
        } else {
            swprintf(infoBuf, 128, L"%u\u00D7%u  \u00B7  %d%%", status.imgWidth, status.imgHeight, zoomPct);
        }

        m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_fontSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        D2D1_RECT_F tr = D2D1::RectF(sepX + 6.0f * s, m_hudBarRect.top, m_hudBarRect.right - 8.0f * s, m_hudBarRect.bottom);
        m_rt->DrawTextW(infoBuf, static_cast<UINT32>(wcslen(infoBuf)), m_fontSmall, tr, m_brushMuted);
        m_fontSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
}

void Renderer::DrawHudIcon(HudAction action, const D2D1_RECT_F& rect, ID2D1SolidColorBrush* brush) {
    const float s = m_dpiScale;
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float sw = 1.6f * s;

    switch (action) {
        case HudAction::OpenFile: {
            // Clean closed folder silhouette
            float w = 13.0f * s, h = 10.0f * s;
            float l = cx - w * 0.5f, t = cy - h * 0.5f;
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l, t + 2.2f * s, l + w, t + h), 1.6f * s, 1.6f * s), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(l + 0.5f * s, t + 2.2f * s), D2D1::Point2F(l + 0.5f * s, t + 0.2f * s), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(l + 0.5f * s, t + 0.2f * s), D2D1::Point2F(l + 5.2f * s, t + 0.2f * s), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(l + 5.2f * s, t + 0.2f * s), D2D1::Point2F(l + 6.6f * s, t + 2.2f * s), brush, sw);
            break;
        }
        case HudAction::Prev: {
            float d = 4.5f * s;
            m_rt->DrawLine(D2D1::Point2F(cx + d * 0.5f, cy - d), D2D1::Point2F(cx - d * 0.6f, cy), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - d * 0.6f, cy), D2D1::Point2F(cx + d * 0.5f, cy + d), brush, sw);
            break;
        }
        case HudAction::Next: {
            float d = 4.5f * s;
            m_rt->DrawLine(D2D1::Point2F(cx - d * 0.5f, cy - d), D2D1::Point2F(cx + d * 0.6f, cy), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + d * 0.6f, cy), D2D1::Point2F(cx - d * 0.5f, cy + d), brush, sw);
            break;
        }
        case HudAction::ZoomOut: {
            float d = 5.0f * s;
            m_rt->DrawLine(D2D1::Point2F(cx - d, cy), D2D1::Point2F(cx + d, cy), brush, sw);
            break;
        }
        case HudAction::ZoomIn: {
            float d = 5.0f * s;
            m_rt->DrawLine(D2D1::Point2F(cx - d, cy), D2D1::Point2F(cx + d, cy), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx, cy - d), D2D1::Point2F(cx, cy + d), brush, sw);
            break;
        }
        case HudAction::ActualSize: {
            if (m_fontMono) {
                m_fontMono->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                m_fontMono->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                m_rt->DrawTextW(L"1:1", 3, m_fontMono, rect, brush);
                m_fontMono->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            break;
        }
        case HudAction::Fit: {
            float r = 6.0f * s, leg = 3.5f * s;
            // 4 corner brackets
            m_rt->DrawLine(D2D1::Point2F(cx - r, cy - r + leg), D2D1::Point2F(cx - r, cy - r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx - r + leg, cy - r), brush, sw);

            m_rt->DrawLine(D2D1::Point2F(cx + r - leg, cy - r), D2D1::Point2F(cx + r, cy - r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx + r, cy - r + leg), brush, sw);

            m_rt->DrawLine(D2D1::Point2F(cx - r, cy + r - leg), D2D1::Point2F(cx - r, cy + r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - r, cy + r), D2D1::Point2F(cx - r + leg, cy + r), brush, sw);

            m_rt->DrawLine(D2D1::Point2F(cx + r - leg, cy + r), D2D1::Point2F(cx + r, cy + r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + r, cy + r), D2D1::Point2F(cx + r, cy + r - leg), brush, sw);
            break;
        }
        case HudAction::RotateLeft:
        case HudAction::RotateRight: {
            bool cw = (action == HudAction::RotateRight);
            float rad = 5.5f * s;
            // Draw clean 270-degree circular arc approximated by 12 segments
            int segs = 12;
            float startDeg = cw ? -90.0f : -90.0f;
            float sweepDeg = cw ? 255.0f : -255.0f;
            D2D1_POINT_2F prev{};
            for (int i = 0; i <= segs; ++i) {
                float ang = (startDeg + sweepDeg * (static_cast<float>(i) / segs)) * 3.14159265f / 180.0f;
                D2D1_POINT_2F pt = D2D1::Point2F(cx + std::cos(ang) * rad, cy + std::sin(ang) * rad);
                if (i > 0) m_rt->DrawLine(prev, pt, brush, sw);
                prev = pt;
            }
            // Arrowhead at top (-90 deg)
            float dir = cw ? 1.0f : -1.0f;
            D2D1_POINT_2F tip = D2D1::Point2F(cx + dir * 2.5f * s, cy - rad);
            m_rt->DrawLine(tip, D2D1::Point2F(tip.x - dir * 3.5f * s, tip.y - 2.5f * s), brush, sw);
            m_rt->DrawLine(tip, D2D1::Point2F(tip.x - dir * 3.5f * s, tip.y + 2.8f * s), brush, sw);
            break;
        }
        case HudAction::FlipH: {
            float h = 5.5f * s, w = 6.0f * s;
            // Center vertical axis
            m_rt->DrawLine(D2D1::Point2F(cx, cy - h - 1.0f * s), D2D1::Point2F(cx, cy + h + 1.0f * s), m_brushMuted, 1.2f * s);
            // Left triangle
            m_rt->DrawLine(D2D1::Point2F(cx - 2.2f * s, cy - h * 0.7f), D2D1::Point2F(cx - w, cy + h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - w, cy + h * 0.7f), D2D1::Point2F(cx - 2.2f * s, cy + h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - 2.2f * s, cy + h * 0.7f), D2D1::Point2F(cx - 2.2f * s, cy - h * 0.7f), brush, sw);
            // Right triangle
            m_rt->DrawLine(D2D1::Point2F(cx + 2.2f * s, cy - h * 0.7f), D2D1::Point2F(cx + w, cy + h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + w, cy + h * 0.7f), D2D1::Point2F(cx + 2.2f * s, cy + h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + 2.2f * s, cy + h * 0.7f), D2D1::Point2F(cx + 2.2f * s, cy - h * 0.7f), brush, sw);
            break;
        }
        case HudAction::Checkerboard: {
            float half = 5.5f * s;
            m_rt->DrawRectangle(D2D1::RectF(cx - half, cy - half, cx + half, cy + half), brush, 1.2f * s);
            m_rt->FillRectangle(D2D1::RectF(cx - half, cy - half, cx, cy), brush);
            m_rt->FillRectangle(D2D1::RectF(cx, cy, cx + half, cy + half), brush);
            break;
        }
        case HudAction::Fullscreen: {
            float r = 5.8f * s, leg = 3.2f * s;
            // Diagonal outward arrows at top-right & bottom-left
            m_rt->DrawLine(D2D1::Point2F(cx + 1.5f * s, cy - 1.5f * s), D2D1::Point2F(cx + r, cy - r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + r - leg, cy - r), D2D1::Point2F(cx + r, cy - r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx + r, cy - r + leg), brush, sw);

            m_rt->DrawLine(D2D1::Point2F(cx - 1.5f * s, cy + 1.5f * s), D2D1::Point2F(cx - r, cy + r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - r + leg, cy + r), D2D1::Point2F(cx - r, cy + r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - r, cy + r), D2D1::Point2F(cx - r, cy + r - leg), brush, sw);
            break;
        }
        case HudAction::Help: {
            if (m_fontBody) {
                m_fontBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                m_fontBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                m_rt->DrawTextW(L"?", 1, m_fontBody, rect, brush);
                m_fontBody->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            }
            break;
        }
        default: break;
    }
}

void Renderer::DrawEdgeNavArrows(const RenderStatusInfo&) {
    const float s = m_dpiScale;
    auto drawCircleArrow = [&](const D2D1_RECT_F& r, bool isLeft) {
        float cx = (r.left + r.right) * 0.5f;
        float cy = (r.top + r.bottom) * 0.5f;
        float rad = (r.right - r.left) * 0.5f;
        bool hov = PointInRect(m_mouseX, m_mouseY, r);
        D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(cx, cy), rad, rad);
        m_rt->FillEllipse(e, hov ? m_brushHover : m_brushHudBg);
        m_rt->DrawEllipse(e, m_brushHudBorder, 1.0f);

        float d = 6.5f * s;
        float dir = isLeft ? -1.0f : 1.0f;
        m_rt->DrawLine(D2D1::Point2F(cx - dir * d * 0.4f, cy - d), D2D1::Point2F(cx + dir * d * 0.55f, cy), m_brushText, 2.0f * s);
        m_rt->DrawLine(D2D1::Point2F(cx + dir * d * 0.55f, cy), D2D1::Point2F(cx - dir * d * 0.4f, cy + d), m_brushText, 2.0f * s);
    };

    if (m_leftArrowVisible)  drawCircleArrow(m_leftArrowRect, true);
    if (m_rightArrowVisible) drawCircleArrow(m_rightArrowRect, false);
}

void Renderer::DrawHelpOverlay() {
    const float s = m_dpiScale;
    const float cardW = std::min(560.0f * s, static_cast<float>(m_width) - 40.0f * s);
    const float cardH = std::min(430.0f * s, static_cast<float>(m_height) - 40.0f * s);
    const float left = (static_cast<float>(m_width) - cardW) * 0.5f;
    const float top = (static_cast<float>(m_height) - cardH) * 0.5f;

    // Dim backdrop
    ID2D1SolidColorBrush* dimBrush = nullptr;
    if (SUCCEEDED(m_rt->CreateSolidColorBrush(HexColor(0x000000, 0.55f), &dimBrush))) {
        m_rt->FillRectangle(D2D1::RectF(0, 0, static_cast<float>(m_width), static_cast<float>(m_height)), dimBrush);
        dimBrush->Release();
    }

    D2D1_ROUNDED_RECT card = D2D1::RoundedRect(D2D1::RectF(left, top, left + cardW, top + cardH), 14.0f * s, 14.0f * s);
    m_rt->FillRoundedRectangle(card, m_brushHudBg);
    m_rt->DrawRoundedRectangle(card, m_brushHudBorder, 1.2f);

    if (m_fontBody) {
        m_fontBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        const wchar_t* hdr = L"PureGlass  \u2014  Keyboard & Mouse Shortcuts";
        m_rt->DrawTextW(hdr, static_cast<UINT32>(wcslen(hdr)), m_fontBody,
                        D2D1::RectF(left + 22.0f * s, top + 16.0f * s, left + cardW - 22.0f * s, top + 42.0f * s), m_brushAccent);
    }

    m_rt->DrawLine(D2D1::Point2F(left + 20.0f * s, top + 44.0f * s),
                   D2D1::Point2F(left + cardW - 20.0f * s, top + 44.0f * s), m_brushHudBorder, 1.0f);

    struct Row { const wchar_t* key; const wchar_t* desc; };
    static const Row rows[] = {
        { L"Left / Right  (A / D)",      L"Previous / Next image in folder" },
        { L"Home / End",                 L"First / Last image in folder" },
        { L"Mouse Wheel  (+ / -)",       L"Zoom at cursor  (Alt+Wheel: browse)" },
        { L"Left Drag  (Ctrl/Shift+Whl)",L"Pan zoomed image" },
        { L"Double-Click  (0 / 1)",      L"Toggle Fit to Window / 100% Actual Size" },
        { L"R / L   (H / V)",            L"Rotate CW / CCW   (Flip Horiz / Vert)" },
        { L"F / F11   (F10)",            L"Fullscreen   (Frameless mode)" },
        { L"T  /  G  /  Ctrl+T",         L"Toggle HUD  /  Checkerboard  /  On Top" },
        { L"Space   (. / ,)",            L"Play/Pause GIF   (Step frame)" },
        { L"Ctrl+O  /  Drag & Drop",     L"Open image or folder" },
        { L"Ctrl+C  /  Ctrl+V",          L"Copy image  /  Paste clipboard image" },
        { L"Ctrl+E  /  Delete",          L"Reveal in Explorer  /  Recycle Bin" },
        { L"Right-Click  /  Esc",        L"Context Menu  /  Exit mode or Close" },
    };

    float y = top + 54.0f * s;
    float rowH = 26.0f * s;
    for (const auto& r : rows) {
        if (y + rowH > top + cardH - 14.0f * s) break;
        if (m_fontMono) {
            m_fontMono->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_rt->DrawTextW(r.key, static_cast<UINT32>(wcslen(r.key)), m_fontMono,
                            D2D1::RectF(left + 22.0f * s, y, left + 255.0f * s, y + rowH), m_brushText);
        }
        if (m_fontSmall) {
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_rt->DrawTextW(r.desc, static_cast<UINT32>(wcslen(r.desc)), m_fontSmall,
                            D2D1::RectF(left + 260.0f * s, y, left + cardW - 20.0f * s, y + rowH), m_brushMuted);
        }
        y += rowH;
    }
}

void Renderer::DrawToast() {
    if (!m_fontSmall || m_toastText.empty()) return;
    const float s = m_dpiScale;

    float estW = std::clamp(static_cast<float>(m_toastText.size()) * 8.0f * s + 36.0f * s, 110.0f * s, 360.0f * s);
    float h = 32.0f * s;
    float left = (static_cast<float>(m_width) - estW) * 0.5f;
    float top = 16.0f * s;

    D2D1_RECT_F r = D2D1::RectF(left, top, left + estW, top + h);
    m_rt->FillRoundedRectangle(D2D1::RoundedRect(r, 16.0f * s, 16.0f * s), m_brushHudBg);
    m_rt->DrawRoundedRectangle(D2D1::RoundedRect(r, 16.0f * s, 16.0f * s), m_brushHudBorder, 1.0f);

    m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_fontSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    m_rt->DrawTextW(m_toastText.c_str(), static_cast<UINT32>(m_toastText.size()), m_fontSmall, r, m_brushText);
    m_fontSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
}

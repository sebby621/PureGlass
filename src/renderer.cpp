#include "renderer.h"
#include "com_ptr.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

namespace {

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
    m_rt->CreateSolidColorBrush(HexColor(0x1a2127, 0.92f), &m_brushHudBg);
    m_rt->CreateSolidColorBrush(HexColor(0xffffff, 0.11f), &m_brushHudBorder);
    m_rt->CreateSolidColorBrush(HexColor(0xffffff, 0.12f), &m_brushHover);
    m_rt->CreateSolidColorBrush(HexColor(0x4cc2ff, 0.20f), &m_brushActiveBg);
    m_rt->CreateSolidColorBrush(HexColor(0x11161b, 0.94f), &m_brushStripBg);
    m_rt->CreateSolidColorBrush(HexColor(0x000000, 0.56f), &m_brushDimMask);
    m_rt->CreateSolidColorBrush(HexColor(0x0d141a, 1.0f), &m_brushDarkText);

    CreateCheckerboardBrush();

    if (m_image && m_image->ok) {
        m_bitmapDirty = true;
    }
    return true;
}

void Renderer::DiscardDeviceResources() {
    SafeRelease(m_bitmap);
    ClearThumbnails();
    SafeRelease(m_checkerBrush);
    SafeRelease(m_brushText);
    SafeRelease(m_brushMuted);
    SafeRelease(m_brushAccent);
    SafeRelease(m_brushHudBg);
    SafeRelease(m_brushHudBorder);
    SafeRelease(m_brushHover);
    SafeRelease(m_brushActiveBg);
    SafeRelease(m_brushStripBg);
    SafeRelease(m_brushDimMask);
    SafeRelease(m_brushDarkText);
    SafeRelease(m_rt);
}

void Renderer::CreateCheckerboardBrush() {
    SafeRelease(m_checkerBrush);
    if (!m_rt) return;

    constexpr uint32_t tile = 16;
    constexpr uint32_t sz = tile * 2;
    std::vector<uint32_t> pixels(sz * sz);
    const uint32_t c1 = 0xFF2B333A;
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

    ClampThumbScroll();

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

void Renderer::GetDisplayImageSize(float& outW, float& outH) const {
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

D2D1_RECT_F Renderer::GetImageScreenRect() const {
    float dispW = 0.0f, dispH = 0.0f;
    GetDisplayImageSize(dispW, dispH);
    if (dispW <= 0.0f || dispH <= 0.0f) return D2D1::RectF();

    float drawCx = std::round(static_cast<float>(m_width) * 0.5f + m_panX);
    float drawCy = std::round(static_cast<float>(m_height) * 0.5f + m_panY);
    float halfW = dispW * m_zoom * 0.5f;
    float halfH = dispH * m_zoom * 0.5f;
    return D2D1::RectF(drawCx - halfW, drawCy - halfH, drawCx + halfW, drawCy + halfH);
}

bool Renderer::IsThumbStripShown(bool isFullscreen, bool isCropActive) const {
    if (isCropActive || m_showHelp) return false;
    if (!m_showThumbStrip || isFullscreen) return false;
    return m_folderFiles != nullptr && m_folderFiles->size() > 1;
}

void Renderer::FitToWindow(bool allowUpscale) {
    m_fitMode = true;
    m_fitAllowUpscale = allowUpscale;
    m_panX = 0.0f;
    m_panY = 0.0f;

    float imgW = 0.0f, imgH = 0.0f;
    GetDisplayImageSize(imgW, imgH);
    if (imgW <= 0.0f || imgH <= 0.0f) {
        m_zoom = 1.0f;
        return;
    }

    float padX = 20.0f * m_dpiScale;
    float padTop = 16.0f * m_dpiScale;
    float stripReserve = m_thumbStripVisibleNow ? (84.0f * m_dpiScale) : 0.0f;
    float padBottom = (m_showHud ? (66.0f * m_dpiScale) : (16.0f * m_dpiScale)) + stripReserve;

    float availW = std::max(32.0f, static_cast<float>(m_width) - padX * 2.0f);
    float availH = std::max(32.0f, static_cast<float>(m_height) - padTop - padBottom);

    float fitScale = std::min(availW / imgW, availH / imgH);
    if (!allowUpscale && fitScale > 1.0f) {
        fitScale = 1.0f;
    }
    m_zoom = std::clamp(fitScale, 0.02f, 64.0f);

    if (m_showHud || m_thumbStripVisibleNow) {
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
        FitToWindow(!m_fitAllowUpscale);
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
    GetDisplayImageSize(imgW, imgH);
    if (imgW <= 0.0f || imgH <= 0.0f) return;

    float scaledW = imgW * m_zoom;
    float scaledH = imgH * m_zoom;
    float maxPanX = std::max(0.0f, (scaledW - static_cast<float>(m_width)) * 0.5f) + static_cast<float>(m_width) * 0.25f;
    float maxPanY = std::max(0.0f, (scaledH - static_cast<float>(m_height)) * 0.5f) + static_cast<float>(m_height) * 0.25f;

    if (scaledW <= static_cast<float>(m_width) && scaledH <= static_cast<float>(m_height)) {
        maxPanX = static_cast<float>(m_width) * 0.25f;
        maxPanY = static_cast<float>(m_height) * 0.25f;
    }

    m_panX = std::clamp(m_panX, -maxPanX, maxPanX);
    m_panY = std::clamp(m_panY, -maxPanY, maxPanY);
}

// ============================================================================
// Thumbnail Strip Management
// ============================================================================

void Renderer::SetThumbnailList(const std::vector<std::wstring>* files, int currentIndex,
                                bool isFullscreen, bool isCropActive) {
    m_folderFiles = files;
    m_folderIndex = currentIndex;
    UpdateStripState(isFullscreen, isCropActive);
    ClampThumbScroll();
    EnsureActiveThumbVisible();
}

void Renderer::UpdateStripState(bool isFullscreen, bool isCropActive) {
    m_thumbStripVisibleNow = IsThumbStripShown(isFullscreen, isCropActive);
    const float stripH = 84.0f * m_dpiScale;
    if (m_thumbStripVisibleNow) {
        m_thumbStripRect = D2D1::RectF(0.0f, static_cast<float>(m_height) - stripH,
                                       static_cast<float>(m_width), static_cast<float>(m_height));
    } else {
        m_thumbStripRect = D2D1::RectF();
    }
}

void Renderer::UploadThumbnail(const std::shared_ptr<DecodedThumbnail>& thumb) {
    if (!m_rt || !thumb || !thumb->ok || thumb->width == 0 || thumb->height == 0 || thumb->pixels.empty()) {
        return;
    }

    std::wstring key = ToLowerW(thumb->path);
    auto it = m_gpuThumbMap.find(key);
    if (it != m_gpuThumbMap.end()) {
        m_gpuThumbList.splice(m_gpuThumbList.begin(), m_gpuThumbList, it->second);
        return;
    }

    ID2D1Bitmap* bmp = nullptr;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    if (FAILED(m_rt->CreateBitmap(D2D1::SizeU(thumb->width, thumb->height),
                                  thumb->pixels.data(), thumb->width * 4, props, &bmp)) || !bmp) {
        return;
    }

    m_gpuThumbList.emplace_front(key, GpuThumbEntry{bmp, thumb->width, thumb->height});
    m_gpuThumbMap[key] = m_gpuThumbList.begin();

    while (m_gpuThumbList.size() > MAX_GPU_THUMBS) {
        auto& back = m_gpuThumbList.back();
        if (back.second.bmp) back.second.bmp->Release();
        m_gpuThumbMap.erase(back.first);
        m_gpuThumbList.pop_back();
    }
}

void Renderer::InvalidateThumbnail(const std::wstring& path) {
    std::wstring key = ToLowerW(path);
    auto it = m_gpuThumbMap.find(key);
    if (it != m_gpuThumbMap.end()) {
        if (it->second->second.bmp) it->second->second.bmp->Release();
        m_gpuThumbList.erase(it->second);
        m_gpuThumbMap.erase(it);
    }
}

void Renderer::ClearThumbnails() {
    for (auto& kv : m_gpuThumbList) {
        if (kv.second.bmp) kv.second.bmp->Release();
    }
    m_gpuThumbList.clear();
    m_gpuThumbMap.clear();
}

void Renderer::GetThumbStripMetrics(float& outCellW, float& outCellH, float& outGap,
                                    float& outSidePad, float& outStartX) const {
    const float s = m_dpiScale;
    outCellW = 88.0f * s;
    outCellH = 64.0f * s;
    outGap = 8.0f * s;
    outSidePad = 14.0f * s;
    outStartX = outSidePad;

    if (!m_folderFiles || m_folderFiles->empty()) return;
    float pitch = outCellW + outGap;
    float contentW = static_cast<float>(m_folderFiles->size()) * pitch - outGap + outSidePad * 2.0f;
    float winW = static_cast<float>(m_width);
    if (contentW < winW) {
        outStartX = (winW - (contentW - outSidePad * 2.0f)) * 0.5f;
    } else {
        outStartX = outSidePad - m_thumbScrollX;
    }
}

void Renderer::ClampThumbScroll() {
    if (!m_folderFiles || m_folderFiles->empty()) {
        m_thumbScrollX = 0.0f;
        return;
    }
    const float s = m_dpiScale;
    float cellW = 88.0f * s, gap = 8.0f * s, sidePad = 14.0f * s;
    float pitch = cellW + gap;
    float contentW = static_cast<float>(m_folderFiles->size()) * pitch - gap + sidePad * 2.0f;
    float maxScroll = std::max(0.0f, contentW - static_cast<float>(m_width));
    m_thumbScrollX = std::clamp(m_thumbScrollX, 0.0f, maxScroll);
}

void Renderer::ScrollThumbStrip(float deltaPx) {
    m_thumbScrollX += deltaPx;
    ClampThumbScroll();
}

void Renderer::EnsureActiveThumbVisible() {
    if (!m_folderFiles || m_folderIndex < 0 || m_folderIndex >= static_cast<int>(m_folderFiles->size())) return;
    const float s = m_dpiScale;
    float cellW = 88.0f * s, gap = 8.0f * s, sidePad = 14.0f * s;
    float pitch = cellW + gap;
    float contentW = static_cast<float>(m_folderFiles->size()) * pitch - gap + sidePad * 2.0f;
    float winW = static_cast<float>(m_width);
    if (contentW <= winW) {
        m_thumbScrollX = 0.0f;
        return;
    }

    float itemLeft = sidePad + static_cast<float>(m_folderIndex) * pitch;
    float itemRight = itemLeft + cellW;
    float viewLeft = m_thumbScrollX + sidePad;
    float viewRight = m_thumbScrollX + winW - sidePad;

    if (itemLeft < viewLeft || itemRight > viewRight) {
        // Center active thumbnail cleanly
        m_thumbScrollX = (itemLeft + cellW * 0.5f) - winW * 0.5f;
        ClampThumbScroll();
    }
}

int Renderer::HitTestThumbnail(float x, float y) const {
    if (!m_thumbStripVisibleNow || !m_folderFiles || m_folderFiles->empty()) return -1;
    if (!PointInRect(x, y, m_thumbStripRect)) return -1;

    float cellW, cellH, gap, sidePad, startX;
    GetThumbStripMetrics(cellW, cellH, gap, sidePad, startX);
    float pitch = cellW + gap;
    float relX = x - startX;
    if (relX < 0.0f) return -1;

    int idx = static_cast<int>(relX / pitch);
    if (idx < 0 || idx >= static_cast<int>(m_folderFiles->size())) return -1;

    float itemX = startX + static_cast<float>(idx) * pitch;
    float itemY = m_thumbStripRect.top + ((m_thumbStripRect.bottom - m_thumbStripRect.top) - cellH) * 0.5f;
    if (x >= itemX && x <= itemX + cellW && y >= itemY && y <= itemY + cellH) {
        return idx;
    }
    return -1;
}

bool Renderer::IsPointInThumbStrip(float x, float y) const {
    return m_thumbStripVisibleNow && PointInRect(x, y, m_thumbStripRect);
}

void Renderer::GetNeededThumbnailPaths(std::vector<std::wstring>& outPaths) const {
    outPaths.clear();
    if (!m_thumbStripVisibleNow || !m_folderFiles || m_folderFiles->empty()) return;

    float cellW, cellH, gap, sidePad, startX;
    GetThumbStripMetrics(cellW, cellH, gap, sidePad, startX);
    float pitch = cellW + gap;

    int total = static_cast<int>(m_folderFiles->size());
    int firstVis = std::clamp(static_cast<int>(std::floor((0.0f - startX) / pitch)), 0, total - 1);
    int lastVis = std::clamp(static_cast<int>(std::ceil((static_cast<float>(m_width) - startX) / pitch)), 0, total - 1);

    // Request visible range first, then +/- 6 buffer items
    for (int i = firstVis; i <= lastVis; ++i) {
        std::wstring key = ToLowerW((*m_folderFiles)[i]);
        if (m_gpuThumbMap.find(key) == m_gpuThumbMap.end()) {
            outPaths.push_back((*m_folderFiles)[i]);
        }
    }
    int bufStart = std::max(0, firstVis - 6);
    int bufEnd = std::min(total - 1, lastVis + 6);
    for (int i = bufStart; i <= bufEnd; ++i) {
        if (i >= firstVis && i <= lastVis) continue;
        std::wstring key = ToLowerW((*m_folderFiles)[i]);
        if (m_gpuThumbMap.find(key) == m_gpuThumbMap.end()) {
            outPaths.push_back((*m_folderFiles)[i]);
        }
    }
}

// ============================================================================
// Pointer & Hit Testing
// ============================================================================

void Renderer::ShowToast(const std::wstring& message, uint32_t durationMs) {
    m_toastText = message;
    m_toastExpireTick = GetTickCount64() + durationMs;
}

bool Renderer::IsToastActive() const {
    return !m_toastText.empty() && GetTickCount64() < m_toastExpireTick;
}

bool Renderer::SetMousePos(float x, float y, bool insideWindow, const RenderStatusInfo& status) {
    bool prevInside = m_mouseInside;
    HudAction prevAct = HitTest(m_mouseX, m_mouseY);
    int prevThumb = HitTestThumbnail(m_mouseX, m_mouseY);
    bool prevLeftVis = m_leftArrowVisible;
    bool prevRightVis = m_rightArrowVisible;

    m_mouseX = x;
    m_mouseY = y;
    m_mouseInside = insideWindow;

    LayoutUi(status);

    HudAction newAct = HitTest(x, y);
    int newThumb = HitTestThumbnail(x, y);

    return (prevInside != m_mouseInside) ||
           (prevAct != newAct) ||
           (prevThumb != newThumb) ||
           (prevLeftVis != m_leftArrowVisible) ||
           (prevRightVis != m_rightArrowVisible);
}

HudAction Renderer::HitTest(float x, float y) const {
    if (m_showHelp) return HudAction::Help;

    if (m_leftArrowVisible && PointInRect(x, y, m_leftArrowRect)) {
        return HudAction::Prev;
    }
    if (m_rightArrowVisible && PointInRect(x, y, m_rightArrowRect)) {
        return HudAction::Next;
    }
    if (PointInRect(x, y, m_hudBarRect)) {
        for (const auto& btn : m_buttons) {
            if (btn.enabled && PointInRect(x, y, btn.rect)) {
                return btn.action;
            }
        }
    }
    return HudAction::None;
}

bool Renderer::IsPointOverUi(float x, float y, const RenderStatusInfo& status) const {
    if (m_showHelp) return true;
    if (m_thumbStripVisibleNow && PointInRect(x, y, m_thumbStripRect)) return true;
    if ((m_showHud || status.isCropActive) && PointInRect(x, y, m_hudBarRect)) return true;
    if (m_leftArrowVisible && PointInRect(x, y, m_leftArrowRect)) return true;
    if (m_rightArrowVisible && PointInRect(x, y, m_rightArrowRect)) return true;
    return false;
}

// ============================================================================
// UI Layout
// ============================================================================

void Renderer::LayoutUi(const RenderStatusInfo& status) {
    m_buttons.clear();
    const float s = m_dpiScale;

    m_thumbStripVisibleNow = IsThumbStripShown(status.isFullscreen, status.isCropActive);
    const float stripH = 84.0f * s;
    if (m_thumbStripVisibleNow) {
        m_thumbStripRect = D2D1::RectF(0.0f, static_cast<float>(m_height) - stripH,
                                       static_cast<float>(m_width), static_cast<float>(m_height));
    } else {
        m_thumbStripRect = D2D1::RectF();
    }

    const float barH = 44.0f * s;
    const float marginBottom = m_thumbStripVisibleNow ? (stripH + 10.0f * s) : (14.0f * s);

    if (status.isCropActive) {
        // Crop Action Bar at bottom center: [ WxH px | Save As... | Copy | Cancel ]
        float readoutW = 112.0f * s;
        float saveW = 92.0f * s;
        float copyW = 72.0f * s;
        float cancelW = 76.0f * s;
        float btnH = 30.0f * s;
        float gap = 6.0f * s;
        float padX = 12.0f * s;
        float totalW = padX * 2.0f + readoutW + saveW + copyW + cancelW + gap * 3.0f;
        float barLeft = (static_cast<float>(m_width) - totalW) * 0.5f;
        float barTop = static_cast<float>(m_height) - 16.0f * s - barH;
        m_hudBarRect = D2D1::RectF(barLeft, barTop, barLeft + totalW, barTop + barH);

        float x = barLeft + padX + readoutW + gap;
        float y = barTop + (barH - btnH) * 0.5f;

        m_buttons.push_back(HudButton{ HudAction::CropSave, D2D1::RectF(x, y, x + saveW, y + btnH), false, true, true, L"Save As" });
        x += saveW + gap;
        m_buttons.push_back(HudButton{ HudAction::CropCopy, D2D1::RectF(x, y, x + copyW, y + btnH), false, true, false, L"Copy" });
        x += copyW + gap;
        m_buttons.push_back(HudButton{ HudAction::CropCancel, D2D1::RectF(x, y, x + cancelW, y + btnH), false, true, false, L"Cancel" });

        m_leftArrowVisible = false;
        m_rightArrowVisible = false;
        return;
    }

    if (!m_showHud || m_showHelp) {
        m_hudBarRect = D2D1::RectF();
    } else {
        const float btnW = 32.0f * s;
        const float btnH = 32.0f * s;
        const float gap = 2.5f * s;
        const float sepW = 10.0f * s;
        const float padX = 10.0f * s;

        bool hasImg = HasImage();
        bool hasMulti = status.totalCount > 1;
        bool canCrop = hasImg && !status.isAnimated;

        struct Spec { HudAction act; bool active; bool enabled; bool isSep; };
        Spec specs[] = {
            { HudAction::OpenFile,      false, true, false },
            { HudAction::None,          false, false, true },
            { HudAction::Prev,          false, hasMulti, false },
            { HudAction::Next,          false, hasMulti, false },
            { HudAction::None,          false, false, true },
            { HudAction::ZoomOut,       false, hasImg, false },
            { HudAction::ZoomIn,        false, hasImg, false },
            { HudAction::ActualSize,    hasImg && !m_fitMode && std::fabs(m_zoom - 1.0f) < 0.015f, hasImg, false },
            { HudAction::Fit,           hasImg && m_fitMode, hasImg, false },
            { HudAction::None,          false, false, true },
            { HudAction::RotateLeft,    false, hasImg, false },
            { HudAction::RotateRight,   false, hasImg, false },
            { HudAction::FlipH,         m_flipH, hasImg, false },
            { HudAction::ToggleCrop,    false, canCrop, false },
            { HudAction::None,          false, false, true },
            { HudAction::ToggleGallery, m_showThumbStrip, hasMulti, false },
            { HudAction::Checkerboard,  m_showCheckerboard, true, false },
            { HudAction::Fullscreen,    status.isFullscreen, true, false },
            { HudAction::Help,          m_showHelp, true, false },
        };

        float contentW = 0.0f;
        for (const auto& sp : specs) {
            contentW += sp.isSep ? sepW : (btnW + gap);
        }
        if (contentW > gap) contentW -= gap;

        bool showInlineMeta = hasImg && (m_width >= static_cast<uint32_t>(860.0f * s));
        float metaW = showInlineMeta ? (180.0f * s) : 0.0f;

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
    }

    // Edge navigation circular buttons
    bool hasMulti = status.totalCount > 1;
    float arrowSz = 44.0f * s;
    float edgePad = 18.0f * s;
    float viewH = m_thumbStripVisibleNow ? (static_cast<float>(m_height) - stripH) : static_cast<float>(m_height);
    float arrowY = (viewH - arrowSz) * 0.5f;
    m_leftArrowRect = D2D1::RectF(edgePad, arrowY, edgePad + arrowSz, arrowY + arrowSz);
    m_rightArrowRect = D2D1::RectF(static_cast<float>(m_width) - edgePad - arrowSz, arrowY,
                                   static_cast<float>(m_width) - edgePad, arrowY + arrowSz);

    float edgeZone = 96.0f * s;
    bool inStrip = m_thumbStripVisibleNow && (m_mouseY >= m_thumbStripRect.top);
    m_leftArrowVisible = hasMulti && m_mouseInside && !m_showHelp && !inStrip && (m_mouseX <= edgeZone);
    m_rightArrowVisible = hasMulti && m_mouseInside && !m_showHelp && !inStrip && (m_mouseX >= static_cast<float>(m_width) - edgeZone);
}

// ============================================================================
// Rendering
// ============================================================================

void Renderer::Render(const RenderStatusInfo& status, const CropController* crop) {
    if (!EnsureDeviceResources()) return;
    if (m_bitmapDirty) {
        UploadCurrentFrameBitmap();
    }

    bool prevStrip = m_thumbStripVisibleNow;
    bool nextStrip = IsThumbStripShown(status.isFullscreen, status.isCropActive);
    if (prevStrip != nextStrip) {
        m_thumbStripVisibleNow = nextStrip;
        if (m_fitMode && HasImage()) {
            FitToWindow(m_fitAllowUpscale);
        }
    }

    LayoutUi(status);

    m_rt->BeginDraw();
    m_rt->SetTransform(D2D1::Matrix3x2F::Identity());

    m_rt->Clear(status.isFullscreen ? HexColor(0x0b0e11) : HexColor(0x151b1f));

    if (HasImage() && m_bitmap) {
        DrawImage(status);
        if (status.isCropActive && crop && crop->IsActive()) {
            DrawCropOverlay(*crop);
        }
    } else if (!status.errorText.empty()) {
        DrawErrorState(status.errorText);
    } else if (!status.isLoading) {
        DrawEmptyState();
    }

    if (m_thumbStripVisibleNow) {
        DrawThumbStrip();
    }

    if (status.isCropActive && crop && crop->IsActive()) {
        DrawCropActionBar(*crop);
    } else if (m_showHud && !m_showHelp) {
        DrawHud(status);
    }

    if (m_leftArrowVisible || m_rightArrowVisible) {
        DrawEdgeNavArrows();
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
        if (m_recreateRetries < 3) {
            ++m_recreateRetries;
            if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
        }
    } else if (SUCCEEDED(hr)) {
        m_recreateRetries = 0;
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

    if (m_showCheckerboard && m_checkerBrush) {
        float invZoom = m_zoom > 0.001f ? (1.0f / m_zoom) : 1.0f;
        m_checkerBrush->SetTransform(D2D1::Matrix3x2F::Scale(invZoom, invZoom));
        m_rt->FillRectangle(imgRect, m_checkerBrush);
    }

    D2D1_BITMAP_INTERPOLATION_MODE interp = (m_zoom >= 3.0f)
        ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
        : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;

    m_rt->DrawBitmap(m_bitmap, imgRect, 1.0f, interp);
    m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
}

void Renderer::DrawCropOverlay(const CropController& crop) {
    const float s = m_dpiScale;
    D2D1_RECT_F imgSr = GetImageScreenRect();
    D2D1_RECT_F cr = crop.GetScreenRect(imgSr);

    // 4-strip dimmed mask outside the crop region (covers full window)
    float w = static_cast<float>(m_width);
    float h = static_cast<float>(m_height);
    if (m_brushDimMask) {
        m_rt->FillRectangle(D2D1::RectF(0.0f, 0.0f, w, std::max(0.0f, cr.top)), m_brushDimMask);
        m_rt->FillRectangle(D2D1::RectF(0.0f, cr.bottom, w, h), m_brushDimMask);
        m_rt->FillRectangle(D2D1::RectF(0.0f, cr.top, std::max(0.0f, cr.left), cr.bottom), m_brushDimMask);
        m_rt->FillRectangle(D2D1::RectF(cr.right, cr.top, w, cr.bottom), m_brushDimMask);
    }

    // Subtle rule-of-thirds guides
    float cw = cr.right - cr.left;
    float ch = cr.bottom - cr.top;
    if (cw > 24.0f * s && ch > 24.0f * s) {
        m_rt->DrawLine(D2D1::Point2F(cr.left + cw / 3.0f, cr.top),
                       D2D1::Point2F(cr.left + cw / 3.0f, cr.bottom), m_brushHudBorder, 1.0f);
        m_rt->DrawLine(D2D1::Point2F(cr.left + cw * 2.0f / 3.0f, cr.top),
                       D2D1::Point2F(cr.left + cw * 2.0f / 3.0f, cr.bottom), m_brushHudBorder, 1.0f);
        m_rt->DrawLine(D2D1::Point2F(cr.left, cr.top + ch / 3.0f),
                       D2D1::Point2F(cr.right, cr.top + ch / 3.0f), m_brushHudBorder, 1.0f);
        m_rt->DrawLine(D2D1::Point2F(cr.left, cr.top + ch * 2.0f / 3.0f),
                       D2D1::Point2F(cr.right, cr.top + ch * 2.0f / 3.0f), m_brushHudBorder, 1.0f);
    }

    // Crop selection outline
    m_rt->DrawRectangle(cr, m_brushAccent, 1.8f * s);

    // 8 crisp square handles
    const float hr = 4.5f * s;
    const float mx = (cr.left + cr.right) * 0.5f;
    const float my = (cr.top + cr.bottom) * 0.5f;
    D2D1_POINT_2F pts[8] = {
        { cr.left,  cr.top },
        { mx,       cr.top },
        { cr.right, cr.top },
        { cr.right, my },
        { cr.right, cr.bottom },
        { mx,       cr.bottom },
        { cr.left,  cr.bottom },
        { cr.left,  my },
    };
    for (const auto& p : pts) {
        D2D1_RECT_F r = D2D1::RectF(p.x - hr, p.y - hr, p.x + hr, p.y + hr);
        m_rt->FillRectangle(r, m_brushText);
        m_rt->DrawRectangle(r, m_brushAccent, 1.4f * s);
    }
}

void Renderer::DrawCropActionBar(const CropController& crop) {
    const float s = m_dpiScale;
    D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(m_hudBarRect, 11.0f * s, 11.0f * s);
    m_rt->FillRoundedRectangle(pill, m_brushHudBg);
    m_rt->DrawRoundedRectangle(pill, m_brushHudBorder, 1.0f);

    uint32_t cx = 0, cy = 0, cw = 0, ch = 0;
    crop.GetPixelRect(cx, cy, cw, ch);
    if (m_fontMono) {
        wchar_t dimBuf[64];
        swprintf(dimBuf, 64, L"%u \u00D7 %u px", cw, ch);
        m_fontMono->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_fontMono->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        D2D1_RECT_F dr = D2D1::RectF(m_hudBarRect.left + 10.0f * s, m_hudBarRect.top,
                                     m_hudBarRect.left + 124.0f * s, m_hudBarRect.bottom);
        m_rt->DrawTextW(dimBuf, static_cast<UINT32>(wcslen(dimBuf)), m_fontMono, dr, m_brushText);
        m_fontMono->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }

    for (const auto& btn : m_buttons) {
        bool hov = btn.enabled && m_mouseInside && PointInRect(m_mouseX, m_mouseY, btn.rect);
        D2D1_ROUNDED_RECT br = D2D1::RoundedRect(btn.rect, 7.0f * s, 7.0f * s);
        if (btn.primary) {
            m_rt->FillRoundedRectangle(br, m_brushAccent);
        } else {
            m_rt->FillRoundedRectangle(br, hov ? m_brushHover : m_brushActiveBg);
            m_rt->DrawRoundedRectangle(br, m_brushHudBorder, 1.0f);
        }

        if (btn.label && m_fontSmall) {
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            m_fontSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            m_rt->DrawTextW(btn.label, static_cast<UINT32>(wcslen(btn.label)), m_fontSmall, btn.rect,
                            btn.primary ? m_brushDarkText : m_brushText);
            m_fontSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        }
    }
}

void Renderer::DrawThumbStrip() {
    if (!m_folderFiles || m_folderFiles->empty()) return;
    const float s = m_dpiScale;

    m_rt->FillRectangle(m_thumbStripRect, m_brushStripBg);
    m_rt->DrawLine(D2D1::Point2F(0.0f, m_thumbStripRect.top),
                   D2D1::Point2F(static_cast<float>(m_width), m_thumbStripRect.top),
                   m_brushHudBorder, 1.0f);

    float cellW, cellH, gap, sidePad, startX;
    GetThumbStripMetrics(cellW, cellH, gap, sidePad, startX);
    float pitch = cellW + gap;
    float itemY = m_thumbStripRect.top + ((m_thumbStripRect.bottom - m_thumbStripRect.top) - cellH) * 0.5f;

    int total = static_cast<int>(m_folderFiles->size());
    int firstVis = std::clamp(static_cast<int>(std::floor((0.0f - startX) / pitch)), 0, total - 1);
    int lastVis = std::clamp(static_cast<int>(std::ceil((static_cast<float>(m_width) - startX) / pitch)), 0, total - 1);
    int hoveredIdx = m_mouseInside ? HitTestThumbnail(m_mouseX, m_mouseY) : -1;

    m_rt->PushAxisAlignedClip(m_thumbStripRect, D2D1_ANTIALIAS_MODE_ALIASED);

    for (int i = firstVis; i <= lastVis; ++i) {
        float x = startX + static_cast<float>(i) * pitch;
        D2D1_RECT_F cell = D2D1::RectF(x, itemY, x + cellW, itemY + cellH);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(cell, 7.0f * s, 7.0f * s);

        bool isActive = (i == m_folderIndex);
        bool isHov = (i == hoveredIdx);

        m_rt->FillRoundedRectangle(rr, isActive ? m_brushActiveBg : (isHov ? m_brushHover : m_brushHudBg));

        const std::wstring& path = (*m_folderFiles)[i];
        auto it = m_gpuThumbMap.find(ToLowerW(path));
        if (it != m_gpuThumbMap.end() && it->second->second.bmp) {
            ID2D1Bitmap* bmp = it->second->second.bmp;
            D2D1_SIZE_F bsz = bmp->GetSize();
            float pad = 4.0f * s;
            float availW = std::max(4.0f, cellW - pad * 2.0f);
            float availH = std::max(4.0f, cellH - pad * 2.0f);
            float scale = std::min(availW / bsz.width, availH / bsz.height);
            float dw = bsz.width * scale;
            float dh = bsz.height * scale;
            float dx = x + (cellW - dw) * 0.5f;
            float dy = itemY + (cellH - dh) * 0.5f;
            m_rt->DrawBitmap(bmp, D2D1::RectF(dx, dy, dx + dw, dy + dh), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }

        if (isActive) {
            m_rt->DrawRoundedRectangle(rr, m_brushAccent, 2.0f * s);
        } else {
            m_rt->DrawRoundedRectangle(rr, m_brushHudBorder, 1.0f);
        }
    }

    m_rt->PopAxisAlignedClip();

    // Hovered thumbnail filename tooltip above strip
    if (hoveredIdx >= 0 && hoveredIdx < total && m_fontSmall) {
        std::wstring fname = GetFileNameOnly((*m_folderFiles)[hoveredIdx]);
        float centerX = startX + static_cast<float>(hoveredIdx) * pitch + cellW * 0.5f;
        float tipW = std::clamp(static_cast<float>(fname.size()) * 7.2f * s + 22.0f * s, 80.0f * s, 320.0f * s);
        float tipH = 26.0f * s;
        float tipLeft = std::clamp(centerX - tipW * 0.5f, 8.0f * s, std::max(8.0f * s, static_cast<float>(m_width) - tipW - 8.0f * s));
        float tipTop = m_thumbStripRect.top - tipH - 6.0f * s;
        D2D1_RECT_F tr = D2D1::RectF(tipLeft, tipTop, tipLeft + tipW, tipTop + tipH);
        m_rt->FillRoundedRectangle(D2D1::RoundedRect(tr, 8.0f * s, 8.0f * s), m_brushHudBg);
        m_rt->DrawRoundedRectangle(D2D1::RoundedRect(tr, 8.0f * s, 8.0f * s), m_brushHudBorder, 1.0f);

        m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_fontSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_rt->DrawTextW(fname.c_str(), static_cast<UINT32>(fname.size()), m_fontSmall, tr, m_brushText,
                        D2D1_DRAW_TEXT_OPTIONS_CLIP);
        m_fontSmall->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    }
}

void Renderer::DrawEmptyState() {
    const float s = m_dpiScale;
    const float cx = static_cast<float>(m_width) * 0.5f;
    const float cy = static_cast<float>(m_height) * 0.5f - 28.0f * s;

    const float box = 66.0f * s;
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
        D2D1::RectF(cx - box * 0.5f, cy - 64.0f * s, cx + box * 0.5f, cy - 64.0f * s + box),
        14.0f * s, 14.0f * s);
    m_rt->FillRoundedRectangle(rr, m_brushHudBg);
    m_rt->DrawRoundedRectangle(rr, m_brushAccent, 1.8f * s);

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
        const wchar_t* hints = L"Scroll: Zoom   \u00B7   Drag: Pan   \u00B7   C: Crop   \u00B7   G: Strip   \u00B7   F1: Shortcuts";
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

    if (HasImage() && m_width >= static_cast<uint32_t>(860.0f * s) && !m_buttons.empty() && m_fontSmall) {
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
            int segs = 12;
            float startDeg = -90.0f;
            float sweepDeg = cw ? 255.0f : -255.0f;
            D2D1_POINT_2F prev{};
            for (int i = 0; i <= segs; ++i) {
                float ang = (startDeg + sweepDeg * (static_cast<float>(i) / segs)) * 3.14159265f / 180.0f;
                D2D1_POINT_2F pt = D2D1::Point2F(cx + std::cos(ang) * rad, cy + std::sin(ang) * rad);
                if (i > 0) m_rt->DrawLine(prev, pt, brush, sw);
                prev = pt;
            }
            float dir = cw ? 1.0f : -1.0f;
            D2D1_POINT_2F tip = D2D1::Point2F(cx + dir * 2.5f * s, cy - rad);
            m_rt->DrawLine(tip, D2D1::Point2F(tip.x - dir * 3.5f * s, tip.y - 2.5f * s), brush, sw);
            m_rt->DrawLine(tip, D2D1::Point2F(tip.x - dir * 3.5f * s, tip.y + 2.8f * s), brush, sw);
            break;
        }
        case HudAction::FlipH: {
            float h = 5.5f * s, w = 6.0f * s;
            m_rt->DrawLine(D2D1::Point2F(cx, cy - h - 1.0f * s), D2D1::Point2F(cx, cy + h + 1.0f * s), m_brushMuted, 1.2f * s);
            m_rt->DrawLine(D2D1::Point2F(cx - 2.2f * s, cy - h * 0.7f), D2D1::Point2F(cx - w, cy + h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - w, cy + h * 0.7f), D2D1::Point2F(cx - 2.2f * s, cy + h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - 2.2f * s, cy + h * 0.7f), D2D1::Point2F(cx - 2.2f * s, cy - h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + 2.2f * s, cy - h * 0.7f), D2D1::Point2F(cx + w, cy + h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + w, cy + h * 0.7f), D2D1::Point2F(cx + 2.2f * s, cy + h * 0.7f), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + 2.2f * s, cy + h * 0.7f), D2D1::Point2F(cx + 2.2f * s, cy - h * 0.7f), brush, sw);
            break;
        }
        case HudAction::ToggleCrop: {
            float r = 4.2f * s, tail = 2.6f * s;
            // Intersecting L-brackets classic crop symbol
            m_rt->DrawLine(D2D1::Point2F(cx - r, cy - r - tail), D2D1::Point2F(cx - r, cy + r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - r, cy + r), D2D1::Point2F(cx + r + tail, cy + r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx - r - tail, cy - r), D2D1::Point2F(cx + r, cy - r), brush, sw);
            m_rt->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx + r, cy + r + tail), brush, sw);
            break;
        }
        case HudAction::ToggleGallery: {
            float w = 13.0f * s, h = 10.0f * s;
            float l = cx - w * 0.5f, t = cy - h * 0.5f;
            m_rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(l, t, l + w, t + h), 1.6f * s, 1.6f * s), brush, 1.3f * s);
            m_rt->DrawLine(D2D1::Point2F(l, t + h * 0.62f), D2D1::Point2F(l + w, t + h * 0.62f), brush, 1.2f * s);
            m_rt->DrawLine(D2D1::Point2F(l + w * 0.33f, t + h * 0.62f), D2D1::Point2F(l + w * 0.33f, t + h), brush, 1.2f * s);
            m_rt->DrawLine(D2D1::Point2F(l + w * 0.66f, t + h * 0.62f), D2D1::Point2F(l + w * 0.66f, t + h), brush, 1.2f * s);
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

void Renderer::DrawEdgeNavArrows() {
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
    const float cardW = std::min(580.0f * s, static_cast<float>(m_width) - 40.0f * s);
    const float cardH = std::min(460.0f * s, static_cast<float>(m_height) - 40.0f * s);
    const float left = (static_cast<float>(m_width) - cardW) * 0.5f;
    const float top = (static_cast<float>(m_height) - cardH) * 0.5f;

    if (m_brushDimMask) {
        m_rt->FillRectangle(D2D1::RectF(0, 0, static_cast<float>(m_width), static_cast<float>(m_height)), m_brushDimMask);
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
        { L"C   (Enter / Ctrl+C / Esc)", L"Crop Mode  (Save / Copy / Cancel; Shift=1:1)" },
        { L"G  /  B  /  T",              L"Thumbnail Strip  /  Checkerboard  /  Toolbar" },
        { L"F / F11   (F10)   (Ctrl+T)", L"Fullscreen   (Frameless)   (Always on Top)" },
        { L"Space   (. / ,)",            L"Play/Pause GIF   (Step frame)" },
        { L"Ctrl+O  /  Drag & Drop",     L"Open image or folder  (incl. SVG)" },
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
                            D2D1::RectF(left + 22.0f * s, y, left + 268.0f * s, y + rowH), m_brushText);
        }
        if (m_fontSmall) {
            m_fontSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            m_rt->DrawTextW(r.desc, static_cast<UINT32>(wcslen(r.desc)), m_fontSmall,
                            D2D1::RectF(left + 272.0f * s, y, left + cardW - 20.0f * s, y + rowH), m_brushMuted);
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

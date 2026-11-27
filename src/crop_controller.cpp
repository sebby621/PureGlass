#include "crop_controller.h"

#include <algorithm>
#include <cmath>

void CropController::Enter(float dispW, float dispH) {
    if (dispW < 1.0f || dispH < 1.0f) {
        Exit();
        return;
    }
    m_active = true;
    m_dragging = false;
    m_dragHandle = CropHandle::None;
    m_dispW = dispW;
    m_dispH = dispH;

    // Default selection: centered 80% region, minimum 1px
    float marginX = dispW * 0.10f;
    float marginY = dispH * 0.10f;
    m_rect.x = std::floor(marginX);
    m_rect.y = std::floor(marginY);
    m_rect.w = std::max(1.0f, std::round(dispW - marginX * 2.0f));
    m_rect.h = std::max(1.0f, std::round(dispH - marginY * 2.0f));
    ClampToBounds();
}

void CropController::Exit() {
    m_active = false;
    m_dragging = false;
    m_dragHandle = CropHandle::None;
    m_dispW = 0.0f;
    m_dispH = 0.0f;
    m_rect = {};
}

void CropController::GetPixelRect(uint32_t& outX, uint32_t& outY, uint32_t& outW, uint32_t& outH) const {
    uint32_t maxW = static_cast<uint32_t>(std::max(1.0f, m_dispW));
    uint32_t maxH = static_cast<uint32_t>(std::max(1.0f, m_dispH));

    long x0 = std::lround(m_rect.x);
    long y0 = std::lround(m_rect.y);
    long x1 = std::lround(m_rect.x + m_rect.w);
    long y1 = std::lround(m_rect.y + m_rect.h);

    x0 = std::clamp<long>(x0, 0, static_cast<long>(maxW) - 1);
    y0 = std::clamp<long>(y0, 0, static_cast<long>(maxH) - 1);
    x1 = std::clamp<long>(x1, x0 + 1, static_cast<long>(maxW));
    y1 = std::clamp<long>(y1, y0 + 1, static_cast<long>(maxH));

    outX = static_cast<uint32_t>(x0);
    outY = static_cast<uint32_t>(y0);
    outW = static_cast<uint32_t>(x1 - x0);
    outH = static_cast<uint32_t>(y1 - y0);
}

void CropController::ScreenToImage(float sx, float sy, const D2D1_RECT_F& imgScreenRect, float& outIx, float& outIy) const {
    float scrW = std::max(1.0f, imgScreenRect.right - imgScreenRect.left);
    float scrH = std::max(1.0f, imgScreenRect.bottom - imgScreenRect.top);
    outIx = std::clamp((sx - imgScreenRect.left) * (m_dispW / scrW), 0.0f, m_dispW);
    outIy = std::clamp((sy - imgScreenRect.top) * (m_dispH / scrH), 0.0f, m_dispH);
}

D2D1_RECT_F CropController::GetScreenRect(const D2D1_RECT_F& imgScreenRect) const {
    if (!m_active || m_dispW <= 0.0f || m_dispH <= 0.0f) return D2D1::RectF();
    float scaleX = (imgScreenRect.right - imgScreenRect.left) / m_dispW;
    float scaleY = (imgScreenRect.bottom - imgScreenRect.top) / m_dispH;
    return D2D1::RectF(
        imgScreenRect.left + m_rect.x * scaleX,
        imgScreenRect.top + m_rect.y * scaleY,
        imgScreenRect.left + (m_rect.x + m_rect.w) * scaleX,
        imgScreenRect.top + (m_rect.y + m_rect.h) * scaleY);
}

CropHandle CropController::HitTestHandle(float sx, float sy, const D2D1_RECT_F& imgScreenRect, float dpiScale) const {
    if (!m_active) return CropHandle::None;
    D2D1_RECT_F sr = GetScreenRect(imgScreenRect);
    const float r = 10.0f * dpiScale;
    const float mx = (sr.left + sr.right) * 0.5f;
    const float my = (sr.top + sr.bottom) * 0.5f;

    auto nearPt = [&](float px, float py) {
        return std::fabs(sx - px) <= r && std::fabs(sy - py) <= r;
    };

    if (nearPt(sr.left, sr.top))     return CropHandle::NW;
    if (nearPt(sr.right, sr.top))    return CropHandle::NE;
    if (nearPt(sr.right, sr.bottom)) return CropHandle::SE;
    if (nearPt(sr.left, sr.bottom))  return CropHandle::SW;
    if (nearPt(mx, sr.top))          return CropHandle::N;
    if (nearPt(sr.right, my))        return CropHandle::E;
    if (nearPt(mx, sr.bottom))       return CropHandle::S;
    if (nearPt(sr.left, my))         return CropHandle::W;

    // Edge strip hits even if away from midpoint
    if (sx >= sr.left - r && sx <= sr.right + r && sy >= sr.top - r && sy <= sr.top + r)       return CropHandle::N;
    if (sx >= sr.left - r && sx <= sr.right + r && sy >= sr.bottom - r && sy <= sr.bottom + r) return CropHandle::S;
    if (sy >= sr.top - r && sy <= sr.bottom + r && sx >= sr.left - r && sx <= sr.left + r)     return CropHandle::W;
    if (sy >= sr.top - r && sy <= sr.bottom + r && sx >= sr.right - r && sx <= sr.right + r)   return CropHandle::E;

    if (sx >= sr.left && sx <= sr.right && sy >= sr.top && sy <= sr.bottom) {
        return CropHandle::Move;
    }

    if (sx >= imgScreenRect.left && sx <= imgScreenRect.right &&
        sy >= imgScreenRect.top && sy <= imgScreenRect.bottom) {
        return CropHandle::NewRect;
    }
    return CropHandle::None;
}

HCURSOR CropController::GetCursorForHandle(CropHandle h) const {
    switch (h) {
        case CropHandle::NW:
        case CropHandle::SE: return LoadCursorW(nullptr, IDC_SIZENWSE);
        case CropHandle::NE:
        case CropHandle::SW: return LoadCursorW(nullptr, IDC_SIZENESW);
        case CropHandle::N:
        case CropHandle::S:  return LoadCursorW(nullptr, IDC_SIZENS);
        case CropHandle::E:
        case CropHandle::W:  return LoadCursorW(nullptr, IDC_SIZEWE);
        case CropHandle::Move:    return LoadCursorW(nullptr, IDC_SIZEALL);
        case CropHandle::NewRect: return LoadCursorW(nullptr, IDC_CROSS);
        default: return LoadCursorW(nullptr, IDC_ARROW);
    }
}

bool CropController::OnMouseDown(float sx, float sy, const D2D1_RECT_F& imgScreenRect, float dpiScale) {
    if (!m_active) return false;
    CropHandle h = HitTestHandle(sx, sy, imgScreenRect, dpiScale);
    if (h == CropHandle::None) return false;

    m_dragging = true;
    m_dragHandle = h;
    ScreenToImage(sx, sy, imgScreenRect, m_dragStartImgX, m_dragStartImgY);
    m_dragStartRect = m_rect;

    if (h == CropHandle::NewRect) {
        m_rect = { m_dragStartImgX, m_dragStartImgY, 1.0f, 1.0f };
    }
    return true;
}

bool CropController::OnMouseMove(float sx, float sy, const D2D1_RECT_F& imgScreenRect, bool shiftDown) {
    if (!m_active || !m_dragging) return false;

    float ix = 0.0f, iy = 0.0f;
    ScreenToImage(sx, sy, imgScreenRect, ix, iy);

    if (m_dragHandle == CropHandle::Move) {
        float dx = ix - m_dragStartImgX;
        float dy = iy - m_dragStartImgY;
        m_rect.x = std::clamp(m_dragStartRect.x + dx, 0.0f, std::max(0.0f, m_dispW - m_dragStartRect.w));
        m_rect.y = std::clamp(m_dragStartRect.y + dy, 0.0f, std::max(0.0f, m_dispH - m_dragStartRect.h));
        m_rect.w = m_dragStartRect.w;
        m_rect.h = m_dragStartRect.h;
        return true;
    }

    if (m_dragHandle == CropHandle::NewRect) {
        float dx = ix - m_dragStartImgX;
        float dy = iy - m_dragStartImgY;
        if (shiftDown) {
            float side = std::max(std::fabs(dx), std::fabs(dy));
            float sxDir = dx >= 0.0f ? 1.0f : -1.0f;
            float syDir = dy >= 0.0f ? 1.0f : -1.0f;
            float maxSideX = sxDir > 0 ? (m_dispW - m_dragStartImgX) : m_dragStartImgX;
            float maxSideY = syDir > 0 ? (m_dispH - m_dragStartImgY) : m_dragStartImgY;
            side = std::min(side, std::min(maxSideX, maxSideY));
            dx = sxDir * side;
            dy = syDir * side;
        }
        float x0 = std::min(m_dragStartImgX, m_dragStartImgX + dx);
        float y0 = std::min(m_dragStartImgY, m_dragStartImgY + dy);
        float x1 = std::max(m_dragStartImgX, m_dragStartImgX + dx);
        float y1 = std::max(m_dragStartImgY, m_dragStartImgY + dy);
        m_rect = { x0, y0, std::max(1.0f, x1 - x0), std::max(1.0f, y1 - y0) };
        ClampToBounds();
        return true;
    }

    float l = m_dragStartRect.x;
    float t = m_dragStartRect.y;
    float r = m_dragStartRect.x + m_dragStartRect.w;
    float b = m_dragStartRect.y + m_dragStartRect.h;

    switch (m_dragHandle) {
        case CropHandle::NW: l = ix; t = iy; break;
        case CropHandle::N:  t = iy; break;
        case CropHandle::NE: r = ix; t = iy; break;
        case CropHandle::E:  r = ix; break;
        case CropHandle::SE: r = ix; b = iy; break;
        case CropHandle::S:  b = iy; break;
        case CropHandle::SW: l = ix; b = iy; break;
        case CropHandle::W:  l = ix; break;
        default: break;
    }

    // Support Shift = 1:1 square aspect ratio when dragging any corner handle
    bool isCorner = (m_dragHandle == CropHandle::NW || m_dragHandle == CropHandle::NE ||
                     m_dragHandle == CropHandle::SE || m_dragHandle == CropHandle::SW);
    if (shiftDown && isCorner) {
        float anchorX = (m_dragHandle == CropHandle::NW || m_dragHandle == CropHandle::SW) ? r : l;
        float anchorY = (m_dragHandle == CropHandle::NW || m_dragHandle == CropHandle::NE) ? b : t;
        float dx = ix - anchorX;
        float dy = iy - anchorY;
        float sxDir = dx >= 0.0f ? 1.0f : -1.0f;
        float syDir = dy >= 0.0f ? 1.0f : -1.0f;
        float side = std::max(std::fabs(dx), std::fabs(dy));
        float maxSideX = sxDir > 0 ? (m_dispW - anchorX) : anchorX;
        float maxSideY = syDir > 0 ? (m_dispH - anchorY) : anchorY;
        side = std::max(1.0f, std::min(side, std::min(maxSideX, maxSideY)));
        l = std::min(anchorX, anchorX + sxDir * side);
        r = std::max(anchorX, anchorX + sxDir * side);
        t = std::min(anchorY, anchorY + syDir * side);
        b = std::max(anchorY, anchorY + syDir * side);
    }

    // Handle crossing opposite edge cleanly without negative width/height
    float nl = std::min(l, r);
    float nr = std::max(l, r);
    float nt = std::min(t, b);
    float nb = std::max(t, b);

    m_rect.x = std::round(nl);
    m_rect.y = std::round(nt);
    m_rect.w = std::max(1.0f, std::round(nr - nl));
    m_rect.h = std::max(1.0f, std::round(nb - nt));
    ClampToBounds();
    return true;
}

bool CropController::OnMouseUp() {
    if (!m_dragging) return false;
    m_dragging = false;
    m_dragHandle = CropHandle::None;
    return true;
}

void CropController::ClampToBounds() {
    if (m_dispW < 1.0f || m_dispH < 1.0f) return;
    m_rect.x = std::clamp(m_rect.x, 0.0f, m_dispW - 1.0f);
    m_rect.y = std::clamp(m_rect.y, 0.0f, m_dispH - 1.0f);
    m_rect.w = std::clamp(m_rect.w, 1.0f, m_dispW - m_rect.x);
    m_rect.h = std::clamp(m_rect.h, 1.0f, m_dispH - m_rect.y);
}

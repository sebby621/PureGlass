#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d2d1.h>
#include <cstdint>

enum class CropHandle {
    None = 0,
    Move,
    NW,
    N,
    NE,
    E,
    SE,
    S,
    SW,
    W,
    NewRect
};

struct CropRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

// Manages interactive crop selection in display-oriented image pixel coordinates [0..dispW] x [0..dispH].
class CropController {
public:
    void Enter(float dispW, float dispH);
    void Exit();
    bool IsActive() const { return m_active; }
    bool IsDragging() const { return m_dragging; }

    CropRect GetRect() const { return m_rect; }
    void GetPixelRect(uint32_t& outX, uint32_t& outY, uint32_t& outW, uint32_t& outH) const;

    CropHandle HitTestHandle(float sx, float sy, const D2D1_RECT_F& imgScreenRect, float dpiScale) const;
    HCURSOR GetCursorForHandle(CropHandle h) const;

    bool OnMouseDown(float sx, float sy, const D2D1_RECT_F& imgScreenRect, float dpiScale);
    bool OnMouseMove(float sx, float sy, const D2D1_RECT_F& imgScreenRect, bool shiftDown);
    bool OnMouseUp();

    // Converts the current crop rect into screen coordinates for rendering.
    D2D1_RECT_F GetScreenRect(const D2D1_RECT_F& imgScreenRect) const;

private:
    void ClampToBounds();
    void ScreenToImage(float sx, float sy, const D2D1_RECT_F& imgScreenRect, float& outIx, float& outIy) const;

    bool m_active = false;
    bool m_dragging = false;
    float m_dispW = 0.0f;
    float m_dispH = 0.0f;
    CropRect m_rect{};

    CropHandle m_dragHandle = CropHandle::None;
    float m_dragStartImgX = 0.0f;
    float m_dragStartImgY = 0.0f;
    CropRect m_dragStartRect{};
};

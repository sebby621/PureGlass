#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Thread-local/worker-owned native Direct2D SVG rasterizer (Windows 10 RS2+ / Windows 11).
// Lazily loads d3d11.dll on first SVG decode so startup without SVG pays zero DLL cost.
class SvgDecoderContext {
public:
    SvgDecoderContext();
    ~SvgDecoderContext();

    SvgDecoderContext(const SvgDecoderContext&) = delete;
    SvgDecoderContext& operator=(const SvgDecoderContext&) = delete;

    // Decodes an SVG file into 32bpp premultiplied BGRA pixels (stride = outW * 4).
    // When maxDim <= 256, rasterizes cleanly inside maxDim x maxDim for thumbnail display.
    // When maxDim > 256, scales longest side into [1024, min(maxDim, 2048)] for crisp full viewing.
    bool Decode(const std::wstring& path, uint32_t maxDim,
                uint32_t& outW, uint32_t& outH, uint64_t& outFileSize,
                std::vector<uint8_t>& outPixels, std::wstring& outError);

    void Shutdown();

private:
    bool EnsureInitialized();

    struct Impl;
    Impl* m_impl = nullptr;
};

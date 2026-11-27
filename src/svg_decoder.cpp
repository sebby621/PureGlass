#include "svg_decoder.h"
#include "com_ptr.h"

#include <d2d1_3.h>
#include <d2d1svg.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <shlwapi.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace {

using PfnD3D11CreateDevice = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT,
    const D3D_FEATURE_LEVEL*, UINT, UINT,
    ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

bool ReadSvgBytesNonLocking(const std::wstring& path, uint64_t& outFileSize,
                            std::vector<uint8_t>& outBytes, std::wstring& outError) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        outError = L"Cannot open SVG file";
        return false;
    }

    LARGE_INTEGER liSize{};
    if (!GetFileSizeEx(hFile, &liSize) || liSize.QuadPart <= 0) {
        CloseHandle(hFile);
        outError = L"SVG file is empty";
        return false;
    }

    constexpr uint64_t MAX_SVG_BYTES = 32ull * 1024ull * 1024ull;
    if (static_cast<uint64_t>(liSize.QuadPart) > MAX_SVG_BYTES) {
        CloseHandle(hFile);
        outError = L"SVG file exceeds 32 MB limit";
        return false;
    }

    outFileSize = static_cast<uint64_t>(liSize.QuadPart);
    try {
        outBytes.resize(static_cast<size_t>(outFileSize));
    } catch (const std::bad_alloc&) {
        CloseHandle(hFile);
        outError = L"Out of memory reading SVG";
        return false;
    }

    size_t totalRead = 0;
    while (totalRead < outBytes.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(outBytes.size() - totalRead, 4u * 1024u * 1024u));
        DWORD got = 0;
        if (!ReadFile(hFile, outBytes.data() + totalRead, chunk, &got, nullptr) || got == 0) {
            CloseHandle(hFile);
            outError = L"Failed reading SVG file";
            return false;
        }
        totalRead += got;
    }
    CloseHandle(hFile);
    return true;
}

} // namespace

struct SvgDecoderContext::Impl {
    HMODULE hD3d11 = nullptr;
    ComPtr<ID2D1Factory6> factory;
    ComPtr<ID3D11Device> d3dDevice;
    ComPtr<ID2D1Device5> d2dDevice;
    ComPtr<ID2D1DeviceContext5> dc5;
};

SvgDecoderContext::SvgDecoderContext() = default;

SvgDecoderContext::~SvgDecoderContext() {
    Shutdown();
}

void SvgDecoderContext::Shutdown() {
    if (!m_impl) return;
    m_impl->dc5.Reset();
    m_impl->d2dDevice.Reset();
    m_impl->d3dDevice.Reset();
    m_impl->factory.Reset();
    if (m_impl->hD3d11) {
        FreeLibrary(m_impl->hD3d11);
        m_impl->hD3d11 = nullptr;
    }
    delete m_impl;
    m_impl = nullptr;
}

bool SvgDecoderContext::EnsureInitialized() {
    if (m_impl && m_impl->dc5) return true;
    if (!m_impl) m_impl = new Impl();

    if (!m_impl->hD3d11) {
        m_impl->hD3d11 = LoadLibraryW(L"d3d11.dll");
        if (!m_impl->hD3d11) return false;
    }

    FARPROC proc = GetProcAddress(m_impl->hD3d11, "D3D11CreateDevice");
    PfnD3D11CreateDevice pfnCreate = nullptr;
    if (proc) std::memcpy(&pfnCreate, &proc, sizeof(pfnCreate));
    if (!pfnCreate) return false;

    D2D1_FACTORY_OPTIONS opts{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory6), &opts,
                                 reinterpret_cast<void**>(m_impl->factory.Put()))) || !m_impl->factory) {
        return false;
    }

    static const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };

    // Prefer WARP on background decode threads: avoids GPU contention & works reliably headless/multi-thread.
    HRESULT hr = pfnCreate(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
        m_impl->d3dDevice.Put(), nullptr, nullptr);
    if (FAILED(hr) || !m_impl->d3dDevice) {
        hr = pfnCreate(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            m_impl->d3dDevice.Put(), nullptr, nullptr);
    }
    if (FAILED(hr) || !m_impl->d3dDevice) {
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(m_impl->d3dDevice->QueryInterface(__uuidof(IDXGIDevice),
                                                 reinterpret_cast<void**>(dxgiDevice.Put()))) || !dxgiDevice) {
        return false;
    }

    if (FAILED(m_impl->factory->CreateDevice(dxgiDevice.Get(), m_impl->d2dDevice.Put())) || !m_impl->d2dDevice) {
        return false;
    }

    if (FAILED(m_impl->d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, m_impl->dc5.Put())) ||
        !m_impl->dc5) {
        return false;
    }

    return true;
}

bool SvgDecoderContext::Decode(const std::wstring& path, uint32_t maxDim,
                               uint32_t& outW, uint32_t& outH, uint64_t& outFileSize,
                               std::vector<uint8_t>& outPixels, std::wstring& outError) {
    outW = 0;
    outH = 0;
    outFileSize = 0;
    outPixels.clear();

    std::vector<uint8_t> bytes;
    if (!ReadSvgBytesNonLocking(path, outFileSize, bytes, outError)) {
        return false;
    }

    if (!EnsureInitialized()) {
        outError = L"Direct2D SVG renderer unavailable";
        return false;
    }

    ComPtr<IStream> memStream;
    memStream.Attach(SHCreateMemStream(bytes.data(), static_cast<UINT>(bytes.size())));
    if (!memStream) {
        outError = L"Cannot allocate SVG stream";
        return false;
    }

    ComPtr<ID2D1SvgDocument> svgDoc;
    D2D1_SIZE_F initViewport = D2D1::SizeF(512.0f, 512.0f);
    HRESULT hr = m_impl->dc5->CreateSvgDocument(memStream.Get(), initViewport, svgDoc.Put());
    if (FAILED(hr) || !svgDoc) {
        outError = L"Invalid or unsupported SVG document";
        return false;
    }

    ComPtr<ID2D1SvgElement> root;
    svgDoc->GetRoot(root.Put());
    if (!root) {
        outError = L"SVG has no root element";
        return false;
    }

    D2D1_SVG_LENGTH lenW{};
    D2D1_SVG_LENGTH lenH{};
    bool hasW = SUCCEEDED(root->GetAttributeValue(L"width", &lenW)) &&
                lenW.units == D2D1_SVG_LENGTH_UNITS_NUMBER && lenW.value > 0.0f;
    bool hasH = SUCCEEDED(root->GetAttributeValue(L"height", &lenH)) &&
                lenH.units == D2D1_SVG_LENGTH_UNITS_NUMBER && lenH.value > 0.0f;

    D2D1_SVG_VIEWBOX vb{};
    bool hasVb = SUCCEEDED(root->GetAttributeValue(L"viewBox", D2D1_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX,
                                                   &vb, sizeof(vb))) &&
                 vb.width > 0.0f && vb.height > 0.0f;

    float natW = 512.0f;
    float natH = 512.0f;
    if (hasW && hasH) {
        natW = lenW.value;
        natH = lenH.value;
    } else if (hasVb) {
        natW = vb.width;
        natH = vb.height;
    } else if (hasW) {
        natW = lenW.value;
        natH = lenW.value;
    } else if (hasH) {
        natW = lenH.value;
        natH = lenH.value;
    }

    // Target rasterization resolution
    float maxTarget = (maxDim > 0 && maxDim <= 256)
        ? static_cast<float>(maxDim)
        : static_cast<float>(std::min<uint32_t>(maxDim > 0 ? maxDim : 2048u, 2048u));

    float longest = std::max(natW, natH);
    float scale = 1.0f;
    if (maxDim > 0 && maxDim <= 256) {
        scale = maxTarget / longest;
    } else {
        float desiredLongest = std::clamp(longest, 1024.0f, maxTarget);
        scale = desiredLongest / longest;
    }

    uint32_t targetW = std::clamp<uint32_t>(static_cast<uint32_t>(std::lround(natW * scale)), 1u, static_cast<uint32_t>(maxTarget));
    uint32_t targetH = std::clamp<uint32_t>(static_cast<uint32_t>(std::lround(natH * scale)), 1u, static_cast<uint32_t>(maxTarget));

    if (hasW && hasH) {
        svgDoc->SetViewportSize(D2D1::SizeF(natW, natH));
        m_impl->dc5->SetTransform(D2D1::Matrix3x2F::Scale(
            static_cast<float>(targetW) / natW,
            static_cast<float>(targetH) / natH));
    } else {
        svgDoc->SetViewportSize(D2D1::SizeF(static_cast<float>(targetW), static_cast<float>(targetH)));
        m_impl->dc5->SetTransform(D2D1::Matrix3x2F::Identity());
    }

    D2D1_BITMAP_PROPERTIES1 targetProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    ComPtr<ID2D1Bitmap1> targetBmp;
    hr = m_impl->dc5->CreateBitmap(D2D1::SizeU(targetW, targetH), nullptr, 0, &targetProps, targetBmp.Put());
    if (FAILED(hr) || !targetBmp) {
        m_impl->dc5->SetTransform(D2D1::Matrix3x2F::Identity());
        outError = L"Failed creating SVG render target";
        return false;
    }

    m_impl->dc5->SetTarget(targetBmp.Get());
    m_impl->dc5->BeginDraw();
    m_impl->dc5->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    m_impl->dc5->DrawSvgDocument(svgDoc.Get());
    hr = m_impl->dc5->EndDraw();
    m_impl->dc5->SetTarget(nullptr);
    m_impl->dc5->SetTransform(D2D1::Matrix3x2F::Identity());

    if (FAILED(hr)) {
        outError = L"Failed rendering SVG";
        return false;
    }

    D2D1_BITMAP_PROPERTIES1 stageProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);

    ComPtr<ID2D1Bitmap1> stageBmp;
    hr = m_impl->dc5->CreateBitmap(D2D1::SizeU(targetW, targetH), nullptr, 0, &stageProps, stageBmp.Put());
    if (FAILED(hr) || !stageBmp) {
        outError = L"Failed creating SVG staging bitmap";
        return false;
    }

    D2D1_POINT_2U origin = D2D1::Point2U(0, 0);
    D2D1_RECT_U srcRect = D2D1::RectU(0, 0, targetW, targetH);
    hr = stageBmp->CopyFromBitmap(&origin, targetBmp.Get(), &srcRect);
    if (FAILED(hr)) {
        outError = L"Failed reading rendered SVG";
        return false;
    }

    D2D1_MAPPED_RECT mapped{};
    hr = stageBmp->Map(D2D1_MAP_OPTIONS_READ, &mapped);
    if (FAILED(hr) || !mapped.bits) {
        outError = L"Failed mapping SVG pixels";
        return false;
    }

    const size_t rowBytes = static_cast<size_t>(targetW) * 4;
    try {
        outPixels.resize(rowBytes * targetH);
    } catch (const std::bad_alloc&) {
        stageBmp->Unmap();
        outError = L"Out of memory for SVG bitmap";
        return false;
    }

    for (uint32_t y = 0; y < targetH; ++y) {
        const uint8_t* srcRow = mapped.bits + static_cast<size_t>(y) * mapped.pitch;
        uint8_t* dstRow = outPixels.data() + static_cast<size_t>(y) * rowBytes;
        std::memcpy(dstRow, srcRow, rowBytes);
    }
    stageBmp->Unmap();

    outW = targetW;
    outH = targetH;
    return true;
}

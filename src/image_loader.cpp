#include "image_loader.h"
#include "com_ptr.h"
#include "svg_decoder.h"

#include <wincodec.h>
#include <shlwapi.h>
#include <objbase.h>
#include <ole2.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <new>
#include <unordered_set>

namespace {

std::mutex g_extMutex;
std::unordered_set<std::wstring> g_supportedExts;
bool g_extsInitialized = false;

std::wstring ContainerGuidToName(const GUID& guid, const std::wstring& path) {
    if (IsEqualGUID(guid, GUID_ContainerFormatJpeg)) return L"JPEG";
    if (IsEqualGUID(guid, GUID_ContainerFormatPng))  return L"PNG";
    if (IsEqualGUID(guid, GUID_ContainerFormatGif))  return L"GIF";
    if (IsEqualGUID(guid, GUID_ContainerFormatBmp))  return L"BMP";
    if (IsEqualGUID(guid, GUID_ContainerFormatIco))  return L"ICO";
    if (IsEqualGUID(guid, GUID_ContainerFormatTiff)) return L"TIFF";
    if (IsEqualGUID(guid, GUID_ContainerFormatWmp))  return L"JXR";
#ifdef GUID_ContainerFormatWebp
    if (IsEqualGUID(guid, GUID_ContainerFormatWebp)) return L"WEBP";
#endif
#ifdef GUID_ContainerFormatHeif
    if (IsEqualGUID(guid, GUID_ContainerFormatHeif)) return L"HEIF";
#endif
#ifdef GUID_ContainerFormatDds
    if (IsEqualGUID(guid, GUID_ContainerFormatDds))  return L"DDS";
#endif
    std::wstring ext = GetExtensionLower(path);
    if (!ext.empty() && ext[0] == L'.') {
        ext.erase(0, 1);
        for (wchar_t& c : ext) c = static_cast<wchar_t>(towupper(c));
        return ext;
    }
    return L"IMAGE";
}

uint16_t ReadUInt16Meta(IWICMetadataQueryReader* reader, const wchar_t* query, uint16_t fallback = 0) {
    if (!reader) return fallback;
    PROPVARIANT val;
    PropVariantInit(&val);
    uint16_t out = fallback;
    if (SUCCEEDED(reader->GetMetadataByName(query, &val))) {
        if (val.vt == VT_UI2) out = val.uiVal;
        else if (val.vt == VT_UI1) out = val.bVal;
        else if (val.vt == VT_UI4) out = static_cast<uint16_t>(val.ulVal);
        else if (val.vt == VT_I2 && val.iVal >= 0) out = static_cast<uint16_t>(val.iVal);
        else if (val.vt == VT_I4 && val.lVal >= 0) out = static_cast<uint16_t>(val.lVal);
    }
    PropVariantClear(&val);
    return out;
}

WICBitmapTransformOptions GetExifTransform(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(reader.Put())) || !reader) {
        return WICBitmapTransformRotate0;
    }
    static const wchar_t* queries[] = {
        L"System.Photo.Orientation",
        L"/app1/ifd/{ushort=274}",
        L"/ifd/{ushort=274}",
        L"/{ushort=274}",
    };
    uint16_t orientation = 1;
    for (const wchar_t* q : queries) {
        uint16_t v = ReadUInt16Meta(reader.Get(), q, 0);
        if (v >= 1 && v <= 8) {
            orientation = v;
            break;
        }
    }
    switch (orientation) {
        case 2: return WICBitmapTransformFlipHorizontal;
        case 3: return WICBitmapTransformRotate180;
        case 4: return WICBitmapTransformFlipVertical;
        case 5: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6: return WICBitmapTransformRotate90;
        case 7: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipVertical);
        case 8: return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
    }
}

bool ConvertSourceToPBGRA(IWICImagingFactory* factory, IWICBitmapSource* source,
                          WICBitmapTransformOptions transform, uint32_t maxW, uint32_t maxH,
                          DecodedFrame& outFrame) {
    if (!factory || !source) return false;

    IWICBitmapSource* current = source;
    ComPtr<IWICBitmapFlipRotator> rotator;
    if (transform != WICBitmapTransformRotate0) {
        if (SUCCEEDED(factory->CreateBitmapFlipRotator(rotator.Put())) &&
            SUCCEEDED(rotator->Initialize(current, transform))) {
            current = rotator.Get();
        }
    }

    UINT w = 0, h = 0;
    if (FAILED(current->GetSize(&w, &h)) || w == 0 || h == 0) {
        return false;
    }

    ComPtr<IWICBitmapScaler> scaler;
    if ((maxW > 0 && w > maxW) || (maxH > 0 && h > maxH)) {
        double scaleX = maxW > 0 ? static_cast<double>(maxW) / w : 1.0;
        double scaleY = maxH > 0 ? static_cast<double>(maxH) / h : 1.0;
        double scale = std::min(scaleX, scaleY);
        UINT nw = std::max<UINT>(1, static_cast<UINT>(std::lround(w * scale)));
        UINT nh = std::max<UINT>(1, static_cast<UINT>(std::lround(h * scale)));
        if (SUCCEEDED(factory->CreateBitmapScaler(scaler.Put())) &&
            SUCCEEDED(scaler->Initialize(current, nw, nh, WICBitmapInterpolationModeFant))) {
            current = scaler.Get();
            w = nw;
            h = nh;
        }
    }

    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(converter.Put()))) return false;
    if (FAILED(converter->Initialize(current, GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return false;
    }

    uint64_t totalBytes = static_cast<uint64_t>(w) * static_cast<uint64_t>(h) * 4ull;
    if (totalBytes == 0 || totalBytes > 512ull * 1024ull * 1024ull) {
        return false;
    }

    outFrame.width = w;
    outFrame.height = h;
    try {
        outFrame.pixels.resize(static_cast<size_t>(totalBytes));
    } catch (const std::bad_alloc&) {
        return false;
    }
    HRESULT hr = converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(totalBytes), outFrame.pixels.data());
    return SUCCEEDED(hr);
}

// Alpha-composites premultiplied BGRA src over premultiplied BGRA dst at (ox, oy).
void CompositeOver(std::vector<uint8_t>& dst, uint32_t dstW, uint32_t dstH,
                   const std::vector<uint8_t>& src, uint32_t srcW, uint32_t srcH,
                   uint32_t ox, uint32_t oy) {
    if (ox >= dstW || oy >= dstH) return;
    uint32_t copyW = std::min(srcW, dstW - ox);
    uint32_t copyH = std::min(srcH, dstH - oy);
    for (uint32_t y = 0; y < copyH; ++y) {
        uint32_t dy = oy + y;
        const uint8_t* sp = src.data() + static_cast<size_t>(y) * srcW * 4;
        uint8_t* dp = dst.data() + (static_cast<size_t>(dy) * dstW + ox) * 4;
        for (uint32_t x = 0; x < copyW; ++x) {
            uint32_t sa = sp[3];
            if (sa == 255) {
                dp[0] = sp[0];
                dp[1] = sp[1];
                dp[2] = sp[2];
                dp[3] = 255;
            } else if (sa > 0) {
                uint32_t invA = 255 - sa;
                dp[0] = static_cast<uint8_t>(std::min<uint32_t>(255, sp[0] + (dp[0] * invA + 127) / 255));
                dp[1] = static_cast<uint8_t>(std::min<uint32_t>(255, sp[1] + (dp[1] * invA + 127) / 255));
                dp[2] = static_cast<uint8_t>(std::min<uint32_t>(255, sp[2] + (dp[2] * invA + 127) / 255));
                dp[3] = static_cast<uint8_t>(std::min<uint32_t>(255, sa + (dp[3] * invA + 127) / 255));
            }
            sp += 4;
            dp += 4;
        }
    }
}

void ClearRect(std::vector<uint8_t>& dst, uint32_t dstW, uint32_t dstH,
               uint32_t ox, uint32_t oy, uint32_t rw, uint32_t rh) {
    if (ox >= dstW || oy >= dstH) return;
    uint32_t clampedW = std::min(rw, dstW - ox);
    uint32_t clampedH = std::min(rh, dstH - oy);
    if (clampedW == 0 || clampedH == 0) return;
    for (uint32_t y = 0; y < clampedH; ++y) {
        uint32_t dy = oy + y;
        uint8_t* dp = dst.data() + (static_cast<size_t>(dy) * dstW + ox) * 4;
        std::memset(dp, 0, static_cast<size_t>(clampedW) * 4);
    }
}

bool OpenDecoderNonLocking(IWICImagingFactory* factory, const std::wstring& path,
                           uint64_t& outFileSize, std::vector<uint8_t>& keepBytes,
                           ComPtr<IWICStream>& keepStream, ComPtr<IWICBitmapDecoder>& outDecoder,
                           std::wstring& outError) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        outError = L"Cannot open file";
        return false;
    }

    LARGE_INTEGER liSize{};
    if (!GetFileSizeEx(hFile, &liSize) || liSize.QuadPart <= 0) {
        CloseHandle(hFile);
        outError = L"File is empty";
        return false;
    }
    outFileSize = static_cast<uint64_t>(liSize.QuadPart);

    HRESULT hr = E_FAIL;
    constexpr uint64_t MAX_MEM_READ = 256ull * 1024ull * 1024ull;
    if (outFileSize <= MAX_MEM_READ) {
        try {
            keepBytes.resize(static_cast<size_t>(outFileSize));
        } catch (const std::bad_alloc&) {
            CloseHandle(hFile);
            outError = L"Out of memory reading file";
            return false;
        }
        size_t totalRead = 0;
        bool readOk = true;
        while (totalRead < keepBytes.size()) {
            DWORD chunk = static_cast<DWORD>(std::min<size_t>(keepBytes.size() - totalRead, 16u * 1024u * 1024u));
            DWORD got = 0;
            if (!ReadFile(hFile, keepBytes.data() + totalRead, chunk, &got, nullptr) || got == 0) {
                readOk = false;
                break;
            }
            totalRead += got;
        }
        CloseHandle(hFile);

        if (readOk && SUCCEEDED(factory->CreateStream(keepStream.Put())) &&
            SUCCEEDED(keepStream->InitializeFromMemory(keepBytes.data(), static_cast<DWORD>(keepBytes.size())))) {
            hr = factory->CreateDecoderFromStream(keepStream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, outDecoder.Put());
        }
    } else {
        CloseHandle(hFile);
        hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnDemand, outDecoder.Put());
    }

    if (FAILED(hr) || !outDecoder) {
        outError = L"Unsupported or corrupted image format";
        return false;
    }
    return true;
}

std::shared_ptr<DecodedImage> DecodeWithFactory(IWICImagingFactory* factory, SvgDecoderContext* svgCtx,
                                                const std::wstring& path, uint32_t maxDim) {
    auto result = std::make_shared<DecodedImage>();
    result->path = path;

    std::wstring ext = GetExtensionLower(path);
    if (ext == L".svg") {
        result->formatName = L"SVG";
        SvgDecoderContext localSvg;
        SvgDecoderContext* ctx = svgCtx ? svgCtx : &localSvg;
        DecodedFrame df;
        if (ctx->Decode(path, maxDim, df.width, df.height, result->fileSize, df.pixels, result->error)) {
            result->width = df.width;
            result->height = df.height;
            result->frames.push_back(std::move(df));
            result->ok = true;
        }
        return result;
    }

    if (!factory) {
        result->error = L"WIC factory unavailable";
        return result;
    }

    std::vector<uint8_t> fileBytes;
    ComPtr<IWICStream> memStream;
    ComPtr<IWICBitmapDecoder> decoder;
    if (!OpenDecoderNonLocking(factory, path, result->fileSize, fileBytes, memStream, decoder, result->error)) {
        return result;
    }

    GUID containerGuid{};
    if (SUCCEEDED(decoder->GetContainerFormat(&containerGuid))) {
        result->formatName = ContainerGuidToName(containerGuid, path);
    } else {
        result->formatName = L"IMAGE";
    }

    UINT frameCount = 0;
    if (FAILED(decoder->GetFrameCount(&frameCount)) || frameCount == 0) {
        result->error = L"Image has no frames";
        return result;
    }

    // ICO: pick highest-resolution frame.
    if (IsEqualGUID(containerGuid, GUID_ContainerFormatIco) && frameCount > 1) {
        UINT bestIdx = 0;
        uint64_t bestArea = 0;
        for (UINT i = 0; i < frameCount; ++i) {
            ComPtr<IWICBitmapFrameDecode> f;
            UINT fw = 0, fh = 0;
            if (SUCCEEDED(decoder->GetFrame(i, f.Put())) && SUCCEEDED(f->GetSize(&fw, &fh))) {
                uint64_t area = static_cast<uint64_t>(fw) * fh;
                if (area >= bestArea) {
                    bestArea = area;
                    bestIdx = i;
                }
            }
        }
        ComPtr<IWICBitmapFrameDecode> frame;
        if (SUCCEEDED(decoder->GetFrame(bestIdx, frame.Put()))) {
            DecodedFrame df;
            if (ConvertSourceToPBGRA(factory, frame.Get(), WICBitmapTransformRotate0, maxDim, maxDim, df)) {
                result->width = df.width;
                result->height = df.height;
                result->frames.push_back(std::move(df));
                result->ok = true;
                return result;
            }
        }
        result->error = L"Failed to decode icon frame";
        return result;
    }

    // Animated GIF: composite partial sub-frames safely within bounded memory.
    if (IsEqualGUID(containerGuid, GUID_ContainerFormatGif) && frameCount > 1) {
        uint32_t canvasW = 0, canvasH = 0;
        ComPtr<IWICMetadataQueryReader> decMeta;
        if (SUCCEEDED(decoder->GetMetadataQueryReader(decMeta.Put())) && decMeta) {
            canvasW = ReadUInt16Meta(decMeta.Get(), L"/logscrdesc/Width", 0);
            canvasH = ReadUInt16Meta(decMeta.Get(), L"/logscrdesc/Height", 0);
        }
        if (canvasW == 0 || canvasH == 0) {
            ComPtr<IWICBitmapFrameDecode> f0;
            UINT fw = 0, fh = 0;
            if (SUCCEEDED(decoder->GetFrame(0, f0.Put())) && SUCCEEDED(f0->GetSize(&fw, &fh))) {
                canvasW = fw;
                canvasH = fh;
            }
        }
        if (canvasW == 0 || canvasH == 0) {
            result->error = L"Invalid GIF dimensions";
            return result;
        }

        uint32_t safeMaxDim = maxDim > 0 ? std::min<uint32_t>(maxDim, 16384u) : 16384u;
        if (canvasW > safeMaxDim || canvasH > safeMaxDim) {
            result->error = L"GIF dimensions exceed texture limit";
            return result;
        }

        const uint64_t frameBytes64 = static_cast<uint64_t>(canvasW) * static_cast<uint64_t>(canvasH) * 4ull;
        constexpr uint64_t MAX_SINGLE_FRAME_BYTES = 64ull * 1024ull * 1024ull;
        if (frameBytes64 == 0 || frameBytes64 > MAX_SINGLE_FRAME_BYTES) {
            result->error = L"GIF frame exceeds memory cap";
            return result;
        }

        const size_t frameBytes = static_cast<size_t>(frameBytes64);
#if defined(_WIN64)
        constexpr size_t MAX_ANIM_BYTES = 256ull * 1024ull * 1024ull;
#else
        constexpr size_t MAX_ANIM_BYTES = 96ull * 1024ull * 1024ull;
#endif
        UINT maxFrames = static_cast<UINT>(std::max<size_t>(1, MAX_ANIM_BYTES / frameBytes));
        UINT decodeCount = std::min(frameCount, maxFrames);

        try {
            std::vector<uint8_t> canvas(frameBytes, 0);
            std::vector<uint8_t> prevCanvas;
            result->frames.reserve(decodeCount);

            for (UINT i = 0; i < decodeCount; ++i) {
                ComPtr<IWICBitmapFrameDecode> frame;
                if (FAILED(decoder->GetFrame(i, frame.Put()))) break;

                uint32_t left = 0, top = 0, delayCs = 10, disposal = 0;
                ComPtr<IWICMetadataQueryReader> fMeta;
                if (SUCCEEDED(frame->GetMetadataQueryReader(fMeta.Put())) && fMeta) {
                    left     = ReadUInt16Meta(fMeta.Get(), L"/imgdesc/Left", 0);
                    top      = ReadUInt16Meta(fMeta.Get(), L"/imgdesc/Top", 0);
                    delayCs  = ReadUInt16Meta(fMeta.Get(), L"/grctlext/Delay", 10);
                    disposal = ReadUInt16Meta(fMeta.Get(), L"/grctlext/Disposal", 0);
                }

                DecodedFrame sub;
                if (!ConvertSourceToPBGRA(factory, frame.Get(), WICBitmapTransformRotate0, canvasW, canvasH, sub)) {
                    break;
                }

                if (disposal == 3) {
                    prevCanvas = canvas;
                }

                CompositeOver(canvas, canvasW, canvasH, sub.pixels, sub.width, sub.height, left, top);

                DecodedFrame out;
                out.width = canvasW;
                out.height = canvasH;
                uint32_t delayMs = delayCs * 10u;
                out.delayMs = (delayMs < 20u) ? 100u : delayMs;
                out.pixels = canvas;
                result->frames.push_back(std::move(out));

                if (disposal == 2) {
                    ClearRect(canvas, canvasW, canvasH, left, top, sub.width, sub.height);
                } else if (disposal == 3 && prevCanvas.size() == canvas.size()) {
                    canvas = prevCanvas;
                }
            }
        } catch (const std::bad_alloc&) {
            result->frames.clear();
            result->error = L"Out of memory decoding GIF";
            return result;
        }

        if (!result->frames.empty()) {
            result->width = canvasW;
            result->height = canvasH;
            result->ok = true;
            return result;
        }
        result->error = L"Failed to decode GIF frames";
        return result;
    }

    // Standard single-frame image
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.Put())) || !frame) {
        result->error = L"Failed to read image frame";
        return result;
    }

    WICBitmapTransformOptions exifTransform = GetExifTransform(frame.Get());
    DecodedFrame df;
    if (!ConvertSourceToPBGRA(factory, frame.Get(), exifTransform, maxDim, maxDim, df)) {
        result->error = L"Failed to convert image pixels";
        return result;
    }

    result->width = df.width;
    result->height = df.height;
    result->frames.push_back(std::move(df));
    result->ok = true;
    return result;
}

std::shared_ptr<DecodedThumbnail> DecodeThumbnailWithFactory(IWICImagingFactory* factory,
                                                             SvgDecoderContext* svgCtx,
                                                             const std::wstring& path,
                                                             uint64_t folderGen) {
    auto thumb = std::make_shared<DecodedThumbnail>();
    thumb->path = path;
    thumb->folderGen = folderGen;

    constexpr uint32_t THUMB_MAX_W = 128;
    constexpr uint32_t THUMB_MAX_H = 96;

    std::wstring ext = GetExtensionLower(path);
    if (ext == L".svg") {
        SvgDecoderContext localSvg;
        SvgDecoderContext* ctx = svgCtx ? svgCtx : &localSvg;
        uint64_t fsize = 0;
        std::wstring err;
        if (ctx->Decode(path, 96, thumb->width, thumb->height, fsize, thumb->pixels, err)) {
            thumb->ok = true;
        }
        return thumb;
    }

    if (!factory) return thumb;

    std::vector<uint8_t> fileBytes;
    ComPtr<IWICStream> memStream;
    ComPtr<IWICBitmapDecoder> decoder;
    uint64_t fsize = 0;
    std::wstring err;
    if (!OpenDecoderNonLocking(factory, path, fsize, fileBytes, memStream, decoder, err)) {
        return thumb;
    }

    // Try fast embedded thumbnail when available, then downscale if still larger than strip cell
    ComPtr<IWICBitmapSource> src;
    if (FAILED(decoder->GetThumbnail(src.Put())) || !src) {
        ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, frame.Put())) || !frame) return thumb;

        WICBitmapTransformOptions exif = GetExifTransform(frame.Get());
        DecodedFrame df;
        if (ConvertSourceToPBGRA(factory, frame.Get(), exif, THUMB_MAX_W, THUMB_MAX_H, df)) {
            thumb->width = df.width;
            thumb->height = df.height;
            thumb->pixels = std::move(df.pixels);
            thumb->ok = true;
        }
        return thumb;
    }

    DecodedFrame df;
    if (ConvertSourceToPBGRA(factory, src.Get(), WICBitmapTransformRotate0, THUMB_MAX_W, THUMB_MAX_H, df)) {
        thumb->width = df.width;
        thumb->height = df.height;
        thumb->pixels = std::move(df.pixels);
        thumb->ok = true;
    }
    return thumb;
}

bool TryDecodeDibFromHGlobal(IWICImagingFactory* factory, HGLOBAL hData, DecodedFrame& outFrame) {
    if (!factory || !hData) return false;
    SIZE_T sz = GlobalSize(hData);
    void* raw = GlobalLock(hData);
    if (!raw || sz < sizeof(BITMAPINFOHEADER)) {
        if (raw) GlobalUnlock(hData);
        return false;
    }

    const auto* bih = static_cast<const BITMAPINFOHEADER*>(raw);
    if (bih->biSize < sizeof(BITMAPINFOHEADER) || bih->biWidth <= 0 || bih->biHeight == 0) {
        GlobalUnlock(hData);
        return false;
    }

    const uint32_t w = static_cast<uint32_t>(bih->biWidth);
    const bool topDown = (bih->biHeight < 0);
    const uint32_t h = static_cast<uint32_t>(topDown ? -bih->biHeight : bih->biHeight);
    if (w > 16384 || h > 16384) {
        GlobalUnlock(hData);
        return false;
    }

    if (bih->biBitCount == 32 && (bih->biCompression == BI_RGB || bih->biCompression == BI_BITFIELDS)) {
        size_t hdrSize = bih->biSize;
        if (bih->biCompression == BI_BITFIELDS && bih->biSize == sizeof(BITMAPINFOHEADER)) {
            hdrSize += 12; // 3 DWORD color masks
        }
        size_t need = hdrSize + static_cast<size_t>(w) * h * 4;
        if (sz >= need) {
            const uint8_t* px = static_cast<const uint8_t*>(raw) + hdrSize;
            outFrame.width = w;
            outFrame.height = h;
            outFrame.pixels.resize(static_cast<size_t>(w) * h * 4);
            bool anyAlphaNonZero = false;
            for (uint32_t y = 0; y < h; ++y) {
                uint32_t srcY = topDown ? y : (h - 1 - y);
                const uint8_t* sp = px + static_cast<size_t>(srcY) * w * 4;
                uint8_t* dp = outFrame.pixels.data() + static_cast<size_t>(y) * w * 4;
                for (uint32_t x = 0; x < w; ++x) {
                    if (sp[3] != 0) anyAlphaNonZero = true;
                    dp[0] = sp[0];
                    dp[1] = sp[1];
                    dp[2] = sp[2];
                    dp[3] = sp[3];
                    sp += 4;
                    dp += 4;
                }
            }
            GlobalUnlock(hData);

            // Premultiply or promote opaque 0-alpha GDI bitmaps
            for (size_t i = 0; i < outFrame.pixels.size(); i += 4) {
                uint8_t a = anyAlphaNonZero ? outFrame.pixels[i + 3] : 255;
                outFrame.pixels[i + 3] = a;
                if (a < 255) {
                    outFrame.pixels[i + 0] = static_cast<uint8_t>((outFrame.pixels[i + 0] * a + 127) / 255);
                    outFrame.pixels[i + 1] = static_cast<uint8_t>((outFrame.pixels[i + 1] * a + 127) / 255);
                    outFrame.pixels[i + 2] = static_cast<uint8_t>((outFrame.pixels[i + 2] * a + 127) / 255);
                }
            }
            return true;
        }
    }

    GlobalUnlock(hData);
    return false;
}

void UnpremultiplyToBgra(const DecodedFrame& src, std::vector<uint8_t>& outBgra) {
    outBgra.resize(static_cast<size_t>(src.width) * src.height * 4);
    for (size_t i = 0; i < src.pixels.size(); i += 4) {
        uint8_t a = src.pixels[i + 3];
        if (a == 255 || a == 0) {
            outBgra[i + 0] = src.pixels[i + 0];
            outBgra[i + 1] = src.pixels[i + 1];
            outBgra[i + 2] = src.pixels[i + 2];
            outBgra[i + 3] = a;
        } else {
            outBgra[i + 0] = static_cast<uint8_t>(std::min<int>(255, (src.pixels[i + 0] * 255 + a / 2) / a));
            outBgra[i + 1] = static_cast<uint8_t>(std::min<int>(255, (src.pixels[i + 1] * 255 + a / 2) / a));
            outBgra[i + 2] = static_cast<uint8_t>(std::min<int>(255, (src.pixels[i + 2] * 255 + a / 2) / a));
            outBgra[i + 3] = a;
        }
    }
}

void CompositeOverWhiteToBgr24(const DecodedFrame& src, std::vector<uint8_t>& outBgr, uint32_t& outStride) {
    outStride = ((src.width * 3u) + 3u) & ~3u;
    outBgr.assign(static_cast<size_t>(outStride) * src.height, 0);
    for (uint32_t y = 0; y < src.height; ++y) {
        const uint8_t* sp = src.pixels.data() + static_cast<size_t>(y) * src.width * 4;
        uint8_t* dp = outBgr.data() + static_cast<size_t>(y) * outStride;
        for (uint32_t x = 0; x < src.width; ++x) {
            uint32_t invA = 255u - sp[3];
            dp[0] = static_cast<uint8_t>(std::min<uint32_t>(255u, sp[0] + invA));
            dp[1] = static_cast<uint8_t>(std::min<uint32_t>(255u, sp[1] + invA));
            dp[2] = static_cast<uint8_t>(std::min<uint32_t>(255u, sp[2] + invA));
            sp += 4;
            dp += 3;
        }
    }
}

} // namespace

void InitSupportedExtensions() {
    std::lock_guard<std::mutex> lock(g_extMutex);
    if (g_extsInitialized) return;
    g_extsInitialized = true;

    static const wchar_t* defaults[] = {
        L".jpg", L".jpeg", L".jpe", L".jfif",
        L".png", L".gif", L".bmp", L".dib",
        L".ico", L".tif", L".tiff",
        L".webp", L".heic", L".heif", L".avif",
        L".svg",
        L".jxr", L".wdp", L".hdp", L".dds", L".dng",
        L".cr2", L".cr3", L".nef", L".arw", L".orf", L".rw2"
    };
    for (const wchar_t* ext : defaults) {
        g_supportedExts.insert(ext);
    }
}

bool IsSupportedImageFile(const std::wstring& path) {
    if (!g_extsInitialized) InitSupportedExtensions();
    std::wstring ext = GetExtensionLower(path);
    if (ext.empty()) return false;
    std::lock_guard<std::mutex> lock(g_extMutex);
    return g_supportedExts.find(ext) != g_supportedExts.end();
}

std::wstring BuildOpenFileFilter() {
    if (!g_extsInitialized) InitSupportedExtensions();
    std::vector<std::wstring> exts;
    {
        std::lock_guard<std::mutex> lock(g_extMutex);
        exts.assign(g_supportedExts.begin(), g_supportedExts.end());
    }
    std::sort(exts.begin(), exts.end());

    std::wstring pattern;
    for (size_t i = 0; i < exts.size(); ++i) {
        if (i > 0) pattern += L';';
        pattern += L'*';
        pattern += exts[i];
    }

    std::wstring filter;
    filter += L"All Supported Images";
    filter.push_back(L'\0');
    filter += pattern;
    filter.push_back(L'\0');
    filter += L"All Files (*.*)";
    filter.push_back(L'\0');
    filter += L"*.*";
    filter.push_back(L'\0');
    filter.push_back(L'\0');
    return filter;
}

std::shared_ptr<DecodedImage> DecodeImageFromFile(const std::wstring& path, uint32_t maxDim) {
    ComPtr<IWICImagingFactory> factory;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.Put()));
    return DecodeWithFactory(factory.Get(), nullptr, path, maxDim);
}

std::shared_ptr<DecodedImage> DecodeImageFromClipboard(HWND hwnd) {
    auto result = std::make_shared<DecodedImage>();
    result->path = L"Clipboard";
    result->formatName = L"CLIPBOARD";

    if (!OpenClipboard(hwnd)) {
        result->error = L"Cannot access clipboard";
        return result;
    }

    ComPtr<IWICImagingFactory> factory;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.Put()));

    UINT cfPng = RegisterClipboardFormatW(L"PNG");
    if (factory && cfPng && IsClipboardFormatAvailable(cfPng)) {
        HANDLE hData = GetClipboardData(cfPng);
        if (hData) {
            SIZE_T sz = GlobalSize(hData);
            void* ptr = GlobalLock(hData);
            if (ptr && sz > 0) {
                ComPtr<IWICStream> stream;
                ComPtr<IWICBitmapDecoder> decoder;
                ComPtr<IWICBitmapFrameDecode> frame;
                if (SUCCEEDED(factory->CreateStream(stream.Put())) &&
                    SUCCEEDED(stream->InitializeFromMemory(static_cast<BYTE*>(ptr), static_cast<DWORD>(sz))) &&
                    SUCCEEDED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.Put())) &&
                    SUCCEEDED(decoder->GetFrame(0, frame.Put()))) {
                    DecodedFrame df;
                    if (ConvertSourceToPBGRA(factory.Get(), frame.Get(), WICBitmapTransformRotate0, 16384, 16384, df)) {
                        result->width = df.width;
                        result->height = df.height;
                        result->fileSize = sz;
                        result->frames.push_back(std::move(df));
                        result->ok = true;
                    }
                }
                GlobalUnlock(hData);
            }
        }
    }

    if (!result->ok && factory && IsClipboardFormatAvailable(CF_DIBV5)) {
        HANDLE hData = GetClipboardData(CF_DIBV5);
        DecodedFrame df;
        if (TryDecodeDibFromHGlobal(factory.Get(), hData, df)) {
            result->width = df.width;
            result->height = df.height;
            result->fileSize = df.pixels.size();
            result->frames.push_back(std::move(df));
            result->ok = true;
        }
    }

    if (!result->ok && factory && IsClipboardFormatAvailable(CF_BITMAP)) {
        HBITMAP hBmp = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
        if (hBmp) {
            ComPtr<IWICBitmap> wicBmp;
            if (SUCCEEDED(factory->CreateBitmapFromHBITMAP(hBmp, nullptr, WICBitmapUseAlpha, wicBmp.Put()))) {
                DecodedFrame df;
                if (ConvertSourceToPBGRA(factory.Get(), wicBmp.Get(), WICBitmapTransformRotate0, 16384, 16384, df)) {
                    bool anyAlpha = false;
                    for (size_t i = 3; i < df.pixels.size(); i += 4) {
                        if (df.pixels[i] != 0) { anyAlpha = true; break; }
                    }
                    if (!anyAlpha) {
                        // Windows screenshots/Paint leave alpha=0 in 32bpp CF_BITMAP; promote to opaque.
                        wicBmp.Reset();
                        if (SUCCEEDED(factory->CreateBitmapFromHBITMAP(hBmp, nullptr, WICBitmapIgnoreAlpha, wicBmp.Put()))) {
                            ConvertSourceToPBGRA(factory.Get(), wicBmp.Get(), WICBitmapTransformRotate0, 16384, 16384, df);
                        }
                    }
                    result->width = df.width;
                    result->height = df.height;
                    result->fileSize = df.pixels.size();
                    result->frames.push_back(std::move(df));
                    result->ok = true;
                }
            }
        }
    }

    CloseClipboard();
    if (!result->ok) {
        result->error = L"No image found in clipboard";
    }
    return result;
}

std::vector<std::wstring> ScanFolderImages(const std::wstring& folderPath) {
    std::vector<std::wstring> files;
    if (folderPath.empty()) return files;

    std::wstring base = folderPath;
    if (base.back() != L'\\' && base.back() != L'/') base.push_back(L'\\');
    std::wstring query = base + L"*";

    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileExW(query.c_str(), FindExInfoBasic, &fd,
                                    FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) return files;

    files.reserve(128);
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::wstring name = fd.cFileName;
        if (IsSupportedImageFile(name)) {
            files.push_back(base + name);
        }
    } while (FindNextFileW(hFind, &fd));

    FindClose(hFind);

    std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) {
        return StrCmpLogicalW(a.c_str(), b.c_str()) < 0;
    });

    return files;
}

DecodedFrame TransformFramePixels(const DecodedFrame& src, int rotationDeg, bool flipH, bool flipV) {
    int rot = ((rotationDeg % 360) + 360) % 360;
    if (src.width == 0 || src.height == 0 || src.pixels.empty()) return {};
    if (rot == 0 && !flipH && !flipV) return src;

    const uint32_t sw = src.width;
    const uint32_t sh = src.height;
    const bool swap = (rot == 90 || rot == 270);
    const uint32_t dw = swap ? sh : sw;
    const uint32_t dh = swap ? sw : sh;

    DecodedFrame out;
    out.width = dw;
    out.height = dh;
    out.delayMs = src.delayMs;
    out.pixels.resize(static_cast<size_t>(dw) * dh * 4);

    for (uint32_t dy = 0; dy < dh; ++dy) {
        uint8_t* dp = out.pixels.data() + static_cast<size_t>(dy) * dw * 4;
        for (uint32_t dx = 0; dx < dw; ++dx) {
            uint32_t fx = 0, fy = 0;
            switch (rot) {
                case 90:  fx = dy;          fy = sh - 1 - dx; break;
                case 180: fx = sw - 1 - dx; fy = sh - 1 - dy; break;
                case 270: fx = sw - 1 - dy; fy = dx;          break;
                default:  fx = dx;          fy = dy;          break;
            }
            uint32_t sx = flipH ? (sw - 1 - fx) : fx;
            uint32_t sy = flipV ? (sh - 1 - fy) : fy;
            const uint8_t* sp = src.pixels.data() + (static_cast<size_t>(sy) * sw + sx) * 4;
            dp[0] = sp[0];
            dp[1] = sp[1];
            dp[2] = sp[2];
            dp[3] = sp[3];
            dp += 4;
        }
    }
    return out;
}

DecodedFrame CropFramePixels(const DecodedFrame& displayFrame, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    if (displayFrame.width == 0 || displayFrame.height == 0 || displayFrame.pixels.empty()) return {};
    if (x >= displayFrame.width || y >= displayFrame.height || w == 0 || h == 0) return {};

    uint32_t cw = std::min(w, displayFrame.width - x);
    uint32_t ch = std::min(h, displayFrame.height - y);
    DecodedFrame out;
    out.width = cw;
    out.height = ch;
    out.delayMs = displayFrame.delayMs;
    out.pixels.resize(static_cast<size_t>(cw) * ch * 4);

    const size_t rowBytes = static_cast<size_t>(cw) * 4;
    for (uint32_t row = 0; row < ch; ++row) {
        const uint8_t* sp = displayFrame.pixels.data() + (static_cast<size_t>(y + row) * displayFrame.width + x) * 4;
        uint8_t* dp = out.pixels.data() + static_cast<size_t>(row) * rowBytes;
        std::memcpy(dp, sp, rowBytes);
    }
    return out;
}

bool SaveFrameToFile(const DecodedFrame& frame, const std::wstring& outPath, std::wstring& outError) {
    if (frame.width == 0 || frame.height == 0 || frame.pixels.empty()) {
        outError = L"No image pixels to save";
        return false;
    }

    std::wstring ext = GetExtensionLower(outPath);
    GUID container = GUID_ContainerFormatPng;
    bool useBgr24 = false;
    bool isJpeg = false;

    if (ext == L".jpg" || ext == L".jpeg") {
        container = GUID_ContainerFormatJpeg;
        useBgr24 = true;
        isJpeg = true;
    } else if (ext == L".bmp") {
        container = GUID_ContainerFormatBmp;
        useBgr24 = true;
    } else if (ext == L".tif" || ext == L".tiff") {
        container = GUID_ContainerFormatTiff;
    }

    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.Put()))) || !factory) {
        outError = L"WIC factory unavailable";
        return false;
    }

    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.Put())) ||
        FAILED(stream->InitializeFromFilename(outPath.c_str(), GENERIC_WRITE))) {
        outError = L"Cannot open output file for writing";
        return false;
    }

    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(factory->CreateEncoder(container, nullptr, encoder.Put())) ||
        FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
        outError = L"Cannot initialize image encoder";
        return false;
    }

    ComPtr<IWICBitmapFrameEncode> frameEnc;
    ComPtr<IPropertyBag2> props;
    if (FAILED(encoder->CreateNewFrame(frameEnc.Put(), props.Put()))) {
        outError = L"Cannot create output frame";
        return false;
    }

    if (isJpeg && props) {
        PROPBAG2 option{};
        option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT var;
        VariantInit(&var);
        var.vt = VT_R4;
        var.fltVal = 0.92f;
        props->Write(1, &option, &var);
        VariantClear(&var);
    }

    if (FAILED(frameEnc->Initialize(props.Get())) ||
        FAILED(frameEnc->SetSize(frame.width, frame.height))) {
        outError = L"Failed configuring output image";
        return false;
    }

    WICPixelFormatGUID pixFmt = useBgr24 ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frameEnc->SetPixelFormat(&pixFmt))) {
        outError = L"Unsupported output pixel format";
        return false;
    }

    if (useBgr24) {
        std::vector<uint8_t> bgr;
        uint32_t stride = 0;
        CompositeOverWhiteToBgr24(frame, bgr, stride);
        if (FAILED(frameEnc->WritePixels(frame.height, stride, static_cast<UINT>(bgr.size()), bgr.data()))) {
            outError = L"Failed writing pixels";
            return false;
        }
    } else {
        std::vector<uint8_t> bgra;
        UnpremultiplyToBgra(frame, bgra);
        uint32_t stride = frame.width * 4u;
        if (FAILED(frameEnc->WritePixels(frame.height, stride, static_cast<UINT>(bgra.size()), bgra.data()))) {
            outError = L"Failed writing pixels";
            return false;
        }
    }

    if (FAILED(frameEnc->Commit()) || FAILED(encoder->Commit())) {
        outError = L"Failed finalizing output file";
        return false;
    }
    return true;
}

// ============================================================================
// ImageLoaderService
// ============================================================================

ImageLoaderService::ImageLoaderService() = default;

ImageLoaderService::~ImageLoaderService() {
    Stop();
}

void ImageLoaderService::Start(HWND notifyHwnd, uint32_t maxTextureDim) {
    Stop();
    m_notifyHwnd = notifyHwnd;
    m_maxTextureDim = maxTextureDim;
    m_running.store(true);

    unsigned int hw = std::thread::hardware_concurrency();
    unsigned int count = std::clamp(hw / 4u, 2u, 4u);
    m_workers.reserve(count);
    for (unsigned int i = 0; i < count; ++i) {
        m_workers.emplace_back(&ImageLoaderService::DecodeWorkerLoop, this);
    }
}

void ImageLoaderService::Stop() {
    m_running.store(false);
    m_queueCv.notify_all();
    for (auto& t : m_workers) {
        if (t.joinable()) t.join();
    }
    m_workers.clear();

    {
        std::lock_guard<std::mutex> al(m_auxMutex);
        if (m_folderThread.joinable()) m_folderThread.join();
        if (m_extThread.joinable()) m_extThread.join();
    }

    std::lock_guard<std::mutex> ql(m_queueMutex);
    m_highQueue.clear();
    m_thumbQueue.clear();
    m_lowQueue.clear();
    m_inFlightFull.clear();
    m_inFlightThumb.clear();
}

std::wstring ImageLoaderService::NormalizeKey(const std::wstring& path) {
    return ToLowerW(path);
}

std::shared_ptr<DecodedImage> ImageLoaderService::GetCached(const std::wstring& path) {
    std::wstring key = NormalizeKey(path);
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto it = m_lruMap.find(key);
    if (it == m_lruMap.end()) return nullptr;
    m_lruList.splice(m_lruList.begin(), m_lruList, it->second);
    return it->second->second;
}

void ImageLoaderService::PutCached(const std::wstring& path, const std::shared_ptr<DecodedImage>& img) {
    if (path.empty() || !img || !img->ok) return;
    StoreInCache(NormalizeKey(path), img);
}

void ImageLoaderService::StoreInCache(const std::wstring& key, const std::shared_ptr<DecodedImage>& img) {
    if (!img || !img->ok) return;
    size_t imgBytes = img->MemoryBytes();
    if (imgBytes > MAX_CACHE_BYTES / 2) return;

    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto it = m_lruMap.find(key);
    if (it != m_lruMap.end()) {
        m_cacheBytes -= it->second->second->MemoryBytes();
        it->second->second = img;
        m_cacheBytes += imgBytes;
        m_lruList.splice(m_lruList.begin(), m_lruList, it->second);
    } else {
        m_lruList.emplace_front(key, img);
        m_lruMap[key] = m_lruList.begin();
        m_cacheBytes += imgBytes;
    }

    while (m_lruList.size() > MAX_CACHE_ITEMS || m_cacheBytes > MAX_CACHE_BYTES) {
        auto& back = m_lruList.back();
        m_cacheBytes -= back.second->MemoryBytes();
        m_lruMap.erase(back.first);
        m_lruList.pop_back();
    }
}

std::shared_ptr<DecodedThumbnail> ImageLoaderService::GetCachedThumbnail(const std::wstring& path) {
    std::wstring key = NormalizeKey(path);
    std::lock_guard<std::mutex> lock(m_thumbMutex);
    auto it = m_thumbMap.find(key);
    if (it == m_thumbMap.end()) return nullptr;
    m_thumbList.splice(m_thumbList.begin(), m_thumbList, it->second);
    return it->second->second;
}

void ImageLoaderService::StoreThumbInCache(const std::wstring& key, const std::shared_ptr<DecodedThumbnail>& thumb) {
    if (!thumb || !thumb->ok) return;
    std::lock_guard<std::mutex> lock(m_thumbMutex);
    auto it = m_thumbMap.find(key);
    if (it != m_thumbMap.end()) {
        it->second->second = thumb;
        m_thumbList.splice(m_thumbList.begin(), m_thumbList, it->second);
    } else {
        m_thumbList.emplace_front(key, thumb);
        m_thumbMap[key] = m_thumbList.begin();
    }
    while (m_thumbList.size() > MAX_THUMB_ITEMS) {
        auto& back = m_thumbList.back();
        m_thumbMap.erase(back.first);
        m_thumbList.pop_back();
    }
}

void ImageLoaderService::InvalidateThumbnail(const std::wstring& path) {
    std::wstring key = NormalizeKey(path);
    std::lock_guard<std::mutex> lock(m_thumbMutex);
    auto it = m_thumbMap.find(key);
    if (it != m_thumbMap.end()) {
        m_thumbList.erase(it->second);
        m_thumbMap.erase(it);
    }
}

void ImageLoaderService::ClearThumbnailCache() {
    std::lock_guard<std::mutex> lock(m_thumbMutex);
    m_thumbList.clear();
    m_thumbMap.clear();
}

void ImageLoaderService::Invalidate(const std::wstring& path) {
    std::wstring key = NormalizeKey(path);
    {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        auto it = m_lruMap.find(key);
        if (it != m_lruMap.end()) {
            m_cacheBytes -= it->second->second->MemoryBytes();
            m_lruList.erase(it->second);
            m_lruMap.erase(it);
        }
    }
    InvalidateThumbnail(path);
}

void ImageLoaderService::ClearCache() {
    {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        m_lruList.clear();
        m_lruMap.clear();
        m_cacheBytes = 0;
    }
    ClearThumbnailCache();
}

void ImageLoaderService::RequestLoad(const std::wstring& path, uint64_t generation) {
    m_latestGeneration.store(generation);
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        m_highQueue.clear();
        m_highQueue.push_back(DecodeTask{DecodeTask::Kind::HighFull, path, generation});
    }
    m_queueCv.notify_one();
}

void ImageLoaderService::Prefetch(const std::vector<std::wstring>& paths) {
    // Check cache BEFORE locking m_queueMutex to eliminate lock-inversion hazard.
    std::vector<std::pair<std::wstring, std::wstring>> uncached;
    uncached.reserve(paths.size());
    for (const auto& p : paths) {
        if (p.empty()) continue;
        if (GetCached(p)) continue;
        uncached.emplace_back(p, NormalizeKey(p));
    }

    std::lock_guard<std::mutex> lock(m_queueMutex);
    m_lowQueue.clear();
    for (const auto& item : uncached) {
        if (m_inFlightFull.find(item.second) != m_inFlightFull.end()) continue;
        m_lowQueue.push_back(DecodeTask{DecodeTask::Kind::LowPrefetch, item.first, 0});
    }
    if (!m_lowQueue.empty()) {
        m_queueCv.notify_all();
    }
}

void ImageLoaderService::RequestThumbnails(const std::vector<std::wstring>& paths, uint64_t folderGen) {
    m_latestFolderGen.store(folderGen);
    std::vector<std::pair<std::wstring, std::wstring>> uncached;
    uncached.reserve(paths.size());
    for (const auto& p : paths) {
        if (p.empty()) continue;
        if (GetCachedThumbnail(p)) continue;
        uncached.emplace_back(p, NormalizeKey(p));
    }

    std::lock_guard<std::mutex> lock(m_queueMutex);
    m_thumbQueue.clear();
    for (const auto& item : uncached) {
        if (m_inFlightThumb.find(item.second) != m_inFlightThumb.end()) continue;
        m_thumbQueue.push_back(DecodeTask{DecodeTask::Kind::Thumb, item.first, folderGen});
    }
    if (!m_thumbQueue.empty()) {
        m_queueCv.notify_all();
    }
}

void ImageLoaderService::RequestFolderScan(const std::wstring& folderPath, const std::wstring& targetPath, uint64_t generation) {
    std::lock_guard<std::mutex> al(m_auxMutex);
    if (m_folderThread.joinable()) m_folderThread.join();
    if (!m_running.load()) return;

    HWND hwnd = m_notifyHwnd;
    m_folderThread = std::thread([this, hwnd, folderPath, targetPath, generation]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        auto* res = new FolderScanResult();
        res->folderPath = folderPath;
        res->targetPath = targetPath;
        res->generation = generation;
        res->files = ScanFolderImages(folderPath);

        std::wstring targetLow = ToLowerW(targetPath);
        for (size_t i = 0; i < res->files.size(); ++i) {
            if (ToLowerW(res->files[i]) == targetLow) {
                res->targetIndex = static_cast<int>(i);
                break;
            }
        }
        CoUninitialize();

        if (!m_running.load() || !hwnd || !IsWindow(hwnd) ||
            !PostMessageW(hwnd, WM_APP_FOLDER_READY, 0, reinterpret_cast<LPARAM>(res))) {
            delete res;
        }
    });
}

void ImageLoaderService::StartCodecDiscovery() {
    std::lock_guard<std::mutex> al(m_auxMutex);
    if (m_extThread.joinable()) return;
    if (!m_running.load()) return;

    InitSupportedExtensions();
    m_extThread = std::thread([this]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::vector<std::wstring> found;
        ComPtr<IWICImagingFactory> factory;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(factory.Put()))) && factory) {
            ComPtr<IEnumUnknown> enumerator;
            if (SUCCEEDED(factory->CreateComponentEnumerator(WICDecoder, WICComponentEnumerateDefault, enumerator.Put())) && enumerator) {
                IUnknown* unk = nullptr;
                ULONG fetched = 0;
                while (m_running.load() && enumerator->Next(1, &unk, &fetched) == S_OK && fetched == 1) {
                    ComPtr<IWICBitmapDecoderInfo> info;
                    if (SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(info.Put()))) && info) {
                        UINT cch = 0;
                        if (SUCCEEDED(info->GetFileExtensions(0, nullptr, &cch)) && cch > 1) {
                            std::wstring extList(cch, L'\0');
                            if (SUCCEEDED(info->GetFileExtensions(cch, extList.data(), &cch))) {
                                size_t start = 0;
                                while (start < extList.size()) {
                                    size_t comma = extList.find(L',', start);
                                    if (comma == std::wstring::npos) comma = extList.size();
                                    std::wstring token = ToLowerW(extList.substr(start, comma - start));
                                    while (!token.empty() && (token.back() == L'\0' || token.back() == L' ')) token.pop_back();
                                    while (!token.empty() && token.front() == L' ') token.erase(token.begin());
                                    if (!token.empty() && token[0] == L'.') {
                                        found.push_back(std::move(token));
                                    }
                                    start = comma + 1;
                                }
                            }
                        }
                    }
                    unk->Release();
                }
            }
        }
        factory.Reset();
        CoUninitialize();

        if (m_running.load() && !found.empty()) {
            std::lock_guard<std::mutex> lock(g_extMutex);
            for (const auto& ext : found) {
                g_supportedExts.insert(ext);
            }
        }
    });
}

void ImageLoaderService::DecodeWorkerLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> factory;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.Put()));
    SvgDecoderContext svgCtx;

    while (m_running.load()) {
        DecodeTask task;
        std::wstring key;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueCv.wait(lock, [this]() {
                return !m_running.load() || !m_highQueue.empty() || !m_thumbQueue.empty() || !m_lowQueue.empty();
            });
            if (!m_running.load()) break;

            if (!m_highQueue.empty()) {
                task = std::move(m_highQueue.front());
                m_highQueue.pop_front();
                key = NormalizeKey(task.path);
                m_inFlightFull[key] = true;
            } else if (!m_thumbQueue.empty()) {
                task = std::move(m_thumbQueue.front());
                m_thumbQueue.pop_front();
                key = NormalizeKey(task.path);
                m_inFlightThumb[key] = true;
            } else if (!m_lowQueue.empty()) {
                task = std::move(m_lowQueue.front());
                m_lowQueue.pop_front();
                key = NormalizeKey(task.path);
                m_inFlightFull[key] = true;
            } else {
                continue;
            }
        }

        if (task.kind == DecodeTask::Kind::Thumb) {
            bool stale = task.generation < m_latestFolderGen.load();
            std::shared_ptr<DecodedThumbnail> thumb;
            if (!stale) {
                thumb = GetCachedThumbnail(task.path);
                if (!thumb) {
                    thumb = DecodeThumbnailWithFactory(factory.Get(), &svgCtx, task.path, task.generation);
                    if (thumb && thumb->ok) {
                        StoreThumbInCache(key, thumb);
                    }
                }
            }
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                m_inFlightThumb.erase(key);
            }
            if (!stale && thumb && thumb->ok && m_running.load() && m_notifyHwnd && IsWindow(m_notifyHwnd)) {
                auto* holder = new std::shared_ptr<DecodedThumbnail>(thumb);
                if (!PostMessageW(m_notifyHwnd, WM_APP_THUMB_READY,
                                  static_cast<WPARAM>(task.generation),
                                  reinterpret_cast<LPARAM>(holder))) {
                    delete holder;
                }
            }
            continue;
        }

        // HighFull or LowPrefetch
        if (task.kind == DecodeTask::Kind::HighFull && task.generation < m_latestGeneration.load()) {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            m_inFlightFull.erase(key);
            continue;
        }

        auto img = GetCached(task.path);
        if (!img) {
            img = DecodeWithFactory(factory.Get(), &svgCtx, task.path, m_maxTextureDim);
            if (img && img->ok) {
                StoreInCache(key, img);
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            m_inFlightFull.erase(key);
        }

        if (task.kind == DecodeTask::Kind::HighFull && m_running.load() && m_notifyHwnd && IsWindow(m_notifyHwnd)) {
            if (task.generation == m_latestGeneration.load()) {
                auto* holder = new std::shared_ptr<DecodedImage>(img);
                if (!PostMessageW(m_notifyHwnd, WM_APP_IMAGE_READY,
                                  static_cast<WPARAM>(task.generation),
                                  reinterpret_cast<LPARAM>(holder))) {
                    delete holder;
                }
            }
        }
    }

    svgCtx.Shutdown();
    factory.Reset();
    CoUninitialize();
}

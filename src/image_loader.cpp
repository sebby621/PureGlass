#include "image_loader.h"

#include <wincodec.h>
#include <shlwapi.h>
#include <objbase.h>
#include <ole2.h>
#include <algorithm>
#include <cwctype>
#include <cstring>
#include <unordered_set>

namespace {

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept : m_ptr(other.m_ptr) { other.m_ptr = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            m_ptr = other.m_ptr;
            other.m_ptr = nullptr;
        }
        return *this;
    }

    T* Get() const { return m_ptr; }
    T* operator->() const { return m_ptr; }
    explicit operator bool() const { return m_ptr != nullptr; }

    T** Put() {
        Reset();
        return &m_ptr;
    }

    void Reset() {
        if (m_ptr) {
            m_ptr->Release();
            m_ptr = nullptr;
        }
    }

private:
    T* m_ptr = nullptr;
};

std::mutex g_extMutex;
std::unordered_set<std::wstring> g_supportedExts;
bool g_extsInitialized = false;

std::wstring ToLowerW(std::wstring s) {
    for (wchar_t& ch : s) {
        ch = static_cast<wchar_t>(towlower(ch));
    }
    return s;
}

std::wstring GetExtensionLower(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    size_t slash = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) {
        return L"";
    }
    return ToLowerW(path.substr(dot));
}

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
                          WICBitmapTransformOptions transform, uint32_t maxDim,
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
    if (maxDim > 0 && (w > maxDim || h > maxDim)) {
        double scale = std::min(static_cast<double>(maxDim) / w, static_cast<double>(maxDim) / h);
        UINT nw = std::max<UINT>(1, static_cast<UINT>(w * scale));
        UINT nh = std::max<UINT>(1, static_cast<UINT>(h * scale));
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
    outFrame.pixels.resize(static_cast<size_t>(totalBytes));
    HRESULT hr = converter->CopyPixels(nullptr, w * 4, static_cast<UINT>(totalBytes), outFrame.pixels.data());
    return SUCCEEDED(hr);
}

// Alpha-composites premultiplied BGRA src over premultiplied BGRA dst at (ox, oy).
void CompositeOver(std::vector<uint8_t>& dst, uint32_t dstW, uint32_t dstH,
                   const std::vector<uint8_t>& src, uint32_t srcW, uint32_t srcH,
                   uint32_t ox, uint32_t oy) {
    for (uint32_t y = 0; y < srcH; ++y) {
        uint32_t dy = oy + y;
        if (dy >= dstH) break;
        const uint8_t* sp = src.data() + static_cast<size_t>(y) * srcW * 4;
        uint8_t* dp = dst.data() + (static_cast<size_t>(dy) * dstW + ox) * 4;
        for (uint32_t x = 0; x < srcW; ++x) {
            if (ox + x >= dstW) break;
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
    for (uint32_t y = 0; y < rh; ++y) {
        uint32_t dy = oy + y;
        if (dy >= dstH) break;
        uint32_t clampedW = (ox < dstW) ? std::min(rw, dstW - ox) : 0;
        if (clampedW == 0) continue;
        uint8_t* dp = dst.data() + (static_cast<size_t>(dy) * dstW + ox) * 4;
        std::memset(dp, 0, static_cast<size_t>(clampedW) * 4);
    }
}

std::shared_ptr<DecodedImage> DecodeWithFactory(IWICImagingFactory* factory, const std::wstring& path, uint32_t maxDim) {
    auto result = std::make_shared<DecodedImage>();
    result->path = path;

    if (!factory) {
        result->error = L"WIC factory unavailable";
        return result;
    }

    // Open with full sharing flags so we NEVER lock the file on disk.
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        result->error = L"Cannot open file";
        return result;
    }

    LARGE_INTEGER liSize{};
    if (GetFileSizeEx(hFile, &liSize) && liSize.QuadPart >= 0) {
        result->fileSize = static_cast<uint64_t>(liSize.QuadPart);
    }

    std::vector<uint8_t> fileBytes;
    ComPtr<IWICStream> memStream;
    ComPtr<IWICBitmapDecoder> decoder;
    HRESULT hr = E_FAIL;

    constexpr uint64_t MAX_MEM_READ = 256ull * 1024ull * 1024ull;
    if (result->fileSize > 0 && result->fileSize <= MAX_MEM_READ) {
        fileBytes.resize(static_cast<size_t>(result->fileSize));
        size_t totalRead = 0;
        bool readOk = true;
        while (totalRead < fileBytes.size()) {
            DWORD chunk = static_cast<DWORD>(std::min<size_t>(fileBytes.size() - totalRead, 16u * 1024u * 1024u));
            DWORD got = 0;
            if (!ReadFile(hFile, fileBytes.data() + totalRead, chunk, &got, nullptr) || got == 0) {
                readOk = false;
                break;
            }
            totalRead += got;
        }
        CloseHandle(hFile);
        hFile = INVALID_HANDLE_VALUE;

        if (readOk && SUCCEEDED(factory->CreateStream(memStream.Put())) &&
            SUCCEEDED(memStream->InitializeFromMemory(fileBytes.data(), static_cast<DWORD>(fileBytes.size())))) {
            hr = factory->CreateDecoderFromStream(memStream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.Put());
        }
    } else {
        CloseHandle(hFile);
        hFile = INVALID_HANDLE_VALUE;
        hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                WICDecodeMetadataCacheOnDemand, decoder.Put());
    }

    if (FAILED(hr) || !decoder) {
        result->error = L"Unsupported or corrupted image format";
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

    // ICO: pick the highest-resolution frame rather than animating icons.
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
            if (ConvertSourceToPBGRA(factory, frame.Get(), WICBitmapTransformRotate0, maxDim, df)) {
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

    // Animated GIF: properly composite partial sub-frames onto logical canvas.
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

        const size_t frameBytes = static_cast<size_t>(canvasW) * canvasH * 4;
        constexpr size_t MAX_ANIM_BYTES = 256ull * 1024ull * 1024ull;
        UINT maxFrames = frameBytes > 0 ? static_cast<UINT>(std::max<size_t>(1, MAX_ANIM_BYTES / frameBytes)) : 1;
        UINT decodeCount = std::min(frameCount, maxFrames);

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
            if (!ConvertSourceToPBGRA(factory, frame.Get(), WICBitmapTransformRotate0, 0, sub)) {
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

        if (!result->frames.empty()) {
            result->width = canvasW;
            result->height = canvasH;
            result->ok = true;
            return result;
        }
        result->error = L"Failed to decode GIF frames";
        return result;
    }

    // Standard single-frame image (JPEG, PNG, WebP, HEIC, AVIF, BMP, TIFF, RAW, etc.)
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.Put())) || !frame) {
        result->error = L"Failed to read image frame";
        return result;
    }

    WICBitmapTransformOptions exifTransform = GetExifTransform(frame.Get());
    DecodedFrame df;
    if (!ConvertSourceToPBGRA(factory, frame.Get(), exifTransform, maxDim, df)) {
        result->error = L"Failed to convert image pixels";
        return result;
    }

    result->width = df.width;
    result->height = df.height;
    result->frames.push_back(std::move(df));
    result->ok = true;
    return result;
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
        L".jxr", L".wdp", L".hdp", L".dds", L".dng",
        L".cr2", L".cr3", L".nef", L".arw", L".orf", L".rw2"
    };
    for (const wchar_t* ext : defaults) {
        g_supportedExts.insert(ext);
    }
}

void DiscoverExtraWicExtensionsAsync() {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return;
    InitSupportedExtensions();

    std::thread([]() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::vector<std::wstring> found;
        ComPtr<IWICImagingFactory> factory;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(factory.Put()))) && factory) {
            ComPtr<IEnumUnknown> enumerator;
            if (SUCCEEDED(factory->CreateComponentEnumerator(WICDecoder, WICComponentEnumerateDefault, enumerator.Put())) && enumerator) {
                IUnknown* unk = nullptr;
                ULONG fetched = 0;
                while (enumerator->Next(1, &unk, &fetched) == S_OK && fetched == 1) {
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

        if (!found.empty()) {
            std::lock_guard<std::mutex> lock(g_extMutex);
            for (const auto& ext : found) {
                g_supportedExts.insert(ext);
            }
        }
    }).detach();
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
    return DecodeWithFactory(factory.Get(), path, maxDim);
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
                    if (ConvertSourceToPBGRA(factory.Get(), frame.Get(), WICBitmapTransformRotate0, 16384, df)) {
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

    if (!result->ok && factory && IsClipboardFormatAvailable(CF_BITMAP)) {
        HBITMAP hBmp = static_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
        if (hBmp) {
            ComPtr<IWICBitmap> wicBmp;
            if (SUCCEEDED(factory->CreateBitmapFromHBITMAP(hBmp, nullptr, WICBitmapIgnoreAlpha, wicBmp.Put()))) {
                DecodedFrame df;
                if (ConvertSourceToPBGRA(factory.Get(), wicBmp.Get(), WICBitmapTransformRotate0, 16384, df)) {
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

    // Windows Explorer natural sorting (img2.jpg before img10.jpg).
    std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) {
        return StrCmpLogicalW(a.c_str(), b.c_str()) < 0;
    });

    return files;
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

    // Use 3 lightweight background threads (great match for multi-core CPU without hogging resources).
    unsigned int hw = std::thread::hardware_concurrency();
    unsigned int count = std::clamp(hw / 4u, 2u, 4u);
    m_workers.reserve(count);
    for (unsigned int i = 0; i < count; ++i) {
        m_workers.emplace_back(&ImageLoaderService::DecodeWorkerLoop, this);
    }
}

void ImageLoaderService::Stop() {
    if (!m_running.exchange(false)) return;
    m_queueCv.notify_all();
    for (auto& t : m_workers) {
        if (t.joinable()) t.join();
    }
    m_workers.clear();

    std::lock_guard<std::mutex> ql(m_queueMutex);
    m_highQueue.clear();
    m_lowQueue.clear();
    m_inFlight.clear();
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

void ImageLoaderService::StoreInCache(const std::wstring& key, const std::shared_ptr<DecodedImage>& img) {
    if (!img || !img->ok) return;
    size_t imgBytes = img->MemoryBytes();
    if (imgBytes > MAX_CACHE_BYTES / 2) return; // Don't evict whole cache for a massive animation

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

void ImageLoaderService::Invalidate(const std::wstring& path) {
    std::wstring key = NormalizeKey(path);
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    auto it = m_lruMap.find(key);
    if (it != m_lruMap.end()) {
        m_cacheBytes -= it->second->second->MemoryBytes();
        m_lruList.erase(it->second);
        m_lruMap.erase(it);
    }
}

void ImageLoaderService::ClearCache() {
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    m_lruList.clear();
    m_lruMap.clear();
    m_cacheBytes = 0;
}

void ImageLoaderService::RequestLoad(const std::wstring& path, uint64_t generation) {
    m_latestGeneration.store(generation);
    {
        std::lock_guard<std::mutex> lock(m_queueMutex);
        // Drop stale high-priority requests so rapid arrow navigation stays snappy.
        m_highQueue.clear();
        m_highQueue.push_back(DecodeTask{path, generation, true});
    }
    m_queueCv.notify_one();
}

void ImageLoaderService::Prefetch(const std::vector<std::wstring>& paths) {
    std::lock_guard<std::mutex> lock(m_queueMutex);
    m_lowQueue.clear();
    for (const auto& p : paths) {
        if (p.empty()) continue;
        std::wstring key = NormalizeKey(p);
        if (GetCached(p)) continue;
        if (m_inFlight.find(key) != m_inFlight.end()) continue;
        m_lowQueue.push_back(DecodeTask{p, 0, false});
    }
    if (!m_lowQueue.empty()) {
        m_queueCv.notify_all();
    }
}

void ImageLoaderService::RequestFolderScan(const std::wstring& folderPath, const std::wstring& targetPath, uint64_t generation) {
    HWND hwnd = m_notifyHwnd;
    std::thread([hwnd, folderPath, targetPath, generation]() {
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

        if (!hwnd || !IsWindow(hwnd) || !PostMessageW(hwnd, WM_APP_FOLDER_READY, 0, reinterpret_cast<LPARAM>(res))) {
            delete res;
        }
    }).detach();
}

void ImageLoaderService::DecodeWorkerLoop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> factory;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.Put()));

    while (m_running.load()) {
        DecodeTask task;
        std::wstring key;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueCv.wait(lock, [this]() {
                return !m_running.load() || !m_highQueue.empty() || !m_lowQueue.empty();
            });
            if (!m_running.load()) break;

            if (!m_highQueue.empty()) {
                task = std::move(m_highQueue.front());
                m_highQueue.pop_front();
            } else if (!m_lowQueue.empty()) {
                task = std::move(m_lowQueue.front());
                m_lowQueue.pop_front();
            } else {
                continue;
            }
            key = NormalizeKey(task.path);
            m_inFlight[key] = true;
        }

        // Skip stale high-priority tasks immediately
        if (task.notifyUi && task.generation < m_latestGeneration.load()) {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            m_inFlight.erase(key);
            continue;
        }

        auto img = GetCached(task.path);
        if (!img) {
            img = DecodeWithFactory(factory.Get(), task.path, m_maxTextureDim);
            if (img && img->ok) {
                StoreInCache(key, img);
            }
        }

        {
            std::lock_guard<std::mutex> lock(m_queueMutex);
            m_inFlight.erase(key);
        }

        if (task.notifyUi && m_running.load() && m_notifyHwnd && IsWindow(m_notifyHwnd)) {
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

    factory.Reset();
    CoUninitialize();
}

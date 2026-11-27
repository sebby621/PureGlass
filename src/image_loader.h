#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include <list>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>
#include <deque>

constexpr UINT WM_APP_IMAGE_READY  = WM_APP + 101;
constexpr UINT WM_APP_FOLDER_READY = WM_APP + 102;
constexpr UINT WM_APP_THUMB_READY  = WM_APP + 103;

struct DecodedFrame {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t delayMs = 100;
    std::vector<uint8_t> pixels; // 32bpp PBGRA (premultiplied), stride = width * 4
};

struct DecodedImage {
    std::wstring path;
    std::wstring formatName;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t fileSize = 0;
    uint64_t generation = 0;
    bool ok = false;
    std::wstring error;
    std::vector<DecodedFrame> frames;

    bool IsAnimated() const { return frames.size() > 1; }
    size_t MemoryBytes() const {
        size_t total = 0;
        for (const auto& f : frames) total += f.pixels.size();
        return total;
    }
};

struct DecodedThumbnail {
    std::wstring path;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t folderGen = 0;
    std::vector<uint8_t> pixels; // 32bpp PBGRA (premultiplied)
    bool ok = false;
};

struct FolderScanResult {
    std::wstring folderPath;
    std::wstring targetPath;
    std::vector<std::wstring> files;
    int targetIndex = -1;
    uint64_t generation = 0;
};

// Initializes built-in supported extensions instantaneously (< 0.01ms).
void InitSupportedExtensions();
bool IsSupportedImageFile(const std::wstring& path);
std::wstring BuildOpenFileFilter();

// Decodes an image file (including native SVG) without locking the file on disk.
std::shared_ptr<DecodedImage> DecodeImageFromFile(const std::wstring& path, uint32_t maxDim = 16384);

// Decodes an image currently on the Windows clipboard (PNG / DIBV5 / BITMAP).
std::shared_ptr<DecodedImage> DecodeImageFromClipboard(HWND hwnd);

// Scans a directory for supported images sorted with Windows Explorer natural order.
std::vector<std::wstring> ScanFolderImages(const std::wstring& folderPath);

// Pixel transform, crop, and WIC save utilities (all operate on 32bpp PBGRA frames).
DecodedFrame TransformFramePixels(const DecodedFrame& src, int rotationDeg, bool flipH, bool flipV);
DecodedFrame CropFramePixels(const DecodedFrame& displayFrame, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
bool SaveFrameToFile(const DecodedFrame& frame, const std::wstring& outPath, std::wstring& outError);

class ImageLoaderService {
public:
    ImageLoaderService();
    ~ImageLoaderService();

    void Start(HWND notifyHwnd, uint32_t maxTextureDim = 16384);
    void Stop();

    // Full-image cache & async decode
    std::shared_ptr<DecodedImage> GetCached(const std::wstring& path);
    void PutCached(const std::wstring& path, const std::shared_ptr<DecodedImage>& img);
    void RequestLoad(const std::wstring& path, uint64_t generation);
    void Prefetch(const std::vector<std::wstring>& paths);

    // Thumbnail cache & async decode (128x96 bounded)
    std::shared_ptr<DecodedThumbnail> GetCachedThumbnail(const std::wstring& path);
    void RequestThumbnails(const std::vector<std::wstring>& paths, uint64_t folderGen);
    void InvalidateThumbnail(const std::wstring& path);
    void ClearThumbnailCache();

    // Async directory scan & optional WIC codec discovery (both joined on Stop)
    void RequestFolderScan(const std::wstring& folderPath, const std::wstring& targetPath, uint64_t generation);
    void StartCodecDiscovery();

    // Removes a file from caches (e.g., on refresh or delete)
    void Invalidate(const std::wstring& path);
    void ClearCache();

private:
    struct DecodeTask {
        enum class Kind { HighFull, Thumb, LowPrefetch };
        Kind kind = Kind::HighFull;
        std::wstring path;
        uint64_t generation = 0;
    };

    void DecodeWorkerLoop();
    void StoreInCache(const std::wstring& key, const std::shared_ptr<DecodedImage>& img);
    void StoreThumbInCache(const std::wstring& key, const std::shared_ptr<DecodedThumbnail>& thumb);
    static std::wstring NormalizeKey(const std::wstring& path);

    HWND m_notifyHwnd = nullptr;
    uint32_t m_maxTextureDim = 16384;
    std::atomic<bool> m_running{false};
    std::atomic<uint64_t> m_latestGeneration{0};
    std::atomic<uint64_t> m_latestFolderGen{0};

    // Full-image LRU cache
#if defined(_WIN64)
    static constexpr size_t MAX_CACHE_ITEMS = 9;
    static constexpr size_t MAX_CACHE_BYTES = 384ull * 1024ull * 1024ull;
#else
    static constexpr size_t MAX_CACHE_ITEMS = 5;
    static constexpr size_t MAX_CACHE_BYTES = 128ull * 1024ull * 1024ull;
#endif
    std::mutex m_cacheMutex;
    std::list<std::pair<std::wstring, std::shared_ptr<DecodedImage>>> m_lruList;
    std::unordered_map<std::wstring, decltype(m_lruList)::iterator> m_lruMap;
    size_t m_cacheBytes = 0;

    // Thumbnail LRU cache
    static constexpr size_t MAX_THUMB_ITEMS = 160;
    std::mutex m_thumbMutex;
    std::list<std::pair<std::wstring, std::shared_ptr<DecodedThumbnail>>> m_thumbList;
    std::unordered_map<std::wstring, decltype(m_thumbList)::iterator> m_thumbMap;

    // Task queues
    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::deque<DecodeTask> m_highQueue;
    std::deque<DecodeTask> m_thumbQueue;
    std::deque<DecodeTask> m_lowQueue;
    std::unordered_map<std::wstring, bool> m_inFlightFull;
    std::unordered_map<std::wstring, bool> m_inFlightThumb;

    std::vector<std::thread> m_workers;
    std::mutex m_auxMutex;
    std::thread m_folderThread;
    std::thread m_extThread;
};

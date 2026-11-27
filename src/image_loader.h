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

struct FolderScanResult {
    std::wstring folderPath;
    std::wstring targetPath;
    std::vector<std::wstring> files;
    int targetIndex = -1;
    uint64_t generation = 0;
};

// Initializes built-in supported extensions instantaneously (< 0.01ms).
void InitSupportedExtensions();
// Lazily discovers any extra third-party WIC codecs installed in Windows (run off startup path).
void DiscoverExtraWicExtensionsAsync();
bool IsSupportedImageFile(const std::wstring& path);
std::wstring BuildOpenFileFilter();

// Decodes an image file without locking the file on disk.
std::shared_ptr<DecodedImage> DecodeImageFromFile(const std::wstring& path, uint32_t maxDim = 16384);

// Decodes an image currently on the Windows clipboard (PNG / DIBV5 / DIB / BITMAP).
std::shared_ptr<DecodedImage> DecodeImageFromClipboard(HWND hwnd);

// Scans a directory for supported images sorted with Windows Explorer natural order.
std::vector<std::wstring> ScanFolderImages(const std::wstring& folderPath);

class ImageLoaderService {
public:
    ImageLoaderService();
    ~ImageLoaderService();

    void Start(HWND notifyHwnd, uint32_t maxTextureDim = 16384);
    void Stop();

    // Instant cache lookup (returns nullptr on miss).
    std::shared_ptr<DecodedImage> GetCached(const std::wstring& path);

    // High-priority load request; posts WM_APP_IMAGE_READY (lParam = new shared_ptr<DecodedImage>*) when done.
    void RequestLoad(const std::wstring& path, uint64_t generation);

    // Low-priority background pre-decode of neighbor files (no UI message posted).
    void Prefetch(const std::vector<std::wstring>& paths);

    // Async directory scan; posts WM_APP_FOLDER_READY (lParam = new FolderScanResult*) when done.
    void RequestFolderScan(const std::wstring& folderPath, const std::wstring& targetPath, uint64_t generation);

    // Removes a file from cache (e.g., on refresh or delete).
    void Invalidate(const std::wstring& path);
    void ClearCache();

private:
    struct DecodeTask {
        std::wstring path;
        uint64_t generation = 0;
        bool notifyUi = false;
    };

    void DecodeWorkerLoop();
    void StoreInCache(const std::wstring& key, const std::shared_ptr<DecodedImage>& img);
    static std::wstring NormalizeKey(const std::wstring& path);

    HWND m_notifyHwnd = nullptr;
    uint32_t m_maxTextureDim = 16384;
    std::atomic<bool> m_running{false};
    std::atomic<uint64_t> m_latestGeneration{0};

    // LRU cache
    static constexpr size_t MAX_CACHE_ITEMS = 9;
    static constexpr size_t MAX_CACHE_BYTES = 384ull * 1024ull * 1024ull;
    std::mutex m_cacheMutex;
    std::list<std::pair<std::wstring, std::shared_ptr<DecodedImage>>> m_lruList;
    std::unordered_map<std::wstring, decltype(m_lruList)::iterator> m_lruMap;
    size_t m_cacheBytes = 0;

    // Task queue
    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::deque<DecodeTask> m_highQueue;
    std::deque<DecodeTask> m_lowQueue;
    std::unordered_map<std::wstring, bool> m_inFlight;

    std::vector<std::thread> m_workers;
};

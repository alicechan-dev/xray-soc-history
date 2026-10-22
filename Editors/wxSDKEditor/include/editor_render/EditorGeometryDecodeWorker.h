#ifndef XR_WX_SDK_EDITOR_EDITOR_GEOMETRY_DECODE_WORKER_H
#define XR_WX_SDK_EDITOR_EDITOR_GEOMETRY_DECODE_WORKER_H

#include "editor_assets/EditorStaticMeshDecoder.h"
#include "editor_render/EditorRenderAsset.h"

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct EditorGeometryDecodeResult
{
    std::size_t generation = 0;
    std::filesystem::path libraryRoot;
    EditorRenderObjectAsset asset;
    EditorStaticGeometryDecodeStatus status = EditorStaticGeometryDecodeStatus::Unsupported;
    EditorStaticAssetGeometry geometry;
    std::string reason;
    double milliseconds = 0.0;
};

// Runs EditorStaticMeshDecoder (file read, decode, normal generation) on one
// background thread so the UI thread never blocks on large assets.  Jobs
// carry copies of everything they read; the caller stores results into the
// geometry cache on its own thread, which keeps the cache and registry
// single-threaded.  Results from an older generation are never returned.
class EditorGeometryDecodeWorker
{
public:
    EditorGeometryDecodeWorker() = default;
    ~EditorGeometryDecodeWorker();
    EditorGeometryDecodeWorker(const EditorGeometryDecodeWorker&) = delete;
    EditorGeometryDecodeWorker& operator=(const EditorGeometryDecodeWorker&) = delete;

    void Submit(std::size_t generation, std::filesystem::path libraryRoot,
        EditorRenderObjectAsset asset, EditorStaticMeshDecoderLimits limits);
    // Finished results for the current generation, oldest first.
    std::vector<EditorGeometryDecodeResult> Collect();
    // Drops queued jobs and pending results; a decode already running
    // completes in the background and is discarded.
    void Cancel(std::size_t generation);
    std::size_t InFlight() const;
    // Stops accepting work and joins the thread (waits for a running decode).
    void Stop();

private:
    struct Job
    {
        std::size_t generation = 0;
        std::filesystem::path libraryRoot;
        EditorRenderObjectAsset asset;
        EditorStaticMeshDecoderLimits limits;
    };

    void Run();

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::vector<EditorGeometryDecodeResult> results_;
    std::thread thread_;
    std::size_t generation_ = 0;
    std::size_t running_ = 0;
    bool stopping_ = false;
};

#endif

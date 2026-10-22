#include "editor_render/EditorGeometryDecodeWorker.h"

#include <chrono>
#include <utility>

EditorGeometryDecodeWorker::~EditorGeometryDecodeWorker()
{
    Stop();
}

void EditorGeometryDecodeWorker::Submit(std::size_t generation,
    std::filesystem::path libraryRoot, EditorRenderObjectAsset asset,
    EditorStaticMeshDecoderLimits limits)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    if (generation != generation_)
    {
        generation_ = generation;
        jobs_.clear();
        results_.clear();
    }
    jobs_.push_back({generation, std::move(libraryRoot), std::move(asset), limits});
    if (!thread_.joinable()) thread_ = std::thread(&EditorGeometryDecodeWorker::Run, this);
    wake_.notify_one();
}

std::vector<EditorGeometryDecodeResult> EditorGeometryDecodeWorker::Collect()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<EditorGeometryDecodeResult> result;
    result.swap(results_);
    return result;
}

void EditorGeometryDecodeWorker::Cancel(std::size_t generation)
{
    std::lock_guard<std::mutex> lock(mutex_);
    generation_ = generation;
    jobs_.clear();
    results_.clear();
}

std::size_t EditorGeometryDecodeWorker::InFlight() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return jobs_.size() + running_;
}

void EditorGeometryDecodeWorker::Stop()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        jobs_.clear();
        results_.clear();
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void EditorGeometryDecodeWorker::Run()
{
    for (;;)
    {
        Job job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (stopping_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
            ++running_;
        }
        EditorGeometryDecodeResult result;
        const auto started = std::chrono::steady_clock::now();
        result.status = EditorStaticMeshDecoder(job.limits).Decode(
            job.libraryRoot, job.asset, result.geometry, &result.reason);
        result.milliseconds = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - started).count();
        result.generation = job.generation;
        result.libraryRoot = std::move(job.libraryRoot);
        result.asset = std::move(job.asset);
        std::lock_guard<std::mutex> lock(mutex_);
        --running_;
        if (!stopping_ && result.generation == generation_)
            results_.push_back(std::move(result));
    }
}

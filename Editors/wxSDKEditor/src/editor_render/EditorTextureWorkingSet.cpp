#include "editor_render/EditorTextureWorkingSet.h"

#include "editor_assets/EditorGameDataRoot.h"
#include "editor_assets/EditorHistoricalTexture.h"

#include <algorithm>
#include <chrono>
#include <utility>

bool IsEditorTextureFailure(EditorTextureState state)
{
    return state != EditorTextureState::Queued && state != EditorTextureState::Loading &&
        state != EditorTextureState::Ready && state != EditorTextureState::Resident;
}

const char* ToString(EditorTextureState state)
{
    switch (state)
    {
    case EditorTextureState::Queued: return "Queued";
    case EditorTextureState::Loading: return "Loading";
    case EditorTextureState::Ready: return "Ready";
    case EditorTextureState::Resident: return "Resident";
    case EditorTextureState::Missing: return "Missing";
    case EditorTextureState::Ambiguous: return "Ambiguous";
    case EditorTextureState::InvalidReference: return "InvalidReference";
    case EditorTextureState::Unsupported: return "Unsupported";
    case EditorTextureState::Malformed: return "Malformed";
    case EditorTextureState::Unavailable: return "Unavailable";
    }
    return "Unknown";
}

EditorTextureWorkingSet::EditorTextureWorkingSet(EditorTextureWorkingSetLimits limits)
    : limits_(limits)
{
}

EditorTextureWorkingSet::~EditorTextureWorkingSet()
{
    StopThread();
}

void EditorTextureWorkingSet::Bind(const EditorGameDataRoot* root)
{
    if (root != root_) Clear();
    root_ = root;
    rootGeneration_ = root_ ? root_->Generation() : 0;
}

void EditorTextureWorkingSet::SyncRoot()
{
    const std::size_t current = root_ ? root_->Generation() : 0;
    if (current == rootGeneration_) return;
    Clear();
    rootGeneration_ = current;
}

void EditorTextureWorkingSet::Reset()
{
    ++generation_;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        workerGeneration_ = generation_;
        jobs_.clear();
        results_.clear();
    }
    queue_.clear();
    queueSorted_ = true;
    for (auto it = records_.begin(); it != records_.end();)
        if (it->second.state == EditorTextureState::Resident) ++it;
        else it = records_.erase(it);
    Recount();
}

void EditorTextureWorkingSet::Clear()
{
    Reset();
    records_.clear();
    Recount();
}

void EditorTextureWorkingSet::Request(const std::string& textureId, bool selected,
    std::uint32_t rank)
{
    SyncRoot();
    const auto found = records_.find(textureId);
    if (found != records_.end())
    {
        EditorTextureRecord& record = found->second;
        if (record.state == EditorTextureState::Queued &&
            ((selected && !record.selected) || rank < record.rank))
        {
            record.selected = record.selected || selected;
            record.rank = (std::min)(record.rank, rank);
            queueSorted_ = false;
        }
        return;
    }
    EditorTextureRecord record;
    record.id = textureId;
    record.selected = selected;
    record.rank = rank;
    record.order = nextOrder_++;
    if (!root_ || !root_->IsUsable())
    {
        record.state = EditorTextureState::Unavailable;
        record.reason = "No game-data root with a textures folder is configured.";
    }
    else
    {
        const EditorTextureResolution resolution = root_->Textures().Resolve(textureId);
        record.reason = resolution.reason;
        switch (resolution.status)
        {
        case EditorTextureResolutionStatus::Resolved:
            record.state = EditorTextureState::Queued;
            record.relativePath = resolution.relativePath;
            record.sequence = resolution.sequence;
            queue_.push_back(textureId);
            queueSorted_ = false;
            break;
        case EditorTextureResolutionStatus::Missing:
            record.state = EditorTextureState::Missing; break;
        case EditorTextureResolutionStatus::Ambiguous:
            record.state = EditorTextureState::Ambiguous; break;
        case EditorTextureResolutionStatus::InvalidReference:
            record.state = EditorTextureState::InvalidReference; break;
        case EditorTextureResolutionStatus::Unsupported:
            record.state = EditorTextureState::Unsupported; break;
        case EditorTextureResolutionStatus::NoCatalog:
            record.state = EditorTextureState::Unavailable; break;
        }
    }
    records_.emplace(textureId, std::move(record));
    Recount();
}

bool EditorTextureWorkingSet::NextQueued(std::string& id)
{
    if (!queueSorted_)
    {
        // Worst first, so the best candidate is popped from the back.
        std::sort(queue_.begin(), queue_.end(), [this](const std::string& a,
            const std::string& b)
        {
            const EditorTextureRecord& left = records_.at(a);
            const EditorTextureRecord& right = records_.at(b);
            if (left.selected != right.selected) return !left.selected;
            if (left.rank != right.rank) return left.rank > right.rank;
            return left.order > right.order;
        });
        queueSorted_ = true;
    }
    while (!queue_.empty())
    {
        id = std::move(queue_.back());
        queue_.pop_back();
        const auto found = records_.find(id);
        if (found != records_.end() && found->second.state == EditorTextureState::Queued)
            return true;
    }
    return false;
}

EditorTextureWorkingSet::Result EditorTextureWorkingSet::Load(const Job& job) const
{
    Result result;
    result.generation = job.generation;
    result.id = job.id;
    const auto started = std::chrono::steady_clock::now();
    switch (LoadEditorHistoricalTexture(job.root, job.relativePath, result.texture,
        &result.reason, limits_.dds))
    {
    case EditorTextureLoadStatus::Loaded: result.state = EditorTextureState::Ready; break;
    case EditorTextureLoadStatus::Missing: result.state = EditorTextureState::Missing; break;
    case EditorTextureLoadStatus::Ambiguous: result.state = EditorTextureState::Ambiguous; break;
    case EditorTextureLoadStatus::InvalidReference: result.state = EditorTextureState::InvalidReference; break;
    case EditorTextureLoadStatus::UnsupportedFormat: result.state = EditorTextureState::Unsupported; break;
    case EditorTextureLoadStatus::Malformed: result.state = EditorTextureState::Malformed; break;
    case EditorTextureLoadStatus::Unavailable: result.state = EditorTextureState::Unavailable; break;
    }
    if (result.state == EditorTextureState::Ready && result.texture.mips.size() == 1)
    {
        // Source chains are authoritative; only single-level files get
        // levels, and a refused chain or a texture with transparent texels
        // keeps the file's single level.
        std::string reason;
        if (!GenerateEditorTextureMips(result.texture, limits_.mips, &reason))
            result.mipNote = reason;
        else if (!result.texture.generatedMips && limits_.mips.enabled &&
            (result.texture.width > 1 || result.texture.height > 1))
            result.mipNote = reason.empty() ? "Mip generation skipped." : reason;
    }
    result.milliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    return result;
}

void EditorTextureWorkingSet::Store(Result result)
{
    const auto found = records_.find(result.id);
    if (result.generation != generation_ || found == records_.end() ||
        found->second.state != EditorTextureState::Loading)
    {
        ++statistics_.staleResults;
        return;
    }
    EditorTextureRecord& record = found->second;
    record.state = result.state;
    record.reason = std::move(result.reason);
    record.loadMilliseconds = result.milliseconds;
    ++statistics_.loads;
    statistics_.loadMilliseconds += result.milliseconds;
    statistics_.maximumLoadMilliseconds =
        (std::max)(statistics_.maximumLoadMilliseconds, result.milliseconds);
    if (record.state != EditorTextureState::Ready) return;
    record.texture = std::move(result.texture);
    record.width = record.texture.width;
    record.height = record.texture.height;
    record.mipLevels = record.texture.mips.size();
    record.sourceFormat = record.texture.sourceFormat;
    record.decodedBytes = record.texture.MemoryBytes();
    record.sourceMipLevels = record.texture.sourceMipLevels;
    record.generatedMips = record.texture.generatedMips;
    record.decompressedFromBlocks = record.texture.decompressedFromBlocks;
    record.mipNote = std::move(result.mipNote);
}

std::size_t EditorTextureWorkingSet::Collect()
{
    std::vector<Result> finished;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        finished.swap(results_);
    }
    std::size_t changes = 0;
    for (Result& result : finished)
    {
        const std::size_t stale = statistics_.staleResults;
        Store(std::move(result));
        if (statistics_.staleResults == stale) ++changes;
    }
    if (changes) Recount();
    return changes;
}

std::size_t EditorTextureWorkingSet::Pump()
{
    SyncRoot();
    std::size_t changes = Collect();
    std::string id;
    while (InFlight() < limits_.maximumInFlight &&
        statistics_.readyBytes < limits_.maximumReadyBytes && NextQueued(id))
    {
        EditorTextureRecord& record = records_.at(id);
        record.state = EditorTextureState::Loading;
        Job job{generation_, id, root_->Textures().Root(), record.relativePath};
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) break;
        workerGeneration_ = generation_;
        jobs_.push_back(std::move(job));
        if (!thread_.joinable()) thread_ = std::thread(&EditorTextureWorkingSet::Run, this);
        wake_.notify_one();
        ++changes;
    }
    Recount();
    return changes;
}

void EditorTextureWorkingSet::LoadQueuedNow()
{
    SyncRoot();
    Collect();
    std::string id;
    while (NextQueued(id))
    {
        EditorTextureRecord& record = records_.at(id);
        record.state = EditorTextureState::Loading;
        Store(Load({generation_, id, root_->Textures().Root(), record.relativePath}));
    }
    Recount();
}

std::size_t EditorTextureWorkingSet::InFlight() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return jobs_.size() + running_ + results_.size();
}

bool EditorTextureWorkingSet::HasPendingWork() const
{
    return !queue_.empty() || InFlight() != 0;
}

const EditorTextureRecord* EditorTextureWorkingSet::Find(std::string_view textureId) const
{
    const auto found = records_.find(std::string(textureId));
    return found == records_.end() ? nullptr : &found->second;
}

void EditorTextureWorkingSet::MarkResident(std::string_view textureId)
{
    const auto found = records_.find(std::string(textureId));
    if (found == records_.end() || found->second.state != EditorTextureState::Ready) return;
    found->second.state = EditorTextureState::Resident;
    std::vector<std::uint8_t>().swap(found->second.texture.bytes);
    Recount();
}

void EditorTextureWorkingSet::MarkEvicted(std::string_view textureId)
{
    const auto found = records_.find(std::string(textureId));
    if (found == records_.end() || found->second.state != EditorTextureState::Resident) return;
    records_.erase(found);
    Recount();
}

void EditorTextureWorkingSet::MarkAllEvicted()
{
    for (auto it = records_.begin(); it != records_.end();)
        if (it->second.state == EditorTextureState::Resident) it = records_.erase(it);
        else ++it;
    Recount();
}

void EditorTextureWorkingSet::Recount()
{
    EditorTextureWorkingSetStatistics& s = statistics_;
    s.generation = generation_;
    s.records = records_.size();
    s.queued = s.loading = s.ready = s.resident = 0;
    s.missing = s.unsupported = s.malformed = s.invalid = s.unavailable = 0;
    s.readyBytes = 0;
    for (const auto& entry : records_)
    {
        const EditorTextureRecord& record = entry.second;
        switch (record.state)
        {
        case EditorTextureState::Queued: ++s.queued; break;
        case EditorTextureState::Loading: ++s.loading; break;
        case EditorTextureState::Ready: ++s.ready; s.readyBytes += record.decodedBytes; break;
        case EditorTextureState::Resident: ++s.resident; break;
        case EditorTextureState::Missing: ++s.missing; break;
        case EditorTextureState::Ambiguous:
        case EditorTextureState::InvalidReference: ++s.invalid; break;
        case EditorTextureState::Unsupported: ++s.unsupported; break;
        case EditorTextureState::Malformed: ++s.malformed; break;
        case EditorTextureState::Unavailable: ++s.unavailable; break;
        }
    }
    s.peakReadyBytes = (std::max)(s.peakReadyBytes, s.readyBytes);
}

void EditorTextureWorkingSet::StopThread()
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

void EditorTextureWorkingSet::Run()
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
        Result result = Load(job);
        std::lock_guard<std::mutex> lock(mutex_);
        --running_;
        if (!stopping_ && result.generation == workerGeneration_)
            results_.push_back(std::move(result));
    }
}

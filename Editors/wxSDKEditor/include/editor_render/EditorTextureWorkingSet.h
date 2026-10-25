#ifndef XR_WX_SDK_EDITOR_EDITOR_TEXTURE_WORKING_SET_H
#define XR_WX_SDK_EDITOR_EDITOR_TEXTURE_WORKING_SET_H

#include "editor_assets/EditorDdsTexture.h"
#include "editor_assets/EditorHistoricalTexture.h"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <limits>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

class EditorGameDataRoot;

enum class EditorTextureState : std::uint8_t
{
    Queued,            // requested, waiting for the loader
    Loading,           // on the loader thread
    Ready,             // decoded texels held in CPU memory, not uploaded yet
    Resident,          // uploaded by the renderer; CPU texels released
    Missing,           // no file matches the reference
    Ambiguous,         // several files differ only by letter case
    InvalidReference,  // unsafe or malformed reference
    Unsupported,       // valid DDS in a layout the preview does not decode
    Malformed,         // truncated or inconsistent file
    Unavailable        // no game-data root configured
};

bool IsEditorTextureFailure(EditorTextureState state);
const char* ToString(EditorTextureState state);

struct EditorTextureRecord
{
    std::string id;
    EditorTextureState state = EditorTextureState::Queued;
    std::filesystem::path relativePath;  // inside the texture root
    // A "<id>.seq" texture: the frame (relativePath) shown at time 0.
    EditorTextureSequenceFrame sequence;
    EditorDdsTexture texture;            // texels present only while Ready
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::size_t mipLevels = 0;
    std::string sourceFormat;
    std::size_t decodedBytes = 0;
    std::uint32_t sourceMipLevels = 0;
    bool generatedMips = false;
    bool decompressedFromBlocks = false;
    std::string mipNote;  // why a single-level texture kept one level
    std::string reason;
    double loadMilliseconds = 0.0;
    // Priority: selected first, then lower rank (draw order of the visible
    // batches), then request order.
    bool selected = false;
    std::uint32_t rank = (std::numeric_limits<std::uint32_t>::max)();
    std::uint64_t order = 0;
};

struct EditorTextureWorkingSetLimits
{
    std::size_t maximumInFlight = 2;
    // Decoded texels waiting for upload; loading pauses above this.
    std::size_t maximumReadyBytes = 192ull * 1024ull * 1024ull;
    EditorDdsLimits dds;
    // Single-level textures get a generated chain on the loader thread.
    EditorMipGenerationLimits mips;
};

struct EditorTextureWorkingSetStatistics
{
    std::size_t generation = 0;
    std::size_t records = 0;
    std::size_t queued = 0;
    std::size_t loading = 0;
    std::size_t ready = 0;
    std::size_t resident = 0;
    std::size_t missing = 0;
    std::size_t unsupported = 0;
    std::size_t malformed = 0;
    std::size_t invalid = 0;
    std::size_t unavailable = 0;
    std::size_t readyBytes = 0;
    std::size_t peakReadyBytes = 0;
    std::size_t loads = 0;
    double loadMilliseconds = 0.0;
    double maximumLoadMilliseconds = 0.0;
    std::size_t staleResults = 0;
};

// CPU side of the texture preview: resolves texture IDs through the
// game-data root's catalog, reads and decodes DDS files on one background
// thread, and holds decoded texels until the renderer uploads them.  Records
// and statistics are owned by the UI thread; the loader only receives copies
// of the paths it reads and never touches the map.  Source files are opened
// read-only and never modified.
class EditorTextureWorkingSet
{
public:
    explicit EditorTextureWorkingSet(EditorTextureWorkingSetLimits limits = {});
    ~EditorTextureWorkingSet();
    EditorTextureWorkingSet(const EditorTextureWorkingSet&) = delete;
    EditorTextureWorkingSet& operator=(const EditorTextureWorkingSet&) = delete;

    void Bind(const EditorGameDataRoot* root);
    const EditorGameDataRoot* Root() const { return root_; }
    // New working set (level switch): cancels queued and running loads and
    // drops decoded texels that were not uploaded.  Resident records stay,
    // because their GPU copies are still valid.
    void Reset();
    // Forgets everything, including resident records (device loss).
    void Clear();

    // `textureId` is a normalized ID (EditorHistoricalMaterial::textureId).
    // Re-requesting a queued texture raises its priority; settled records
    // are left unchanged.
    void Request(const std::string& textureId, bool selected, std::uint32_t rank);
    // UI thread: stores finished loads and submits queued work.  Returns the
    // number of records that changed state.
    std::size_t Pump();
    // Loads every queued texture on the calling thread (tests, audits);
    // nothing is handed to the loader thread.
    void LoadQueuedNow();
    std::size_t InFlight() const;
    bool HasPendingWork() const;

    const EditorTextureRecord* Find(std::string_view textureId) const;
    // The renderer created the GPU copy; CPU texels are released.
    void MarkResident(std::string_view textureId);
    // The renderer released the GPU copy; the record is forgotten so the
    // next request loads it again.
    void MarkEvicted(std::string_view textureId);
    void MarkAllEvicted();

    std::size_t Generation() const { return generation_; }
    const EditorTextureWorkingSetStatistics& Statistics() const { return statistics_; }

private:
    struct Job
    {
        std::size_t generation = 0;
        std::string id;
        std::filesystem::path root;
        std::filesystem::path relativePath;
    };
    struct Result
    {
        std::size_t generation = 0;
        std::string id;
        EditorTextureState state = EditorTextureState::Malformed;
        EditorDdsTexture texture;
        std::string reason;
        std::string mipNote;
        double milliseconds = 0.0;
    };

    void SyncRoot();
    std::size_t Collect();
    void Store(Result result);
    void Recount();
    void StopThread();
    void Run();
    Result Load(const Job& job) const;
    bool NextQueued(std::string& id);

    EditorTextureWorkingSetLimits limits_;
    const EditorGameDataRoot* root_ = nullptr;
    std::size_t rootGeneration_ = 0;
    std::unordered_map<std::string, EditorTextureRecord> records_;
    std::vector<std::string> queue_;
    bool queueSorted_ = true;
    std::uint64_t nextOrder_ = 0;
    std::size_t generation_ = 1;
    EditorTextureWorkingSetStatistics statistics_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::vector<Result> results_;
    std::thread thread_;
    std::size_t workerGeneration_ = 1;
    std::size_t running_ = 0;
    bool stopping_ = false;
};

#endif

#include "editor_assets/EditorObjectLibraryIndexer.h"

#include "editor_app/EditorStartupTimeline.h"

#include <chrono>

EditorObjectLibraryIndexer::~EditorObjectLibraryIndexer()
{
    Cancel();
}

void EditorObjectLibraryIndexer::JoinWorker()
{
    if (worker_.joinable()) worker_.join();
}

bool EditorObjectLibraryIndexer::Request(const std::filesystem::path& root)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if ((snapshot_.state == EditorObjectLibraryIndexState::ValidatingRoot ||
             snapshot_.state == EditorObjectLibraryIndexState::IndexingLibrary) &&
            snapshot_.root == root)
            return false;
    }
    cancelRequested_.store(true);
    JoinWorker();
    cancelRequested_.store(false);
    std::size_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        generation = snapshot_.generation + 1;
        snapshot_ = {};
        snapshot_.generation = generation;
        snapshot_.state = EditorObjectLibraryIndexState::ValidatingRoot;
        snapshot_.root = root;
        completionPending_ = false;
    }
    worker_ = std::thread([this, root, generation]() {
        const auto start = std::chrono::steady_clock::now();
        EditorObjectLibrary library;
        EditorObjectLibraryLoadStatistics statistics;
        std::string reason;
        EditorObjectLibraryLoadControl control;
        control.cancelled = [this]() { return cancelRequested_.load(); };
        control.progress = [this, generation](std::size_t processed,
            std::size_t total) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (snapshot_.generation != generation) return;
            snapshot_.state = EditorObjectLibraryIndexState::IndexingLibrary;
            snapshot_.filesIndexed = processed;
            snapshot_.totalEstimate = total;
        };
        const bool success = EditorObjectLibraryLoader().Load(root, library,
            statistics, &reason, &control);
        const double elapsed = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        GetEditorStartupTimeline().RecordOnce(
            EditorStartupPhase::ObjectLibraryMetadataIndexing, elapsed);
        GetEditorStartupTimeline().RecordOnce(
            EditorStartupPhase::PerObjectMetadataParsing,
            statistics.metadataParseMilliseconds);
        std::lock_guard<std::mutex> lock(mutex_);
        if (snapshot_.generation != generation) return;
        snapshot_.filesIndexed = statistics.filesScanned;
        snapshot_.reason = reason;
        if (cancelRequested_.load())
            snapshot_.state = EditorObjectLibraryIndexState::Cancelled;
        else if (success)
            snapshot_.state = EditorObjectLibraryIndexState::Ready;
        else
            snapshot_.state = EditorObjectLibraryIndexState::Failed;
        completedLibrary_ = std::move(library);
        completedStatistics_ = std::move(statistics);
        completionPending_ = true;
    });
    return true;
}

void EditorObjectLibraryIndexer::Cancel()
{
    bool hadWork = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        hadWork = snapshot_.state != EditorObjectLibraryIndexState::Idle;
    }
    cancelRequested_.store(true);
    JoinWorker();
    std::lock_guard<std::mutex> lock(mutex_);
    if (hadWork)
        snapshot_.state = EditorObjectLibraryIndexState::Cancelled;
    completionPending_ = false;
}

EditorObjectLibraryIndexSnapshot EditorObjectLibraryIndexer::Snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return snapshot_;
}

bool EditorObjectLibraryIndexer::TakeCompleted(EditorObjectLibrary& library,
    EditorObjectLibraryLoadStatistics& statistics, std::string& reason,
    std::size_t& generation)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!completionPending_ ||
        (snapshot_.state != EditorObjectLibraryIndexState::Ready &&
         snapshot_.state != EditorObjectLibraryIndexState::Failed &&
         snapshot_.state != EditorObjectLibraryIndexState::Cancelled))
        return false;
    completionPending_ = false;
    library = std::move(completedLibrary_);
    statistics = std::move(completedStatistics_);
    reason = snapshot_.reason;
    generation = snapshot_.generation;
    return true;
}

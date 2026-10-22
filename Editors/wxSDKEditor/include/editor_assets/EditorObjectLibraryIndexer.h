#ifndef XR_WX_SDK_EDITOR_EDITOR_OBJECT_LIBRARY_INDEXER_H
#define XR_WX_SDK_EDITOR_EDITOR_OBJECT_LIBRARY_INDEXER_H

#include "editor_assets/EditorObjectLibraryLoader.h"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

enum class EditorObjectLibraryIndexState
{
    Idle,
    ValidatingRoot,
    IndexingLibrary,
    Ready,
    Failed,
    Cancelled
};

struct EditorObjectLibraryIndexSnapshot
{
    EditorObjectLibraryIndexState state = EditorObjectLibraryIndexState::Idle;
    std::size_t generation = 0;
    std::size_t filesIndexed = 0;
    std::size_t totalEstimate = 0;
    std::filesystem::path root;
    std::string reason;
};

class EditorObjectLibraryIndexer
{
public:
    EditorObjectLibraryIndexer() = default;
    ~EditorObjectLibraryIndexer();
    EditorObjectLibraryIndexer(const EditorObjectLibraryIndexer&) = delete;
    EditorObjectLibraryIndexer& operator=(const EditorObjectLibraryIndexer&) = delete;

    bool Request(const std::filesystem::path& root);
    void Cancel();
    EditorObjectLibraryIndexSnapshot Snapshot() const;
    bool TakeCompleted(EditorObjectLibrary& library,
        EditorObjectLibraryLoadStatistics& statistics, std::string& reason,
        std::size_t& generation);

private:
    void JoinWorker();

    mutable std::mutex mutex_;
    std::thread worker_;
    std::atomic<bool> cancelRequested_{false};
    EditorObjectLibraryIndexSnapshot snapshot_;
    EditorObjectLibrary completedLibrary_;
    EditorObjectLibraryLoadStatistics completedStatistics_;
    bool completionPending_ = false;
};

#endif

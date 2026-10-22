#ifndef XR_WX_SDK_EDITOR_EDITOR_ASSET_WORK_QUEUE_H
#define XR_WX_SDK_EDITOR_EDITOR_ASSET_WORK_QUEUE_H

#include <cstddef>
#include <string>
#include <vector>

struct EditorAssetWorkRequest
{
    std::string assetId;
    bool selected = false;
    bool visible = true;
    float distance = 0.0f;
};

struct EditorAssetWorkQueueStatistics
{
    std::size_t generation = 0;
    std::size_t queued = 0;
    std::size_t completed = 0;
    std::size_t discardedDuplicates = 0;
};

class EditorAssetWorkQueue
{
public:
    std::size_t Replace(std::vector<EditorAssetWorkRequest> requests);
    std::vector<std::string> Pop(std::size_t maximum,
        std::size_t expectedGeneration);
    void Cancel();
    const EditorAssetWorkQueueStatistics& Statistics() const
    { return statistics_; }
    bool Empty() const { return next_ >= requests_.size(); }

private:
    std::vector<EditorAssetWorkRequest> requests_;
    std::size_t next_ = 0;
    EditorAssetWorkQueueStatistics statistics_;
};

#endif

#include "editor_render/EditorAssetWorkQueue.h"

#include <algorithm>
#include <unordered_set>

std::size_t EditorAssetWorkQueue::Replace(
    std::vector<EditorAssetWorkRequest> requests)
{
    ++statistics_.generation;
    statistics_.completed = 0;
    statistics_.discardedDuplicates = 0;
    next_ = 0;
    std::unordered_set<std::string> seen;
    requests_.clear();
    requests_.reserve(requests.size());
    for (auto& request : requests)
    {
        if (request.assetId.empty() || !seen.emplace(request.assetId).second)
        {
            ++statistics_.discardedDuplicates;
            continue;
        }
        requests_.push_back(std::move(request));
    }
    std::stable_sort(requests_.begin(), requests_.end(),
        [](const auto& left, const auto& right) {
            if (left.selected != right.selected) return left.selected;
            if (left.visible != right.visible) return left.visible;
            if (left.distance != right.distance)
                return left.distance < right.distance;
            return left.assetId < right.assetId;
        });
    statistics_.queued = requests_.size();
    return statistics_.generation;
}

std::vector<std::string> EditorAssetWorkQueue::Pop(std::size_t maximum,
    std::size_t expectedGeneration)
{
    std::vector<std::string> result;
    if (expectedGeneration != statistics_.generation || maximum == 0)
        return result;
    const std::size_t end = (std::min)(requests_.size(), next_ + maximum);
    result.reserve(end - next_);
    while (next_ < end)
        result.push_back(requests_[next_++].assetId);
    statistics_.completed += result.size();
    return result;
}

void EditorAssetWorkQueue::Cancel()
{
    ++statistics_.generation;
    requests_.clear();
    next_ = 0;
    statistics_.queued = 0;
    statistics_.completed = 0;
}

#include "editor_render/EditorRenderGeometryCache.h"

#include "editor_render/EditorRenderAssetRegistry.h"

#include <algorithm>

void EditorRenderGeometryCache::Bind(const std::filesystem::path& libraryRoot,
    EditorRenderAssetRegistry* registry)
{
    Clear();
    root_ = libraryRoot;
    registry_ = registry;
}

void EditorRenderGeometryCache::Clear()
{
    if (registry_)
        for (const auto& item : entries_)
            registry_->UpdateReadiness(item.first, item.second.originalReadiness);
    entries_.clear();
    root_.clear();
    registry_ = nullptr;
    statistics_ = {};
}

void EditorRenderGeometryCache::Erase(std::string_view assetId)
{
    const auto found = entries_.find(std::string(assetId));
    if (found == entries_.end()) return;
    if (found->second.status == EditorStaticGeometryDecodeStatus::Decoded)
    {
        statistics_.bytes -= (std::min)(statistics_.bytes, found->second.geometry.MemoryBytes());
        if (statistics_.decoded) --statistics_.decoded;
    }
    if (registry_) registry_->UpdateReadiness(found->first, found->second.originalReadiness);
    entries_.erase(found);
}

bool EditorRenderGeometryCache::Admit(const std::string& assetId,
    std::string* reason, const EditorStaticAssetGeometry*& existing)
{
    ++statistics_.requests;
    existing = nullptr;
    if (const auto found = entries_.find(assetId); found != entries_.end())
    {
        ++statistics_.hits;
        if (reason) *reason = found->second.reason;
        if (found->second.status == EditorStaticGeometryDecodeStatus::Decoded)
            existing = &found->second.geometry;
        return false;
    }
    if (!IsBound())
    {
        if (reason) *reason = "Geometry cache is not bound to an Object Library.";
        return false;
    }
    if (entries_.size() >= limits_.maximumEntries)
    {
        if (reason) *reason = "Geometry cache entry limit reached.";
        return false;
    }
    return true;
}

const EditorStaticAssetGeometry* EditorRenderGeometryCache::Request(
    const EditorRenderObjectAsset& asset, std::string* reason)
{
    const EditorStaticAssetGeometry* existing = nullptr;
    if (!Admit(asset.assetId, reason, existing)) return existing;
    EditorStaticAssetGeometry geometry;
    std::string decodeReason;
    const EditorStaticGeometryDecodeStatus status =
        EditorStaticMeshDecoder(DecoderLimits()).Decode(
            root_, asset, geometry, &decodeReason);
    return Insert(asset, status, std::move(geometry), std::move(decodeReason), reason);
}

const EditorStaticAssetGeometry* EditorRenderGeometryCache::Store(
    const EditorRenderObjectAsset& asset, EditorStaticGeometryDecodeStatus status,
    EditorStaticAssetGeometry geometry, std::string decodeReason, std::string* reason)
{
    const EditorStaticAssetGeometry* existing = nullptr;
    if (!Admit(asset.assetId, reason, existing)) return existing;
    return Insert(asset, status, std::move(geometry), std::move(decodeReason), reason);
}

EditorStaticMeshDecoderLimits EditorRenderGeometryCache::DecoderLimits() const
{
    EditorStaticMeshDecoderLimits decoderLimits;
    decoderLimits.maximumDecodedBytes = limits_.maximumAssetBytes;
    return decoderLimits;
}

bool EditorRenderGeometryCache::Contains(std::string_view assetId) const
{
    return entries_.find(std::string(assetId)) != entries_.end();
}

const EditorStaticAssetGeometry* EditorRenderGeometryCache::Insert(
    const EditorRenderObjectAsset& asset, EditorStaticGeometryDecodeStatus status,
    EditorStaticAssetGeometry geometry, std::string decodeReason, std::string* reason)
{
    Entry entry;
    entry.originalReadiness = asset.readiness;
    entry.status = status;
    entry.geometry = std::move(geometry);
    entry.reason = std::move(decodeReason);
    if (entry.status == EditorStaticGeometryDecodeStatus::Decoded)
    {
        const std::size_t bytes = entry.geometry.MemoryBytes();
        if (bytes > limits_.maximumTotalBytes - statistics_.bytes)
        {
            entry.status = EditorStaticGeometryDecodeStatus::Unsupported;
            entry.geometry = {};
            entry.reason = "Geometry cache memory budget reached.";
        }
        else
        {
            statistics_.bytes += bytes;
            ++statistics_.decoded;
            registry_->UpdateReadiness(asset.assetId,
                EditorRenderAssetReadiness::StaticGeometryDecoded);
        }
    }
    if (entry.status == EditorStaticGeometryDecodeStatus::Unsupported)
    {
        ++statistics_.unsupported;
        registry_->UpdateReadiness(asset.assetId,
            EditorRenderAssetReadiness::Unsupported);
    }
    else if (entry.status == EditorStaticGeometryDecodeStatus::Malformed)
    {
        ++statistics_.malformed;
        registry_->UpdateReadiness(asset.assetId,
            EditorRenderAssetReadiness::Malformed);
    }
    const auto inserted = entries_.emplace(asset.assetId, std::move(entry));
    if (reason) *reason = inserted.first->second.reason;
    return inserted.first->second.status ==
        EditorStaticGeometryDecodeStatus::Decoded
        ? &inserted.first->second.geometry : nullptr;
}

const EditorStaticAssetGeometry* EditorRenderGeometryCache::Find(
    std::string_view assetId) const
{
    const auto found = entries_.find(std::string(assetId));
    return found != entries_.end() && found->second.status ==
        EditorStaticGeometryDecodeStatus::Decoded
        ? &found->second.geometry : nullptr;
}

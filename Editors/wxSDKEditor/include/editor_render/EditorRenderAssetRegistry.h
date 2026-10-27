#ifndef XR_WX_SDK_EDITOR_EDITOR_RENDER_ASSET_REGISTRY_H
#define XR_WX_SDK_EDITOR_EDITOR_RENDER_ASSET_REGISTRY_H

#include "editor_render/EditorRenderAsset.h"

#include <string_view>
#include <unordered_map>

struct EditorRenderAssetStatistics
{
    std::size_t assets = 0, boundsOnly = 0, metadataReady = 0;
    std::size_t decodeCandidates = 0, skeletalDeferred = 0;
    std::size_t decoded = 0;
    std::size_t unsupported = 0, malformed = 0;
    std::size_t meshes = 0, vertices = 0, triangles = 0;
};

class EditorRenderAssetRegistry
{
public:
    bool Build(const EditorObjectLibrary& library, std::string* reason = nullptr);
    void Clear();
    // Replaces the game-model assets (EditorRenderAssetSource::GameModel) with
    // one per visual name that names a supported model
    // <meshesRoot>\<name>.ogf; other names are skipped.  Object Library assets
    // are kept.  Returns how many game models are registered.  The
    // generation changes only when the set does.
    std::size_t SetGameModels(const std::filesystem::path& meshesRoot,
        const std::vector<std::string>& visualNames);
    // Replaces the compiled-level assets (EditorRenderAssetSource::
    // CompiledLevel) with one per part, ID EditorCompiledLevelAssetId(
    // sceneName, label); no parts removes them.  Other assets are kept; the
    // generation changes.
    void SetCompiledLevel(const std::string& sceneName,
        const std::vector<std::shared_ptr<const EditorCompiledLevelPart>>& parts);
    // The registered compiled-level parts, in part order.
    std::vector<const EditorRenderObjectAsset*> CompiledLevelParts() const;
    bool IsLoaded() const { return loaded_; }
    const EditorRenderObjectAsset* Find(std::string_view normalizedId) const;
    EditorRenderObjectAsset* Find(std::string_view normalizedId);
    bool UpdateReadiness(std::string_view normalizedId,
        EditorRenderAssetReadiness readiness);
    const std::vector<EditorRenderObjectAsset>& Assets() const { return assets_; }
    EditorRenderAssetStatistics Statistics() const;
    std::size_t Generation() const { return generation_; }
private:
    bool loaded_ = false;
    std::vector<EditorRenderObjectAsset> assets_;
    std::unordered_map<std::string, std::size_t> index_;
    std::size_t generation_ = 0;
};

#endif

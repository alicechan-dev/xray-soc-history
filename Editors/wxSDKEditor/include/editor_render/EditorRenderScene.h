#ifndef XR_WX_SDK_EDITOR_EDITOR_RENDER_SCENE_H
#define XR_WX_SDK_EDITOR_EDITOR_RENDER_SCENE_H

#include "editor_model/EditorTransform.h"
#include "editor_render/EditorRenderAsset.h"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

class EditorTreeModel;
class EditorRenderAssetRegistry;
class EditorHistoricalSceneDocument;

struct EditorRenderInstance
{
    std::string logicalPath;
    std::string assetId;
    EditorTransform transform;
    EditorRenderBounds objectBounds;
    EditorRenderAssetReadiness readiness = EditorRenderAssetReadiness::Unsupported;
    bool selected = false;
    bool visible = true;
    bool fallback = true;
};

class EditorRenderScene
{
public:
    const std::vector<EditorRenderInstance>& Instances() const { return instances_; }
    void Add(EditorRenderInstance instance)
    {
        // A repeated logical path resolves to its last instance.
        byLogicalPath_[instance.logicalPath] = instances_.size();
        instances_.push_back(std::move(instance));
    }
    // Built while the scene is assembled, so per-frame lookups (overlay
    // bounds) do not rebuild a map over every instance.
    const EditorRenderInstance* FindByLogicalPath(const std::string& path) const
    {
        const auto found = byLogicalPath_.find(path);
        return found == byLogicalPath_.end() ? nullptr : &instances_[found->second];
    }
private:
    std::vector<EditorRenderInstance> instances_;
    std::unordered_map<std::string, std::size_t> byLogicalPath_;
};

EditorRenderScene BuildEditorRenderScene(const EditorTreeModel& model,
    const EditorRenderAssetRegistry& registry,
    const std::string& selectedPath = {});
EditorRenderScene BuildHistoricalRenderScene(
    const EditorHistoricalSceneDocument& document,
    const EditorRenderAssetRegistry& registry,
    const std::string& selectedStableId = {});

// Distinct model-name candidates of the document's spawn points, for
// EditorRenderAssetRegistry::SetGameModels.
std::vector<std::string> CollectEditorSpawnVisualNames(const EditorHistoricalSceneDocument& document);

// View > Show Game-Invisible Geometry off: a copy of `scene` whose instances of eoHOM
// assets are not visible (not drawn, decoded or picked).  The game never
// draws them; the build-1935 editor always did.  `hidden` receives how many
// instances were hidden.
EditorRenderScene HideEditorHomOccluders(const EditorRenderScene& scene,
    const EditorRenderAssetRegistry& registry, std::size_t* hidden = nullptr);

// View > Show Compiled Game Level off: a copy of `scene` whose compiled-level
// instances (EditorRenderAssetSource::CompiledLevel) are not visible.
EditorRenderScene HideEditorCompiledLevel(const EditorRenderScene& scene,
    const EditorRenderAssetRegistry& registry);

#endif

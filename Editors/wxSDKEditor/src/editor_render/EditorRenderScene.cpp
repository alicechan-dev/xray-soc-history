#include "editor_render/EditorRenderScene.h"

#include "editor_assets/EditorHistoricalMaterial.h"
#include "editor_assets/EditorObjectLibrary.h"
#include "editor_model/EditorItemType.h"
#include "editor_model/EditorTreeModel.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_scene/EditorHistoricalSceneDocument.h"

#include <algorithm>

namespace
{
void AddNode(const EditorTreeNode& node, const EditorRenderAssetRegistry& registry,
    const std::string& selectedPath, EditorRenderScene& scene)
{
    if (node.Kind()!=EditorItemKind::Root && node.Kind()!=EditorItemKind::Folder) {
        EditorRenderInstance instance; instance.logicalPath=node.Path();
        instance.transform=node.Transform();instance.selected=node.Path()==selectedPath;
        if(node.HistoricalOrigin()&&!node.HistoricalOrigin()->referenceName.empty()){
            std::string id;if(NormalizeHistoricalObjectReference(node.HistoricalOrigin()->referenceName,id)){
                instance.assetId=id;if(const auto* asset=registry.Find(id)){instance.objectBounds=asset->bounds;
                    instance.readiness=asset->readiness;instance.fallback=!asset->bounds.valid;}}}
        scene.Add(std::move(instance));
    }
    for(const auto& child:node.ChildrenView())AddNode(*child,registry,selectedPath,scene);
}
}

EditorRenderScene BuildEditorRenderScene(const EditorTreeModel& model,
    const EditorRenderAssetRegistry& registry,const std::string& selectedPath)
{
    EditorRenderScene scene;if(model.Root())AddNode(*model.Root(),registry,selectedPath,scene);return scene;
}

EditorRenderScene BuildHistoricalRenderScene(
    const EditorHistoricalSceneDocument& document,
    const EditorRenderAssetRegistry& registry,
    const std::string& selectedStableId)
{
    EditorRenderScene scene;
    for (const EditorHistoricalSceneObjectData& object : document.Objects())
    {
        if (!object.transformConfirmed)
            continue;
        EditorRenderInstance instance;
        instance.logicalPath = object.stableRecordId;
        instance.transform = object.transform;
        instance.selected = object.stableRecordId == selectedStableId;
        if (object.bodyDecode.hasSceneObject &&
            !object.bodyDecode.sceneObject.referenceName.empty())
        {
            std::string id;
            if (NormalizeHistoricalObjectReference(
                object.bodyDecode.sceneObject.referenceName, id))
            {
                instance.assetId = id;
                if (const EditorRenderObjectAsset* asset = registry.Find(id))
                {
                    instance.objectBounds = asset->bounds;
                    instance.readiness = asset->readiness;
                    instance.fallback = !asset->bounds.valid;
                }
            }
        }
        else if (object.bodyDecode.hasSpawnPoint && object.bodyDecode.spawnPoint.hasVisualCandidate)
        {
            // CSpawnPoint::CLE_Visual draws the entity's game model at the
            // spawn transform; only registered models (EditorRenderAsset-
            // Registry::SetGameModels) count.
            const std::string id =
                EditorGameModelAssetId(object.bodyDecode.spawnPoint.visualCandidate);
            if (const EditorRenderObjectAsset* asset = registry.Find(id))
            {
                instance.assetId = id;
                instance.objectBounds = asset->bounds;
                instance.readiness = asset->readiness;
                instance.fallback = !asset->bounds.valid;
            }
        }
        scene.Add(std::move(instance));
    }
    // The compiled game level's geometry that no source object covers:
    // read-only parts, already in world space.
    for (const EditorRenderObjectAsset* compiled : registry.CompiledLevelParts())
    {
        EditorRenderInstance instance;
        instance.logicalPath = compiled->assetId;
        instance.assetId = compiled->assetId;
        instance.objectBounds = compiled->bounds;
        instance.readiness = compiled->readiness;
        instance.fallback = !compiled->bounds.valid;
        instance.selected = compiled->assetId == selectedStableId;
        scene.Add(std::move(instance));
    }
    return scene;
}

EditorRenderScene HideEditorHomOccluders(const EditorRenderScene& scene,
    const EditorRenderAssetRegistry& registry, std::size_t* hidden)
{
    EditorRenderScene result;
    std::size_t count = 0;
    for (EditorRenderInstance instance : scene.Instances())
    {
        const EditorRenderObjectAsset* asset =
            instance.assetId.empty() ? nullptr : registry.Find(instance.assetId);
        if (instance.visible && asset && (asset->objectFlags & EditorObjectHomFlag))
        {
            instance.visible = false;
            ++count;
        }
        result.Add(std::move(instance));
    }
    if (hidden) *hidden = count;
    return result;
}

EditorRenderScene HideEditorCompiledLevel(const EditorRenderScene& scene,
    const EditorRenderAssetRegistry& registry)
{
    EditorRenderScene result;
    for (EditorRenderInstance instance : scene.Instances())
    {
        const EditorRenderObjectAsset* asset =
            instance.assetId.empty() ? nullptr : registry.Find(instance.assetId);
        if (asset && asset->source == EditorRenderAssetSource::CompiledLevel) instance.visible = false;
        result.Add(std::move(instance));
    }
    return result;
}

std::vector<std::string> CollectEditorSpawnVisualNames(const EditorHistoricalSceneDocument& document)
{
    std::vector<std::string> names;
    for (const EditorHistoricalSceneObjectData& object : document.Objects())
        if (object.transformConfirmed && object.bodyDecode.hasSpawnPoint &&
            object.bodyDecode.spawnPoint.hasVisualCandidate)
            names.push_back(object.bodyDecode.spawnPoint.visualCandidate);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

#include "editor_render/EditorRenderAssetRegistry.h"

#include "editor_assets/EditorCompiledLevel.h"
#include "editor_assets/EditorOgfModel.h"

#include <algorithm>
#include <fstream>
#include <limits>
#include <set>

bool EditorRenderAssetRegistry::Build(const EditorObjectLibrary& library,
    std::string* reason)
{
    if (!library.IsLoaded()) { if (reason) *reason = "Object Library is not loaded."; return false; }
    EditorRenderAssetRegistry candidate; candidate.loaded_ = true;
    candidate.generation_ = generation_ + 1;
    for (const auto& entry : library.Entries()) {
        EditorRenderObjectAsset asset;
        asset.assetId = entry.referenceId; asset.objectKind = entry.kind;
        asset.objectFlags = entry.flags;
        asset.bounds = entry.bounds; asset.meshCount = entry.meshCount;
        asset.surfaceCount = entry.surfaceCount; asset.sourceRelativeFile = entry.sourceRelativeFile;
        asset.meshes = entry.meshes; asset.diagnostics = entry.diagnostics;
        bool allSupported = !asset.meshes.empty();
        bool allValidated = !asset.meshes.empty();
        for (const auto& mesh : asset.meshes) {
            if (asset.totalVertices > std::numeric_limits<std::size_t>::max() - mesh.vertexCount ||
                asset.totalTriangles > std::numeric_limits<std::size_t>::max() - mesh.triangleCount) {
                if (reason) *reason = "Render asset count overflow."; return false;
            }
            asset.totalVertices += mesh.vertexCount; asset.totalTriangles += mesh.triangleCount;
            allSupported &= mesh.supported; allValidated &= mesh.countsValidated;
        }
        if (entry.parseStatus == EditorObjectParseStatus::Malformed)
            asset.readiness = EditorRenderAssetReadiness::Malformed;
        else if (entry.kind == EditorObjectKind::Skeletal)
            asset.readiness = EditorRenderAssetReadiness::SkeletalDeferred;
        else if (!asset.bounds.valid)
            asset.readiness = EditorRenderAssetReadiness::Unsupported;
        else if (allSupported && allValidated)
            asset.readiness = EditorRenderAssetReadiness::StaticGeometryDecodeCandidate;
        else if (!asset.meshes.empty())
            asset.readiness = EditorRenderAssetReadiness::StaticGeometryMetadataReady;
        else asset.readiness = EditorRenderAssetReadiness::BoundsOnly;
        if (candidate.index_.count(asset.assetId)) continue;
        candidate.index_[asset.assetId] = candidate.assets_.size();
        candidate.assets_.push_back(std::move(asset));
    }
    *this = std::move(candidate); return true;
}

void EditorRenderAssetRegistry::Clear()
{ loaded_ = false; assets_.clear(); index_.clear(); ++generation_; }
const EditorRenderObjectAsset* EditorRenderAssetRegistry::Find(std::string_view id) const
{ auto it=index_.find(std::string(id)); return it==index_.end()?nullptr:&assets_[it->second]; }
EditorRenderObjectAsset* EditorRenderAssetRegistry::Find(std::string_view id)
{ auto it=index_.find(std::string(id)); return it==index_.end()?nullptr:&assets_[it->second]; }
bool EditorRenderAssetRegistry::UpdateReadiness(std::string_view id,
    EditorRenderAssetReadiness readiness)
{ if(auto* asset=Find(id)){asset->readiness=readiness;return true;}return false; }
EditorRenderAssetStatistics EditorRenderAssetRegistry::Statistics() const
{
    EditorRenderAssetStatistics s; s.assets=assets_.size();
    for(const auto& a:assets_){s.meshes+=a.meshCount;s.vertices+=a.totalVertices;s.triangles+=a.totalTriangles;
        switch(a.readiness){case EditorRenderAssetReadiness::BoundsOnly:++s.boundsOnly;break;
        case EditorRenderAssetReadiness::StaticGeometryMetadataReady:++s.metadataReady;break;
        case EditorRenderAssetReadiness::StaticGeometryDecodeCandidate:++s.decodeCandidates;break;
        case EditorRenderAssetReadiness::StaticGeometryDecoded:++s.decoded;break;
        case EditorRenderAssetReadiness::SkeletalDeferred:++s.skeletalDeferred;break;
        case EditorRenderAssetReadiness::Malformed:++s.malformed;break;default:++s.unsupported;break;}}
    return s;
}

std::size_t EditorRenderAssetRegistry::SetGameModels(const std::filesystem::path& meshesRoot,
    const std::vector<std::string>& visualNames)
{
    std::vector<EditorRenderObjectAsset> models;
    std::error_code error;
    const std::filesystem::path root = meshesRoot.empty() ? std::filesystem::path() :
        std::filesystem::weakly_canonical(meshesRoot, error);
    if (!root.empty() && !error && std::filesystem::is_directory(root, error))
    {
        std::set<std::string> seen;
        for (const std::string& name : visualNames)
        {
            const std::string id = EditorGameModelAssetId(name);
            if (name.empty() || !seen.insert(id).second) continue;
            // A relative name under the meshes folder; never a path out of it.
            const std::filesystem::path relative = std::filesystem::path(name + ".ogf");
            if (relative.is_absolute() || relative.has_root_name() ||
                name.find("..") != std::string::npos) continue;
            const std::filesystem::path file =
                std::filesystem::weakly_canonical(root / relative, error);
            const std::filesystem::path inside = file.lexically_relative(root);
            if (error || inside.empty() || *inside.begin() == ".." ||
                !std::filesystem::is_regular_file(file, error)) continue;
            const auto size = std::filesystem::file_size(file, error);
            if (error || size > 32u * 1024u * 1024u) continue;
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
            std::ifstream stream(file, std::ios::binary);
            if (!stream.read(reinterpret_cast<char*>(bytes.data()),
                    static_cast<std::streamsize>(bytes.size()))) continue;
            EditorOgfSummary summary;
            if (!ReadEditorOgfSummary(bytes.data(), bytes.size(), summary) || !summary.bounds.valid)
                continue;
            EditorRenderObjectAsset asset;
            asset.assetId = id;
            asset.objectKind = EditorObjectKind::Static;  // drawn at its bind pose
            asset.source = EditorRenderAssetSource::GameModel;
            asset.sourceRoot = root;
            asset.sourceRelativeFile = relative.generic_string();
            asset.readiness = EditorRenderAssetReadiness::StaticGeometryDecodeCandidate;
            asset.bounds = summary.bounds;
            asset.meshCount = asset.surfaceCount = summary.children;
            asset.totalVertices = summary.vertices;
            asset.totalTriangles = summary.triangles;
            models.push_back(std::move(asset));
        }
    }
    std::vector<std::string> before, after;
    for (const auto& asset : assets_)
        if (asset.source == EditorRenderAssetSource::GameModel)
            before.push_back(asset.assetId + "|" + asset.sourceRoot.string());
    for (const auto& asset : models) after.push_back(asset.assetId + "|" + asset.sourceRoot.string());
    std::sort(before.begin(), before.end());
    std::sort(after.begin(), after.end());
    if (before == after) return models.size();
    assets_.erase(std::remove_if(assets_.begin(), assets_.end(), [](const EditorRenderObjectAsset& a)
        { return a.source == EditorRenderAssetSource::GameModel; }), assets_.end());
    // "ogf:" IDs never collide with Object Library IDs.
    for (auto& asset : models) assets_.push_back(std::move(asset));
    index_.clear();
    for (std::size_t i = 0; i < assets_.size(); ++i) index_[assets_[i].assetId] = i;
    ++generation_;
    return after.size();
}

void EditorRenderAssetRegistry::SetCompiledLevel(const std::string& sceneName,
    const std::vector<std::shared_ptr<const EditorCompiledLevelPart>>& parts)
{
    assets_.erase(std::remove_if(assets_.begin(), assets_.end(), [](const EditorRenderObjectAsset& a)
        { return a.source == EditorRenderAssetSource::CompiledLevel; }), assets_.end());
    for (const auto& part : parts)
    {
        if (!part || part->geometry.meshes.empty()) continue;
        EditorRenderObjectAsset asset;
        asset.assetId = EditorCompiledLevelAssetId(sceneName, part->label);
        asset.objectKind = EditorObjectKind::Static;
        asset.source = EditorRenderAssetSource::CompiledLevel;
        asset.readiness = EditorRenderAssetReadiness::StaticGeometryDecodeCandidate;
        asset.bounds = part->bounds;
        asset.meshCount = part->geometry.meshes.size();
        asset.surfaceCount = part->geometry.surfaces.size();
        asset.totalVertices = part->geometry.totalVertices;
        asset.totalTriangles = part->geometry.totalTriangles;
        asset.sourceRelativeFile = part->geometry.sourceRelativeFile;
        asset.compiledPart = part;
        assets_.push_back(std::move(asset));
    }
    index_.clear();
    for (std::size_t i = 0; i < assets_.size(); ++i) index_[assets_[i].assetId] = i;
    ++generation_;
}

std::vector<const EditorRenderObjectAsset*> EditorRenderAssetRegistry::CompiledLevelParts() const
{
    std::vector<const EditorRenderObjectAsset*> parts;
    for (const auto& asset : assets_)
        if (asset.source == EditorRenderAssetSource::CompiledLevel) parts.push_back(&asset);
    return parts;
}

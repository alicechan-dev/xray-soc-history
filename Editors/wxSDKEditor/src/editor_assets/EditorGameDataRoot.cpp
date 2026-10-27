#include "editor_assets/EditorGameDataRoot.h"

#include <algorithm>
#include <cwctype>
#include <system_error>

namespace
{
bool IsDirectory(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::is_directory(path, error) && !error;
}

bool IsFile(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error;
}

bool NamedTextures(const std::filesystem::path& path)
{
    std::wstring name = path.filename().wstring();
    std::transform(name.begin(), name.end(), name.begin(), ::towlower);
    return name == L"textures";
}
}

std::string EditorGameDataRootReport::Summary() const
{
    if (!configured) return "Game-data root is not configured.";
    if (!texturesIndexed) return "Textures unavailable: " + textureReason;
    std::string text = std::to_string(textures.textures) + " textures indexed";
    if (textures.sequences) text += ", " + std::to_string(textures.sequences) + " texture sequences";
    if (textures.videos) text += ", " + std::to_string(textures.videos) + " videos (not previewed)";
    if (textures.collisions) text += ", " + std::to_string(textures.collisions) + " case collisions";
    if (textures.skippedLinks) text += ", " + std::to_string(textures.skippedLinks) + " links skipped";
    text += shadersLoaded ? "; shaders.xr: " + std::to_string(blenders) + " blenders" :
        "; shaders.xr unavailable (" + shaderReason + ")";
    if (compilerShadersLoaded)
        text += "; shaders_xrlc.xr: " + std::to_string(compilerShaders) + " compiler shaders";
    if (descriptionsLoaded)
        text += "; textures.ltx: " + std::to_string(associations) + " associations, " +
            std::to_string(specifications) + " specifications (metadata)";
    return text;
}

bool ResolveEditorGameDataRootSelection(const std::filesystem::path& selected,
    std::filesystem::path& gameDataRoot, std::filesystem::path& textureRoot,
    std::string* reason)
{
    gameDataRoot.clear();
    textureRoot.clear();
    if (selected.empty() || !IsDirectory(selected))
    {
        if (reason) *reason = "Selected folder does not exist.";
        return false;
    }
    if (IsDirectory(selected / "textures"))
    {
        gameDataRoot = selected;
        textureRoot = selected / "textures";
    }
    else if (NamedTextures(selected))
    {
        gameDataRoot = selected.parent_path();
        textureRoot = selected;
    }
    else
    {
        if (reason) *reason = "Folder is neither a game-data root with a textures folder nor a textures folder.";
        return false;
    }
    if (reason) reason->clear();
    return true;
}

std::vector<std::filesystem::path> FindEditorGameDataRootCandidates(
    const std::filesystem::path& objectLibraryRoot)
{
    std::vector<std::filesystem::path> complete, texturesOnly;
    if (objectLibraryRoot.empty()) return {};
    const auto parent = objectLibraryRoot.lexically_normal().parent_path();
    for (const char* name : {"gamedata", "gamedata_unpacked"})
    {
        const auto candidate = parent / name;
        if (!IsDirectory(candidate / "textures")) continue;
        (IsFile(candidate / "shaders.xr") ? complete : texturesOnly).push_back(candidate);
    }
    complete.insert(complete.end(), texturesOnly.begin(), texturesOnly.end());
    return complete;
}

const EditorGameDataRootReport& EditorGameDataRoot::Configure(
    const std::filesystem::path& selected)
{
    Clear();
    report_.selected = selected;
    report_.configured = !selected.empty();
    if (!report_.configured) return report_;
    if (!ResolveEditorGameDataRootSelection(selected, report_.gameDataRoot,
            report_.textureRoot, &report_.textureReason))
        return report_;
    report_.texturesIndexed = textures_.Build(report_.textureRoot, &report_.textureReason);
    report_.textures = textures_.Statistics();
    report_.shaderLibrary = report_.gameDataRoot / "shaders.xr";
    if (!IsFile(report_.shaderLibrary))
        report_.shaderReason = "shaders.xr is absent";
    else
        report_.shadersLoaded = shaders_.Load(report_.shaderLibrary, &report_.shaderReason);
    report_.blenders = shaders_.Count();
    // Optional; without it every surface counts as rendered by the game.
    const std::filesystem::path compilerLibrary = report_.gameDataRoot / "shaders_xrlc.xr";
    if (!IsFile(compilerLibrary))
        report_.compilerShaderReason = "shaders_xrlc.xr is absent";
    else
        report_.compilerShadersLoaded = compilerShaders_.Load(compilerLibrary,
            &report_.compilerShaderReason);
    report_.compilerShaders = compilerShaders_.Count();
    // Optional; its absence changes nothing in the preview.
    if (report_.texturesIndexed && IsFile(report_.textureRoot / "textures.ltx"))
        report_.descriptionsLoaded = descriptions_.Load(report_.textureRoot / "textures.ltx");
    report_.associations = descriptions_.AssociationCount();
    report_.specifications = descriptions_.SpecificationCount();
    ++generation_;
    return report_;
}

void EditorGameDataRoot::Clear()
{
    report_ = {};
    textures_.Clear();
    shaders_.Clear();
    compilerShaders_.Clear();
    descriptions_.Clear();
    ++generation_;
}

bool EditorGameDataRoot::IsGameInvisible(const EditorHistoricalSurface& surface) const
{
    const EditorCompilerShader* shader = compilerShaders_.Find(surface.compilerShader);
    return shader && !(shader->flags & EditorCompilerShaderRendering);
}

EditorHistoricalMaterial EditorGameDataRoot::ResolveMaterial(
    const EditorHistoricalSurface& surface) const
{
    EditorHistoricalMaterial material =
        ResolveEditorHistoricalMaterial(surface, shaders_.IsLoaded() ? &shaders_ : nullptr);
    if (const EditorCompilerShader* compiler = compilerShaders_.Find(surface.compilerShader))
    {
        material.compilerShaderKnown = true;
        material.compilerShaderFlags = compiler->flags;
        material.gameInvisible = !(compiler->flags & EditorCompilerShaderRendering);
    }
    if (!textures_.IsBuilt() || material.fidelity == EditorMaterialFidelity::Unsupported)
        return material;
    // A texture sequence is drawn at its frame of time 0, not animated.
    const auto note = [&](const std::string& id, const char* stage)
    {
        if (id.empty()) return;
        const EditorTextureResolution resolved = textures_.Resolve(id);
        if (!resolved.sequence.present) return;
        if (material.fidelity == EditorMaterialFidelity::Exact)
            material.fidelity = EditorMaterialFidelity::Approximate;
        if (!material.fidelityNote.empty()) material.fidelityNote += " ";
        material.fidelityNote += std::string(stage) + " is the animated sequence " + id +
            ".seq, shown at its first frame (" +
            DescribeEditorTextureSequenceFrame(resolved.sequence) + ").";
    };
    if (!material.whiteBase) note(material.textureId, "Base texture");
    note(material.detailTextureId, "Detail map");
    return material;
}

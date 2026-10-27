#ifndef XR_WX_SDK_EDITOR_EDITOR_GAME_DATA_ROOT_H
#define XR_WX_SDK_EDITOR_EDITOR_GAME_DATA_ROOT_H

#include "editor_assets/EditorHistoricalMaterial.h"
#include "editor_assets/EditorHistoricalTexture.h"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

// Validation result of the configured game-data root ($game_data$ in
// build-1935 fsgame.ltx): the folder that holds "textures\" ($game_textures$)
// and "shaders.xr" (CResourceManager::OnDeviceCreate).  Paths here are local
// session state; they are never written into documents or snapshots.
struct EditorGameDataRootReport
{
    std::filesystem::path selected;
    std::filesystem::path gameDataRoot;
    std::filesystem::path textureRoot;
    std::filesystem::path shaderLibrary;
    bool configured = false;      // a root was supplied
    bool texturesIndexed = false;
    bool shadersLoaded = false;
    EditorTextureCatalogStatistics textures;
    std::size_t blenders = 0;
    std::string textureReason;
    std::string shaderReason;
    // shaders_xrlc.xr beside shaders.xr (optional): which surfaces the game draws.
    bool compilerShadersLoaded = false;
    std::size_t compilerShaders = 0;
    std::string compilerShaderReason;
    bool descriptionsLoaded = false;  // textures.ltx (metadata only)
    std::size_t associations = 0;
    std::size_t specifications = 0;

    bool Usable() const { return texturesIndexed; }
    std::string Summary() const;
};

// Maps a user selection to the game-data root and its texture folder: either
// a folder containing "textures" or the "textures" folder itself.
bool ResolveEditorGameDataRootSelection(const std::filesystem::path& selected,
    std::filesystem::path& gameDataRoot, std::filesystem::path& textureRoot,
    std::string* reason = nullptr);

// Fixed candidates beside an Object Library root ("<parent>\gamedata" and
// "<parent>\gamedata_unpacked"), best first: folders with both textures and
// shaders.xr precede folders with textures only.  Nothing else is scanned.
std::vector<std::filesystem::path> FindEditorGameDataRootCandidates(
    const std::filesystem::path& objectLibraryRoot);

class EditorGameDataRoot
{
public:
    // Indexes "<root>\textures" (metadata only) and parses "<root>\shaders.xr".
    // A missing or unreadable shaders.xr leaves textures usable; materials
    // then report NoShaderLibrary and render opaque.
    const EditorGameDataRootReport& Configure(const std::filesystem::path& selected);
    void Clear();

    bool IsUsable() const { return report_.Usable(); }
    const EditorGameDataRootReport& Report() const { return report_; }
    const EditorHistoricalTextureCatalog& Textures() const { return textures_; }
    const EditorHistoricalShaderLibrary& Shaders() const { return shaders_; }
    const EditorHistoricalCompilerShaderLibrary& CompilerShaders() const { return compilerShaders_; }
    const EditorTextureDescriptions& Descriptions() const { return descriptions_; }
    // The surface's xrLC shader has no flRendering (collision or shadow only).
    bool IsGameInvisible(const EditorHistoricalSurface& surface) const;
    // Changes whenever the configuration changes; caches keyed on materials
    // or textures compare it to invalidate.
    std::size_t Generation() const { return generation_; }

    EditorHistoricalMaterial ResolveMaterial(const EditorHistoricalSurface& surface) const;

private:
    EditorGameDataRootReport report_;
    EditorHistoricalTextureCatalog textures_;
    EditorHistoricalShaderLibrary shaders_;
    EditorHistoricalCompilerShaderLibrary compilerShaders_;
    EditorTextureDescriptions descriptions_;
    std::size_t generation_ = 0;
};

#endif

#ifndef XR_WX_SDK_EDITOR_EDITOR_COMPILED_LEVEL_BUILDER_H
#define XR_WX_SDK_EDITOR_EDITOR_COMPILED_LEVEL_BUILDER_H

#include "editor_assets/EditorCompiledLevel.h"
#include "editor_assets/EditorStaticMeshDecoder.h"
#include "editor_model/EditorPropertySet.h"
#include "editor_model/EditorTransform.h"
#include "editor_render/EditorRenderAsset.h"

#include <atomic>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// What View > Show Compiled Game Level draws for an open historical scene:
// the compiled level's triangles that the scene's own objects do not cover.
// A job carries copies of everything it reads, so the scene may change while
// it runs; a newer request cancels an older one.
struct EditorCompiledLevelJob
{
    std::filesystem::path levelFile;    // gamedata\levels\<name>\level
    std::filesystem::path libraryRoot;  // Object Library objects folder
    std::filesystem::path compilerShaders;  // shaders_xrlc.xr: surfaces the game never draws
    std::string sceneName;              // parts are EditorCompiledLevelAssetId(sceneName, label)
    std::vector<EditorRenderObjectAsset> assets;  // Object Library assets the scene places
    struct Placement
    {
        std::size_t asset = 0;          // index into assets
        EditorTransform transform;
    };
    std::vector<Placement> placements;
    EditorStaticMeshDecoderLimits decoderLimits;
};

struct EditorCompiledLevelResult
{
    std::size_t generation = 0;
    bool succeeded = false;
    std::string reason;
    std::string sceneName;
    std::vector<std::shared_ptr<const EditorCompiledLevelPart>> parts;  // the remainder
    std::size_t shaders = 0, leafVisuals = 0;
    std::size_t coverAssets = 0, coverFailures = 0, placements = 0;
    std::string firstCoverFailure;  // the first scene asset that did not decode
    EditorCompiledLevelRemainderStatistics statistics;
    double milliseconds = 0.0;
};

class EditorCompiledLevelBuilder
{
public:
    EditorCompiledLevelBuilder() = default;
    ~EditorCompiledLevelBuilder();
    EditorCompiledLevelBuilder(const EditorCompiledLevelBuilder&) = delete;
    EditorCompiledLevelBuilder& operator=(const EditorCompiledLevelBuilder&) = delete;

    // Starts `job` on a worker thread; returns its generation.
    std::size_t Request(EditorCompiledLevelJob job);
    void Cancel();
    bool Busy() const;
    std::size_t Generation() const;
    // The finished job, once; results of cancelled jobs are never returned.
    bool TakeCompleted(EditorCompiledLevelResult& result);

    // The job itself, on the calling thread.
    static EditorCompiledLevelResult Build(const EditorCompiledLevelJob& job,
        const std::function<bool()>& cancelled = {});

private:
    void JoinWorker();
    mutable std::mutex mutex_;
    std::thread worker_;
    std::atomic<bool> cancelRequested_{false};
    std::atomic<bool> busy_{false};
    std::size_t generation_ = 0;
    EditorCompiledLevelResult completed_;
    bool completionPending_ = false;
};

// Read-only properties of a compiled-level part (Properties and Scene
// Inspector): what it is, its origin in the compiled file (fsL_VISUALS and
// fsL_SECTORS chunk numbers), its size and bounds, and the clicked surface
// when `meshIndex` names one of its meshes.
EditorPropertySet BuildEditorCompiledLevelPartProperties(const EditorCompiledLevelPart& part,
    const std::string& assetId, const std::filesystem::path& levelFile,
    std::size_t meshIndex = static_cast<std::size_t>(-1));

// "3, 7-12, 40" for ascending numbers, at most `limit` entries.
std::string FormatEditorCompiledLevelChunks(const std::vector<std::uint32_t>& numbers,
    std::size_t limit = 24);

#endif

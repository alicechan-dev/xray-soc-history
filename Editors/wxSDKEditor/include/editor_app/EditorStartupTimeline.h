#ifndef XR_WX_SDK_EDITOR_EDITOR_STARTUP_TIMELINE_H
#define XR_WX_SDK_EDITOR_EDITOR_STARTUP_TIMELINE_H

#include <array>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <string>
#include <vector>

enum class EditorStartupPhase
{
    WxApplicationInitialization,
    MainFrameConstruction,
    AuiPaneCreation,
    D3D11DeviceCreation,
    ShaderCreationCompilation,
    WxConfigRestore,
    SdkRootValidation,
    ObjectLibraryRootDiscovery,
    ObjectLibraryMetadataIndexing,
    PerObjectMetadataParsing,
    ActiveSceneWorkingSet,
    GeometryDecoding,
    NormalGeneration,
    GpuBufferUpload,
    ShadowResourceCreation,
    FirstViewportFrame,
    FirstSuccessfulPresent,
    FirstEventLoopIdle,
    Count
};

enum class EditorBackgroundStatus
{
    Idle,
    ValidatingRoot,
    IndexingLibrary,
    ResolvingScene,
    DecodingGeometry,
    UploadingGpuAssets,
    Ready,
    Failed
};

const char* EditorBackgroundStatusName(EditorBackgroundStatus status);

struct EditorStartupTiming
{
    EditorStartupPhase phase = EditorStartupPhase::WxApplicationInitialization;
    double milliseconds = 0.0;
};

const char* EditorStartupPhaseName(EditorStartupPhase phase);

class EditorStartupTimeline
{
public:
    void RecordOnce(EditorStartupPhase phase, double milliseconds);
    bool Has(EditorStartupPhase phase) const;
    std::vector<EditorStartupTiming> Snapshot() const;
    void Reset();

private:
    mutable std::mutex mutex_;
    std::array<bool, static_cast<std::size_t>(EditorStartupPhase::Count)> recorded_{};
    std::array<double, static_cast<std::size_t>(EditorStartupPhase::Count)> milliseconds_{};
};

EditorStartupTimeline& GetEditorStartupTimeline();

class EditorStartupPhaseScope
{
public:
    explicit EditorStartupPhaseScope(EditorStartupPhase phase) :
        phase_(phase), start_(std::chrono::steady_clock::now()) {}
    ~EditorStartupPhaseScope();

private:
    EditorStartupPhase phase_;
    std::chrono::steady_clock::time_point start_;
};

#endif

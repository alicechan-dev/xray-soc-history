#include "editor_app/EditorStartupTimeline.h"

#include <algorithm>

const char* EditorStartupPhaseName(EditorStartupPhase phase)
{
    static constexpr const char* Names[] = {
        "wx application initialization", "MainFrame construction",
        "wxAUI pane creation", "D3D11 device creation",
        "shader creation/compilation", "wxConfig restore",
        "configured SDK root validation", "Object Library root discovery",
        "Object Library metadata indexing", "per-object metadata parsing",
        "active-scene working-set construction", "geometry decoding",
        "normal generation", "GPU buffer upload", "shadow resource creation",
        "first viewport frame", "first successful Present",
        "first event-loop idle callback"};
    const auto index = static_cast<std::size_t>(phase);
    return index < std::size(Names) ? Names[index] : "unknown startup phase";
}

const char* EditorBackgroundStatusName(EditorBackgroundStatus status)
{
    switch (status)
    {
    case EditorBackgroundStatus::Idle: return "Idle";
    case EditorBackgroundStatus::ValidatingRoot: return "Validating Root";
    case EditorBackgroundStatus::IndexingLibrary: return "Indexing Library";
    case EditorBackgroundStatus::ResolvingScene: return "Resolving Scene";
    case EditorBackgroundStatus::DecodingGeometry: return "Decoding Geometry";
    case EditorBackgroundStatus::UploadingGpuAssets: return "Uploading GPU Assets";
    case EditorBackgroundStatus::Ready: return "Ready";
    case EditorBackgroundStatus::Failed: return "Failed";
    }
    return "Idle";
}

void EditorStartupTimeline::RecordOnce(EditorStartupPhase phase,
    double milliseconds)
{
    const auto index = static_cast<std::size_t>(phase);
    if (index >= recorded_.size()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (recorded_[index]) return;
    recorded_[index] = true;
    milliseconds_[index] = (std::max)(0.0, milliseconds);
}

bool EditorStartupTimeline::Has(EditorStartupPhase phase) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return recorded_[static_cast<std::size_t>(phase)];
}

std::vector<EditorStartupTiming> EditorStartupTimeline::Snapshot() const
{
    std::vector<EditorStartupTiming> result;
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::size_t i = 0; i < recorded_.size(); ++i)
        if (recorded_[i]) result.push_back({static_cast<EditorStartupPhase>(i),
            milliseconds_[i]});
    return result;
}

void EditorStartupTimeline::Reset()
{
    std::lock_guard<std::mutex> lock(mutex_);
    recorded_.fill(false);
    milliseconds_.fill(0.0);
}

EditorStartupTimeline& GetEditorStartupTimeline()
{
    static EditorStartupTimeline timeline;
    return timeline;
}

EditorStartupPhaseScope::~EditorStartupPhaseScope()
{
    const double milliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start_).count();
    GetEditorStartupTimeline().RecordOnce(phase_, milliseconds);
}

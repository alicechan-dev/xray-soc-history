#ifndef XR_WX_SDK_EDITOR_EDITOR_FRAME_STATISTICS_H
#define XR_WX_SDK_EDITOR_EDITOR_FRAME_STATISTICS_H

#include <array>
#include <cstddef>
#include <string>
#include <vector>

// Per-frame viewport measurements.  Times are milliseconds; GPU values are
// negative when no timestamp result was available for the frame, and the
// interval is NaN when the previous paint is unknown (after a reset).
struct EditorFrameSample
{
    double intervalMilliseconds = 0.0;
    double paintMilliseconds = 0.0;
    double controllerMilliseconds = 0.0;
    double assetWorkMilliseconds = 0.0;
    double previewMilliseconds = 0.0;
    double overlayBuildMilliseconds = 0.0;
    double rendererMilliseconds = 0.0;
    double mainCullMilliseconds = 0.0;
    double mainBatchMilliseconds = 0.0;
    double shadowSelectionMilliseconds = 0.0;
    double shadowBatchMilliseconds = 0.0;
    double geometryUploadMilliseconds = 0.0;
    double instanceUploadMilliseconds = 0.0;
    double shadowSubmissionMilliseconds = 0.0;
    double mainSubmissionMilliseconds = 0.0;
    double overlayDrawMilliseconds = 0.0;
    double labelMilliseconds = 0.0;
    double presentMilliseconds = 0.0;
    double gpuFrameMilliseconds = -1.0;
    double gpuShadowMilliseconds = -1.0;
    double gpuMainMilliseconds = -1.0;
    std::size_t instancesDrawn = 0;
    std::size_t mainDrawCalls = 0;
    std::size_t shadowDrawCalls = 0;
    std::size_t shadowCasters = 0;
    std::size_t triangles = 0;
    std::size_t shadowTriangles = 0;
    std::size_t geometryUploads = 0;
    std::size_t instanceMaps = 0;
    // Textured preview (zero in solid clay).
    std::size_t materialDraws = 0;
    std::size_t textureBinds = 0;
    std::size_t texturedSlots = 0;
    std::size_t pendingTextureSlots = 0;
    std::size_t fallbackSlots = 0;
    std::size_t textureUploads = 0;
    bool cameraOnly = false;
};

struct EditorFrameDistribution
{
    std::size_t count = 0;
    double average = 0.0;
    double median = 0.0;
    double p95 = 0.0;
    double maximum = 0.0;
};

EditorFrameDistribution SummarizeEditorFrameValues(std::vector<double> values);

// Collects samples for a fixed wall-clock window and formats one bounded
// summary.  Starting a new capture discards the previous one.
class EditorFrameStatisticsCapture
{
public:
    static constexpr std::size_t MaximumSamples = 4096;

    void Begin(std::string label, double durationSeconds, double nowSeconds);
    void Cancel();
    // Returns true exactly once, when the sample completes the window.
    bool Add(const EditorFrameSample& sample, double nowSeconds);
    bool Active() const { return active_; }
    bool HasResult() const { return finished_; }
    double Progress(double nowSeconds) const;
    const std::vector<EditorFrameSample>& Samples() const { return samples_; }
    double ElapsedSeconds() const { return elapsedSeconds_; }
    std::string Summary() const;

private:
    std::string label_;
    std::vector<EditorFrameSample> samples_;
    double startSeconds_ = 0.0;
    double durationSeconds_ = 0.0;
    double elapsedSeconds_ = 0.0;
    bool active_ = false;
    bool finished_ = false;
};

// Small rolling window used by the on-screen diagnostics.
class EditorFrameHistory
{
public:
    static constexpr std::size_t Capacity = 120;
    void Add(const EditorFrameSample& sample);
    std::size_t Count() const { return count_; }
    EditorFrameDistribution Interval() const;
    EditorFrameDistribution Paint() const;
    EditorFrameDistribution Gpu() const;

private:
    std::array<EditorFrameSample, Capacity> samples_{};
    std::size_t next_ = 0;
    std::size_t count_ = 0;
};

#endif

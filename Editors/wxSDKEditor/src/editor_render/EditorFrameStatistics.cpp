#include "editor_render/EditorFrameStatistics.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace
{
template <typename Projection>
std::vector<double> Collect(const std::vector<EditorFrameSample>& samples,
    Projection projection, bool skipNegative = false)
{
    std::vector<double> values;
    values.reserve(samples.size());
    for (const auto& sample : samples)
    {
        const double value = projection(sample);
        if (!skipNegative || value >= 0.0) values.push_back(value);
    }
    return values;
}

double Average(const std::vector<EditorFrameSample>& samples, double EditorFrameSample::*field)
{
    double total = 0.0;
    for (const auto& sample : samples) total += sample.*field;
    return samples.empty() ? 0.0 : total / static_cast<double>(samples.size());
}

double AverageCount(const std::vector<EditorFrameSample>& samples,
    std::size_t EditorFrameSample::*field)
{
    double total = 0.0;
    for (const auto& sample : samples) total += static_cast<double>(sample.*field);
    return samples.empty() ? 0.0 : total / static_cast<double>(samples.size());
}
}

EditorFrameDistribution SummarizeEditorFrameValues(std::vector<double> values)
{
    EditorFrameDistribution result;
    values.erase(std::remove_if(values.begin(), values.end(),
        [](double value) { return !std::isfinite(value); }), values.end());
    if (values.empty()) return result;
    std::sort(values.begin(), values.end());
    result.count = values.size();
    double total = 0.0;
    for (double value : values) total += value;
    result.average = total / static_cast<double>(values.size());
    // Nearest-rank percentiles keep the reported values real samples.
    const auto rank = [&](double percentile)
    {
        const std::size_t index = static_cast<std::size_t>(std::ceil(
            percentile * static_cast<double>(values.size())));
        return values[(std::min)(values.size(), (std::max)(std::size_t{1}, index)) - 1];
    };
    result.median = rank(0.50);
    result.p95 = rank(0.95);
    result.maximum = values.back();
    return result;
}

void EditorFrameStatisticsCapture::Begin(std::string label, double durationSeconds,
    double nowSeconds)
{
    label_ = std::move(label);
    samples_.clear();
    samples_.reserve(1024);
    startSeconds_ = nowSeconds;
    durationSeconds_ = (std::max)(0.1, durationSeconds);
    elapsedSeconds_ = 0.0;
    active_ = true;
    finished_ = false;
}

void EditorFrameStatisticsCapture::Cancel()
{
    active_ = false;
    finished_ = false;
    samples_.clear();
}

bool EditorFrameStatisticsCapture::Add(const EditorFrameSample& sample,
    double nowSeconds)
{
    if (!active_) return false;
    if (samples_.size() < MaximumSamples) samples_.push_back(sample);
    elapsedSeconds_ = nowSeconds - startSeconds_;
    if (elapsedSeconds_ < durationSeconds_ && samples_.size() < MaximumSamples)
        return false;
    active_ = false;
    finished_ = true;
    return true;
}

double EditorFrameStatisticsCapture::Progress(double nowSeconds) const
{
    if (!active_) return finished_ ? 1.0 : 0.0;
    return (std::min)(1.0, (nowSeconds - startSeconds_) / durationSeconds_);
}

std::string EditorFrameStatisticsCapture::Summary() const
{
    if (samples_.empty()) return label_ + ": no frames captured";
    const auto interval = SummarizeEditorFrameValues(Collect(samples_,
        [](const EditorFrameSample& s) { return s.intervalMilliseconds; }));
    const auto paint = SummarizeEditorFrameValues(Collect(samples_,
        [](const EditorFrameSample& s) { return s.paintMilliseconds; }));
    const auto renderer = SummarizeEditorFrameValues(Collect(samples_,
        [](const EditorFrameSample& s) { return s.rendererMilliseconds; }));
    const auto gpu = SummarizeEditorFrameValues(Collect(samples_,
        [](const EditorFrameSample& s) { return s.gpuFrameMilliseconds; }, true));
    std::size_t cameraOnly = 0, uploads = 0, textureUploads = 0, over50 = 0;
    for (const auto& sample : samples_)
    {
        cameraOnly += sample.cameraOnly ? 1u : 0u;
        uploads += sample.geometryUploads;
        textureUploads += sample.textureUploads;
        over50 += sample.intervalMilliseconds > 50.0 ? 1u : 0u;
    }
    const double fps = elapsedSeconds_ > 0.0 ?
        static_cast<double>(samples_.size()) / elapsedSeconds_ : 0.0;
    char text[2560];
    std::snprintf(text, sizeof(text),
        "%s: %zu frames in %.2f s (%.1f fps) | interval ms avg %.2f p50 %.2f p95 %.2f max %.2f (>50ms: %zu)"
        " | paint incl. present wait avg %.2f p95 %.2f max %.2f | renderer CPU incl. present avg %.2f p95 %.2f"
        " | GPU avg %.2f p95 %.2f (n=%zu)"
        " | stages avg: controller %.3f asset-work %.3f preview %.3f overlay-build %.3f cull %.3f batch %.3f"
        " shadow-select %.3f shadow-batch %.3f geo-upload %.3f inst-upload %.3f"
        " shadow-submit %.3f main-submit %.3f overlay-draw %.3f labels %.3f present %.3f"
        " | GPU shadow %.2f main %.2f"
        " | avg instances %.0f main draws %.1f shadow draws %.1f casters %.0f tris %.0f shadow tris %.0f"
        " instance maps %.1f | camera-only %zu/%zu | geometry uploads %zu"
        " | material draws %.1f texture binds %.1f slots textured %.0f pending %.0f fallback %.0f"
        " | texture uploads %zu",
        label_.c_str(), samples_.size(), elapsedSeconds_, fps,
        interval.average, interval.median, interval.p95, interval.maximum, over50,
        paint.average, paint.p95, paint.maximum, renderer.average, renderer.p95,
        gpu.average, gpu.p95, gpu.count,
        Average(samples_, &EditorFrameSample::controllerMilliseconds),
        Average(samples_, &EditorFrameSample::assetWorkMilliseconds),
        Average(samples_, &EditorFrameSample::previewMilliseconds),
        Average(samples_, &EditorFrameSample::overlayBuildMilliseconds),
        Average(samples_, &EditorFrameSample::mainCullMilliseconds),
        Average(samples_, &EditorFrameSample::mainBatchMilliseconds),
        Average(samples_, &EditorFrameSample::shadowSelectionMilliseconds),
        Average(samples_, &EditorFrameSample::shadowBatchMilliseconds),
        Average(samples_, &EditorFrameSample::geometryUploadMilliseconds),
        Average(samples_, &EditorFrameSample::instanceUploadMilliseconds),
        Average(samples_, &EditorFrameSample::shadowSubmissionMilliseconds),
        Average(samples_, &EditorFrameSample::mainSubmissionMilliseconds),
        Average(samples_, &EditorFrameSample::overlayDrawMilliseconds),
        Average(samples_, &EditorFrameSample::labelMilliseconds),
        Average(samples_, &EditorFrameSample::presentMilliseconds),
        SummarizeEditorFrameValues(Collect(samples_, [](const EditorFrameSample& s)
            { return s.gpuShadowMilliseconds; }, true)).average,
        SummarizeEditorFrameValues(Collect(samples_, [](const EditorFrameSample& s)
            { return s.gpuMainMilliseconds; }, true)).average,
        AverageCount(samples_, &EditorFrameSample::instancesDrawn),
        AverageCount(samples_, &EditorFrameSample::mainDrawCalls),
        AverageCount(samples_, &EditorFrameSample::shadowDrawCalls),
        AverageCount(samples_, &EditorFrameSample::shadowCasters),
        AverageCount(samples_, &EditorFrameSample::triangles),
        AverageCount(samples_, &EditorFrameSample::shadowTriangles),
        AverageCount(samples_, &EditorFrameSample::instanceMaps),
        cameraOnly, samples_.size(), uploads,
        AverageCount(samples_, &EditorFrameSample::materialDraws),
        AverageCount(samples_, &EditorFrameSample::textureBinds),
        AverageCount(samples_, &EditorFrameSample::texturedSlots),
        AverageCount(samples_, &EditorFrameSample::pendingTextureSlots),
        AverageCount(samples_, &EditorFrameSample::fallbackSlots),
        textureUploads);
    return text;
}

void EditorFrameHistory::Add(const EditorFrameSample& sample)
{
    samples_[next_] = sample;
    next_ = (next_ + 1) % Capacity;
    count_ = (std::min)(Capacity, count_ + 1);
}

EditorFrameDistribution EditorFrameHistory::Interval() const
{
    std::vector<double> values;
    for (std::size_t i = 0; i < count_; ++i)
        values.push_back(samples_[i].intervalMilliseconds);
    return SummarizeEditorFrameValues(std::move(values));
}

EditorFrameDistribution EditorFrameHistory::Paint() const
{
    std::vector<double> values;
    for (std::size_t i = 0; i < count_; ++i)
        values.push_back(samples_[i].paintMilliseconds);
    return SummarizeEditorFrameValues(std::move(values));
}

EditorFrameDistribution EditorFrameHistory::Gpu() const
{
    std::vector<double> values;
    for (std::size_t i = 0; i < count_; ++i)
        if (samples_[i].gpuFrameMilliseconds >= 0.0)
            values.push_back(samples_[i].gpuFrameMilliseconds);
    return SummarizeEditorFrameValues(std::move(values));
}

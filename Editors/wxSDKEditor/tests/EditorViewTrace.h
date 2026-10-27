#ifndef XR_WX_SDK_EDITOR_TESTS_EDITOR_VIEW_TRACE_H
#define XR_WX_SDK_EDITOR_TESTS_EDITOR_VIEW_TRACE_H

// Diagnostic for wxSDKEditorRenderBenchmark --trace-view: rays through the
// pixels of rendered views, cast against the scene's own triangles as drawn,
// every raw compiled-level triangle and the kept compiled parts.  The game
// draws the compiled level alone and culls back faces, so the first
// front-facing compiled triangle along a ray is what the game shows there
// (past alpha-tested and blended ones, which it may show through).  A view
// of the editor should show the background only where the game shows
// nothing either; the trace says why it does elsewhere.

#include "editor_assets/EditorCompiledLevel.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_view/EditorViewportState.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct EditorViewTraceSource
{
    const EditorRenderScene* scene = nullptr;            // as drawn (compiled parts excluded)
    const EditorRenderGeometryCache* cache = nullptr;
    const EditorCompiledLevel* level = nullptr;
    const std::vector<EditorCompiledTriangleStatus>* status = nullptr;  // by triangle number
    // Scene surfaces the view hides (game-invisible geometry when hidden).
    std::function<bool(const EditorStaticAssetGeometry&, std::uint32_t)> hidden;
    // Compiled shader entries the game alpha-tests or blends.
    std::function<bool(std::uint32_t shader)> seeThrough;
};

struct EditorViewTraceView
{
    EditorViewportState view;
    std::vector<std::uint32_t> pixels;                   // the rendered view, RGBA
    int width = 0, height = 0;
    int stride = 4;                                      // trace every stride-th pixel
    std::array<int, 3> background{85, 85, 85};           // the clear colour
    std::filesystem::path overlay;                       // PPM with classified pixels
};

// Pixel classes.  Problems: the view shows the background where the game
// shows a compiled triangle (0-3), or the game shows a dropped compiled
// triangle in front of what the view draws (7).
constexpr int EditorViewTraceClasses = 9;
const char* EditorViewTraceClassName(int value);
bool EditorViewTraceProblem(int value);

struct EditorViewTraceDetail
{
    int value = 0;                    // class
    std::string shader;               // fsL_SHADERS entry of the compiled triangle
    std::uint32_t visual = 0;         // its fsL_VISUALS chunk
    std::size_t rays = 0;
    int x = 0, y = 0;                 // an example pixel
    float distance = 0.0f;
    std::uint32_t triangle = 0;       // compiled triangle number
    EditorCompiledTriangleStatus status = EditorCompiledTriangleStatus::Kept;
    std::string scene;                // the scene object and texture on it (classes 0 and 7)
};

struct EditorViewTraceResult
{
    std::size_t traced = 0, background = 0, gameShown = 0, problems = 0;
    std::array<std::size_t, EditorViewTraceClasses> counts{};
    std::vector<EditorViewTraceDetail> details;  // compiled triangles in classes 0-3, 7, 8; most rays first
};

// What the game shows around a point, from rays in 98 directions: the first
// opaque compiled triangle met is a front face (open space), a back face (inside
// the ground or a wall) or none; the nearest of them; and the distances to
// the compiled floor and ceiling straight below and above (negative when
// none faces the point).
struct EditorViewTracePlace
{
    int front = 0, back = 0, open = 0;
    float nearest = -1.0f;
    float floor = -1.0f, ceiling = -1.0f;
};

// Triangles within a box (world space); rays leave it at its faces.
class EditorViewTrace
{
public:
    EditorViewTrace(const EditorViewTraceSource& source, const std::array<float, 3>& low,
        const std::array<float, 3>& high);
    ~EditorViewTrace();
    EditorViewTrace(const EditorViewTrace&) = delete;
    EditorViewTrace& operator=(const EditorViewTrace&) = delete;

    std::size_t SceneTriangles() const;
    std::size_t CompiledTriangles() const;
    EditorViewTracePlace Place(const std::array<float, 3>& point) const;
    // Classifies every stride-th pixel of a view rendered from inside the box.
    EditorViewTraceResult Classify(const EditorViewTraceView& view) const;

private:
    struct Data;
    std::unique_ptr<Data> data_;
};

// One line (or the class counts and up to `details` detail lines).
void PrintEditorViewTrace(const EditorViewportCamera& camera, const EditorViewTraceResult& result,
    bool verbose, std::size_t details);

#endif

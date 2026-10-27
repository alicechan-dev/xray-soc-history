#include "EditorViewTrace.h"

#include "editor_render/EditorRenderBatch.h"
#include "editor_render/EditorSoftwareWireframeRenderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <tuple>

namespace
{
constexpr float Pi = 3.14159265358979323846f;

struct Triangle
{
    float p[3][3];
    float n[3];          // unit normal of (b - a) x (c - a)
    bool compiled = false;
    bool seeThrough = false;  // compiled: alpha-tested or blended
    bool twoSided = false;
    bool mirrored = false;
    std::uint32_t id = 0;            // compiled: triangle number; scene: index into names
    EditorCompiledTriangleStatus status = EditorCompiledTriangleStatus::Kept;
    std::uint32_t visual = 0;        // compiled: leaf visual index
};

struct Hit
{
    float t = 0.0f;
    std::uint32_t triangle = 0;
    bool front = false;  // what a culling renderer draws
};

void Sub(const float* a, const float* b, float* out) { for (int i = 0; i < 3; ++i) out[i] = a[i] - b[i]; }
void Cross(const float* a, const float* b, float* out)
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}
float Dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

bool Finish(Triangle& t)
{
    float e1[3], e2[3];
    Sub(t.p[1], t.p[0], e1);
    Sub(t.p[2], t.p[0], e2);
    Cross(e1, e2, t.n);
    const float length = std::sqrt(Dot(t.n, t.n));
    if (!(length > 1e-9f)) return false;
    for (float& v : t.n) v /= length;
    return true;
}

// Moller-Trumbore, both faces.
bool Intersect(const Triangle& t, const float* origin, const float* direction, float& distance)
{
    float e1[3], e2[3], pv[3], tv[3], qv[3];
    Sub(t.p[1], t.p[0], e1);
    Sub(t.p[2], t.p[0], e2);
    Cross(direction, e2, pv);
    const float det = Dot(e1, pv);
    if (std::fabs(det) < 1e-12f) return false;
    const float inverse = 1.0f / det;
    Sub(origin, t.p[0], tv);
    const float u = Dot(tv, pv) * inverse;
    if (u < 0.0f || u > 1.0f) return false;
    Cross(tv, e1, qv);
    const float v = Dot(direction, qv) * inverse;
    if (v < 0.0f || u + v > 1.0f) return false;
    distance = Dot(e2, qv) * inverse;
    return distance > 1e-4f;
}

// A uniform grid over a box.
class Grid
{
public:
    Grid(const std::array<float, 3>& low, const std::array<float, 3>& high, float cell) : cell_(cell)
    {
        std::size_t cells = 1;
        for (int i = 0; i < 3; ++i)
        {
            low_[i] = low[i];
            size_[i] = (std::max)(1, static_cast<int>(std::ceil((high[i] - low[i]) / cell)));
            cells *= static_cast<std::size_t>(size_[i]);
        }
        starts_.assign(cells + 1, 0);
    }
    bool Range(const Triangle& t, int (&a)[3], int (&b)[3]) const
    {
        for (int k = 0; k < 3; ++k)
        {
            const float lo = (std::min)({t.p[0][k], t.p[1][k], t.p[2][k]});
            const float hi = (std::max)({t.p[0][k], t.p[1][k], t.p[2][k]});
            a[k] = (std::max)(0, static_cast<int>(std::floor((lo - low_[k]) / cell_)));
            b[k] = (std::min)(size_[k] - 1, static_cast<int>(std::floor((hi - low_[k]) / cell_)));
            if (a[k] > b[k]) return false;
        }
        return true;
    }
    void Build(const std::vector<Triangle>& triangles)
    {
        for (int pass = 0; pass < 2; ++pass)
        {
            std::vector<std::uint32_t> fill;
            if (pass == 1)
            {
                for (std::size_t i = 1; i < starts_.size(); ++i) starts_[i] += starts_[i - 1];
                items_.resize(starts_.back());
                fill.assign(starts_.begin(), starts_.end() - 1);
            }
            for (std::uint32_t i = 0; i < triangles.size(); ++i)
            {
                int a[3], b[3];
                if (!Range(triangles[i], a, b)) continue;
                for (int x = a[0]; x <= b[0]; ++x)
                    for (int y = a[1]; y <= b[1]; ++y)
                        for (int z = a[2]; z <= b[2]; ++z)
                        {
                            const std::size_t c = Index(x, y, z);
                            if (pass == 0) ++starts_[c + 1];
                            else items_[fill[c]++] = i;
                        }
            }
        }
    }
    // The triangles the ray passes through, nearest first (3D DDA), until
    // enough(hits, t) says the hits nearer than t (every one there is: a
    // triangle is listed in each cell it overlaps) are enough.
    template <class Enough>
    std::vector<Hit> Trace(const std::vector<Triangle>& triangles, const float* origin, const float* direction,
        std::vector<std::uint32_t>& stamp, std::uint32_t mark, const Enough& enough) const
    {
        std::vector<Hit> hits;
        int cellAt[3], step[3];
        float next[3], delta[3];
        for (int k = 0; k < 3; ++k)
        {
            const float local = (origin[k] - low_[k]) / cell_;
            cellAt[k] = static_cast<int>(std::floor(local));
            if (cellAt[k] < 0 || cellAt[k] >= size_[k]) return hits;
            step[k] = direction[k] > 0 ? 1 : -1;
            const float boundary = (cellAt[k] + (direction[k] > 0 ? 1.0f : 0.0f)) * cell_ + low_[k];
            next[k] = std::fabs(direction[k]) > 1e-12f ? (boundary - origin[k]) / direction[k] : 1e30f;
            delta[k] = std::fabs(direction[k]) > 1e-12f ? cell_ / std::fabs(direction[k]) : 1e30f;
        }
        for (;;)
        {
            const std::size_t c = Index(cellAt[0], cellAt[1], cellAt[2]);
            for (std::uint32_t i = starts_[c]; i < starts_[c + 1]; ++i)
            {
                const std::uint32_t index = items_[i];
                if (stamp[index] == mark) continue;
                stamp[index] = mark;
                float t = 0.0f;
                if (!Intersect(triangles[index], origin, direction, t)) continue;
                const Triangle& tri = triangles[index];
                const bool front = tri.twoSided || ((Dot(tri.n, direction) < 0.0f) != tri.mirrored);
                hits.push_back({t, index, front});
            }
            const int axis = next[0] < next[1] ? (next[0] < next[2] ? 0 : 2) : (next[1] < next[2] ? 1 : 2);
            if (!hits.empty() && enough(hits, next[axis])) break;
            cellAt[axis] += step[axis];
            if (cellAt[axis] < 0 || cellAt[axis] >= size_[axis]) break;
            next[axis] += delta[axis];
        }
        std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.t < b.t; });
        return hits;
    }
    // Triangles within the cell of `point` and its neighbours.
    template <class Visit>
    void Near(const float* point, const Visit& visit) const
    {
        int at[3];
        for (int k = 0; k < 3; ++k) at[k] = static_cast<int>(std::floor((point[k] - low_[k]) / cell_));
        for (int x = at[0] - 1; x <= at[0] + 1; ++x)
            for (int y = at[1] - 1; y <= at[1] + 1; ++y)
                for (int z = at[2] - 1; z <= at[2] + 1; ++z)
                {
                    if (x < 0 || y < 0 || z < 0 || x >= size_[0] || y >= size_[1] || z >= size_[2]) continue;
                    const std::size_t c = Index(x, y, z);
                    for (std::uint32_t i = starts_[c]; i < starts_[c + 1]; ++i) visit(items_[i]);
                }
    }

private:
    std::size_t Index(int x, int y, int z) const
    { return (static_cast<std::size_t>(x) * size_[1] + y) * size_[2] + z; }
    float low_[3]{};
    float cell_ = 0.5f;
    int size_[3]{};
    std::vector<std::uint32_t> starts_, items_;
};

bool OnTriangle(const Triangle& t, const float* point, const float* normal)
{
    if (std::fabs(Dot(t.n, normal)) < 0.9f) return false;
    float d[3];
    Sub(point, t.p[0], d);
    if (std::fabs(Dot(d, t.n)) > 0.05f) return false;
    for (int e = 0; e < 3; ++e)
    {
        float edge[3], inward[3], q[3];
        Sub(t.p[(e + 1) % 3], t.p[e], edge);
        Cross(t.n, edge, inward);
        const float length = std::sqrt(Dot(inward, inward));
        Sub(point, t.p[e], q);
        if (length > 0.0f && -Dot(q, inward) / length > 0.05f) return false;
    }
    return true;
}

bool Kept(EditorCompiledTriangleStatus s)
{
    return s == EditorCompiledTriangleStatus::Kept || s == EditorCompiledTriangleStatus::KeptMoved ||
        s == EditorCompiledTriangleStatus::Partial;
}

struct Class { const char* name; unsigned char rgb[3]; bool problem; };
const Class Classes[EditorViewTraceClasses] = {
    {"background: the game shows a compiled triangle dropped as on scene geometry, and that scene surface faces away",
        {255, 0, 0}, true},
    {"background: the game shows a compiled triangle dropped as on scene geometry, with no scene surface there",
        {255, 128, 0}, true},
    {"background: the game shows a compiled triangle dropped as a moved copy", {255, 0, 255}, true},
    {"background: the game shows a kept compiled triangle the view did not draw", {0, 255, 255}, true},
    {"background: the game shows nothing either (compiled back faces only)", {0, 0, 255}, false},
    {"background: the game shows nothing either (scene back faces only)", {255, 255, 0}, false},
    {"background: nothing in the box", {0, 255, 0}, false},
    {"drawn: the game shows a dropped compiled triangle in front of it", {255, 0, 128}, true},
    {"drawn: the game shows a moved copy in front of it", {128, 0, 255}, false},
};
}

const char* EditorViewTraceClassName(int value)
{ return value >= 0 && value < EditorViewTraceClasses ? Classes[value].name : "?"; }
bool EditorViewTraceProblem(int value)
{ return value >= 0 && value < EditorViewTraceClasses && Classes[value].problem; }

struct EditorViewTrace::Data
{
    Data(const std::array<float, 3>& low, const std::array<float, 3>& high) :
        grid(low, high, (std::max)(0.5f, (std::max)({high[0] - low[0], high[1] - low[1], high[2] - low[2]}) / 160.0f))
    {}
    // Hits up to the first compiled triangle or, for a view, up to the first
    // front-facing one (what the game shows) and the first front face the
    // editor draws.
    std::vector<Hit> Trace(const float* origin, const float* direction, bool view) const
    {
        if (++mark == 0) { std::fill(stamp.begin(), stamp.end(), 0u); mark = 1; }
        return grid.Trace(triangles, origin, direction, stamp, mark, [&](const std::vector<Hit>& hits, float limit)
        {
            bool game = false, drawn = !view;
            for (const Hit& hit : hits)
            {
                if (hit.t > limit) continue;
                const Triangle& t = triangles[hit.triangle];
                if (t.compiled && !t.seeThrough && (hit.front || !view)) game = true;
                if (view && hit.front && (!t.compiled || Kept(t.status))) drawn = true;
            }
            return game && drawn;
        });
    }
    // A scene triangle (facing `direction`, when given) through `point` on
    // the plane of `normal`, or -1.
    std::int64_t SceneAt(const float* point, const float* normal, const float* direction) const
    {
        std::int64_t found = -1;
        grid.Near(point, [&](std::uint32_t index)
        {
            const Triangle& t = triangles[index];
            if (found >= 0 || t.compiled || !OnTriangle(t, point, normal)) return;
            if (!direction || t.twoSided || ((Dot(t.n, direction) < 0.0f) != t.mirrored)) found = index;
        });
        return found;
    }

    EditorViewTraceSource source;
    std::vector<Triangle> triangles;
    std::vector<std::string> names;  // scene object and surface texture
    std::size_t sceneTriangles = 0;
    Grid grid;
    mutable std::vector<std::uint32_t> stamp;
    mutable std::uint32_t mark = 0;
};

EditorViewTrace::EditorViewTrace(const EditorViewTraceSource& source, const std::array<float, 3>& low,
    const std::array<float, 3>& high) : data_(std::make_unique<Data>(low, high))
{
    Data& d = *data_;
    d.source = source;
    const auto inside = [&](const float (&p)[3][3])
    {
        for (int k = 0; k < 3; ++k)
        {
            const float lo = (std::min)({p[0][k], p[1][k], p[2][k]}), hi = (std::max)({p[0][k], p[1][k], p[2][k]});
            if (hi < low[k] || lo > high[k]) return false;
        }
        return true;
    };
    // Scene triangles as drawn, then every compiled triangle in the box.
    for (const EditorRenderInstance& instance : source.scene->Instances())
    {
        if (!instance.visible || instance.assetId.empty() || instance.assetId.rfind("compiled:", 0) == 0) continue;
        const EditorStaticAssetGeometry* geometry = source.cache->Find(instance.assetId);
        if (!geometry) continue;
        const auto world = ComputeEditorWorldMatrix(instance.transform);
        const bool mirrored = instance.transform.sx * instance.transform.sy * instance.transform.sz < 0.0f;
        const std::size_t firstName = d.names.size();
        for (const EditorHistoricalSurface& surface : geometry->surfaces)
            d.names.push_back(instance.assetId + " [" + surface.texture + "]");
        d.names.push_back(instance.assetId);
        for (const EditorStaticMeshGeometry& mesh : geometry->meshes)
        {
            const auto& vertices = mesh.buffer.renderVertices;
            const auto& faces = mesh.buffer.renderTriangles;
            for (std::size_t f = 0; f < faces.size(); ++f)
            {
                const std::uint32_t surface = f < mesh.faceSurfaces.size() ? mesh.faceSurfaces[f] : EditorUnassignedSurface;
                if (source.hidden && surface < geometry->surfaces.size() && source.hidden(*geometry, surface)) continue;
                Triangle t;
                const std::uint32_t corners[3] = {faces[f].a, faces[f].b, faces[f].c};
                bool valid = true;
                for (int k = 0; k < 3 && valid; ++k)
                {
                    if (corners[k] >= vertices.size()) { valid = false; break; }
                    const auto& v = vertices[corners[k]].position;
                    for (int i = 0; i < 3; ++i)
                        t.p[k][i] = v.x * world[i] + v.y * world[4 + i] + v.z * world[8 + i] + world[12 + i];
                }
                if (!valid || !inside(t.p) || !Finish(t)) continue;
                t.twoSided = surface < geometry->surfaces.size() && geometry->surfaces[surface].TwoSided();
                t.mirrored = mirrored;
                t.id = static_cast<std::uint32_t>(firstName +
                    (surface < geometry->surfaces.size() ? surface : geometry->surfaces.size()));
                d.triangles.push_back(t);
            }
        }
    }
    d.sceneTriangles = d.triangles.size();
    std::vector<char> seeThrough(source.level->shaders.size(), 0);
    if (source.seeThrough)
        for (std::uint32_t shader = 0; shader < seeThrough.size(); ++shader)
            seeThrough[shader] = source.seeThrough(shader) ? 1 : 0;
    ForEachEditorCompiledLevelTriangle(*source.level, [&](std::uint32_t number, std::uint32_t visual,
        const float (&corners)[3][3])
    {
        if (!inside(corners)) return;
        Triangle t;
        for (int k = 0; k < 3; ++k) for (int i = 0; i < 3; ++i) t.p[k][i] = corners[k][i];
        if (!Finish(t)) return;
        t.compiled = true;
        t.seeThrough = seeThrough[source.level->visuals[visual].shader] != 0;
        t.id = number;
        t.visual = visual;
        t.status = number < source.status->size() ? (*source.status)[number] : EditorCompiledTriangleStatus::Kept;
        d.triangles.push_back(t);
    });
    d.grid.Build(d.triangles);
    d.stamp.assign(d.triangles.size(), 0u);
}

EditorViewTrace::~EditorViewTrace() = default;

std::size_t EditorViewTrace::SceneTriangles() const { return data_->sceneTriangles; }
std::size_t EditorViewTrace::CompiledTriangles() const { return data_->triangles.size() - data_->sceneTriangles; }

EditorViewTracePlace EditorViewTrace::Place(const std::array<float, 3>& point) const
{
    const Data& d = *data_;
    EditorViewTracePlace place;
    const auto first = [&](const float* direction) -> const Hit*
    {
        static thread_local std::vector<Hit> hits;
        hits = d.Trace(point.data(), direction, false);
        for (const Hit& hit : hits)
            if (d.triangles[hit.triangle].compiled && !d.triangles[hit.triangle].seeThrough) return &hit;
        return nullptr;
    };
    constexpr int Directions = 98;
    const float golden = Pi * (3.0f - std::sqrt(5.0f));
    for (int i = 0; i < Directions; ++i)
    {
        const float y = 1.0f - 2.0f * (i + 0.5f) / Directions;
        const float r = std::sqrt((std::max)(0.0f, 1.0f - y * y));
        const float direction[3] = {std::cos(golden * i) * r, y, std::sin(golden * i) * r};
        const Hit* hit = first(direction);
        if (hit && (place.nearest < 0.0f || hit->t < place.nearest)) place.nearest = hit->t;
        if (!hit) ++place.open;
        else if (hit->front) ++place.front;
        else ++place.back;
    }
    const float down[3] = {0.0f, -1.0f, 0.0f}, up[3] = {0.0f, 1.0f, 0.0f};
    if (const Hit* hit = first(down); hit && hit->front) place.floor = hit->t;
    if (const Hit* hit = first(up); hit && hit->front) place.ceiling = hit->t;
    return place;
}

EditorViewTraceResult EditorViewTrace::Classify(const EditorViewTraceView& input) const
{
    const Data& d = *data_;
    const EditorWireframeCamera camera = MakeEditorWireframeCamera(input.view);
    const EditorWireframeCameraBasis basis = ComputeEditorWireframeCameraBasis(camera);
    const float origin[3] = {camera.x, camera.y, camera.z};
    EditorViewTraceResult result;
    std::map<std::tuple<int, std::string, std::uint32_t>, EditorViewTraceDetail> details;  // class, shader, visual chunk
    std::vector<std::uint32_t> overlay;
    if (!input.overlay.empty()) overlay = input.pixels;
    const float tangent = std::tan(camera.verticalFovDegrees * Pi / 360.0f);
    const float aspect = static_cast<float>(input.width) / input.height;
    for (int y = input.stride / 2; y < input.height; y += input.stride)
        for (int x = input.stride / 2; x < input.width; x += input.stride)
        {
            const std::uint32_t pixel = input.pixels[static_cast<std::size_t>(y) * input.width + x];
            const int r = pixel & 255, g = (pixel >> 8) & 255, b = (pixel >> 16) & 255;
            const bool isBackground = std::abs(r - input.background[0]) <= 1 &&
                std::abs(g - input.background[1]) <= 1 && std::abs(b - input.background[2]) <= 1;
            const float nx = 2.0f * (x + 0.5f) / input.width - 1.0f, ny = 1.0f - 2.0f * (y + 0.5f) / input.height;
            float direction[3] = {
                basis.forward.x + basis.right.x * nx * tangent * aspect + basis.up.x * ny * tangent,
                basis.forward.y + basis.right.y * nx * tangent * aspect + basis.up.y * ny * tangent,
                basis.forward.z + basis.right.z * nx * tangent * aspect + basis.up.z * ny * tangent};
            const float length = std::sqrt(Dot(direction, direction));
            for (float& v : direction) v /= length;
            ++result.traced;
            const std::vector<Hit> hits = d.Trace(origin, direction, true);
            const Hit* drawn = nullptr;   // the editor: scene and kept compiled triangles
            const Hit* game = nullptr;    // the game: compiled triangles
            bool compiledBack = false, sceneBack = false;
            for (const Hit& hit : hits)
            {
                const Triangle& t = d.triangles[hit.triangle];
                if (t.compiled && !t.seeThrough && !game)
                {
                    if (hit.front) game = &hit;
                    else compiledBack = true;
                }
                if (!t.compiled && !hit.front) sceneBack = true;
                if (!drawn && hit.front && (!t.compiled || Kept(t.status))) drawn = &hit;
            }
            if (game) ++result.gameShown;
            float point[3]{};
            std::int64_t under = -1;  // a scene triangle on the game's
            if (game) for (int k = 0; k < 3; ++k) point[k] = origin[k] + direction[k] * game->t;
            int value = -1;
            if (isBackground)
            {
                ++result.background;
                if (game)
                {
                    const Triangle& t = d.triangles[game->triangle];
                    if (Kept(t.status)) value = 3;
                    else if (t.status == EditorCompiledTriangleStatus::Moved) value = 2;
                    else
                    {
                        under = d.SceneAt(point, t.n, nullptr);
                        value = under >= 0 ? 0 : 1;
                    }
                }
                else value = compiledBack ? 4 : sceneBack ? 5 : 6;
            }
            else if (game && !Kept(d.triangles[game->triangle].status) && (!drawn || game->t < drawn->t - 0.1f) &&
                d.SceneAt(point, d.triangles[game->triangle].n, direction) < 0)
            {
                value = d.triangles[game->triangle].status == EditorCompiledTriangleStatus::Moved ? 8 : 7;
                under = d.SceneAt(point, d.triangles[game->triangle].n, nullptr);
            }
            if (value < 0) continue;
            ++result.counts[value];
            if (game && value != 4 && value != 5 && value != 6)
            {
                const Triangle& t = d.triangles[game->triangle];
                const EditorCompiledLevelVisual& visual = d.source.level->visuals[t.visual];
                EditorViewTraceDetail& detail = details[{value, d.source.level->shaders[visual.shader], visual.chunk}];
                if (detail.rays++ == 0)
                {
                    detail.value = value;
                    detail.shader = d.source.level->shaders[visual.shader];
                    detail.visual = visual.chunk;
                    detail.x = x; detail.y = y; detail.distance = game->t; detail.triangle = t.id;
                    detail.status = t.status;
                    if (under >= 0)
                    {
                        const Triangle& s = d.triangles[static_cast<std::size_t>(under)];
                        const bool front = s.twoSided || ((Dot(s.n, direction) < 0.0f) != s.mirrored);
                        detail.scene = d.names[s.id] + (front ? ", faces the camera" : ", faces away") +
                            (drawn ? "" : "; the ray meets no drawn triangle (a gap in the scene's mesh)");
                    }
                    if (drawn && value <= 3)
                    {
                        // The drawn triangle the ray meets, and how far inside
                        // its nearest edge (a rasterizer crack sits on an edge).
                        const Triangle& s = d.triangles[drawn->triangle];
                        float q[3], inside = 1e9f;
                        for (int k = 0; k < 3; ++k) q[k] = origin[k] + direction[k] * drawn->t;
                        for (int e = 0; e < 3; ++e)
                        {
                            float edge[3], inward[3], r[3];
                            Sub(s.p[(e + 1) % 3], s.p[e], edge);
                            Cross(s.n, edge, inward);
                            Sub(q, s.p[e], r);
                            inside = (std::min)(inside, Dot(r, inward) / std::sqrt(Dot(inward, inward)));
                        }
                        char note[160];
                        std::snprintf(note, sizeof note, "; the ray meets %s at %.2f m, %.2f mm inside its edge",
                            s.compiled ? "a kept compiled triangle" : d.names[s.id].c_str(), drawn->t, inside * 1000.0f);
                        detail.scene += note;
                    }
                }
            }
            if (overlay.empty()) continue;
            const auto& colour = Classes[value].rgb;
            for (int dy = -input.stride / 2; dy < (input.stride + 1) / 2; ++dy)
                for (int dx = -input.stride / 2; dx < (input.stride + 1) / 2; ++dx)
                {
                    const int px = x + dx, py = y + dy;
                    if (px < 0 || py < 0 || px >= input.width || py >= input.height) continue;
                    overlay[static_cast<std::size_t>(py) * input.width + px] =
                        colour[0] | (colour[1] << 8) | (colour[2] << 16) | 0xff000000u;
                }
        }
    for (int value = 0; value < EditorViewTraceClasses; ++value)
        if (Classes[value].problem) result.problems += result.counts[value];
    for (auto& entry : details) result.details.push_back(std::move(entry.second));
    std::stable_sort(result.details.begin(), result.details.end(),
        [](const EditorViewTraceDetail& a, const EditorViewTraceDetail& b) { return a.rays > b.rays; });
    if (!overlay.empty())
        if (std::FILE* file = std::fopen(input.overlay.string().c_str(), "wb"))
        {
            std::fprintf(file, "P6\n%d %d\n255\n", input.width, input.height);
            for (std::uint32_t p : overlay)
            {
                const unsigned char rgb[3] = {static_cast<unsigned char>(p & 255),
                    static_cast<unsigned char>((p >> 8) & 255), static_cast<unsigned char>((p >> 16) & 255)};
                std::fwrite(rgb, 1, 3, file);
            }
            std::fclose(file);
        }
    return result;
}

void PrintEditorViewTrace(const EditorViewportCamera& camera, const EditorViewTraceResult& result,
    bool verbose, std::size_t details)
{
    if (verbose)
    {
        std::printf("Traced %zu pixels: %zu background, %zu where the game shows compiled geometry, %zu problems\n",
            result.traced, result.background, result.gameShown, result.problems);
        for (int value = 0; value < EditorViewTraceClasses; ++value)
            if (result.counts[value])
                std::printf("  %6zu  %s%s\n", result.counts[value], Classes[value].name,
                    Classes[value].problem ? "  [problem]" : "");
    }
    else
    {
        const auto& c = result.counts;
        std::printf("camera %.2f,%.2f,%.2f,%.0f,%.0f: %zu background (%zu+%zu+%zu+%zu problems, %zu+%zu+%zu "
            "game void), %zu dropped in front (%zu moved)\n", camera.x, camera.y, camera.z, camera.yaw,
            camera.pitch, result.background, c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], c[8]);
    }
    for (std::size_t i = 0; i < result.details.size() && i < details; ++i)
    {
        const EditorViewTraceDetail& detail = result.details[i];
        std::printf("    class %d  %5zu rays  visual %u  %s  (e.g. pixel %d,%d at %.2f m, triangle %u %s%s%s)\n",
            detail.value, detail.rays, detail.visual, detail.shader.c_str(), detail.x, detail.y,
            detail.distance, detail.triangle, ToString(detail.status), detail.scene.empty() ? "" : "; on ",
            detail.scene.c_str());
    }
}

#include "editor_assets/EditorCompiledLevel.h"
#include "editor_assets/EditorGameDataRoot.h"
#include "editor_assets/EditorObjectLibraryLoader.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorRenderProjection.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_render/EditorSolidShading.h"
#include "editor_render/EditorStaticMeshPicking.h"
#include "editor_render/EditorTextureWorkingSet.h"
#include "editor_render/d3d11/EditorD3D11Renderer.h"
#include "editor_view/EditorViewportState.h"

#include "EditorTestObjectFiles.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

// Textured preview on the production D3D11 renderer (WARP, offscreen).  The
// game-data root, its DDS files, shaders.xr and the objects are synthetic and
// live in a temporary directory.

namespace
{
using namespace editor_test_objects;

constexpr int Width = 320;
constexpr int Height = 240;

bool Check(bool condition, const char* message)
{
    if (condition) return true;
    std::cerr << "D3D11 textured test failed: " << message << '\n';
    return false;
}

struct Rgba { int r = 0, g = 0, b = 0, a = 0; };

struct Image
{
    std::vector<std::uint32_t> pixels;
    int width = 0, height = 0;
    Rgba At(int x, int y) const
    {
        if (x < 0 || y < 0 || x >= width || y >= height) return {};
        const std::uint32_t value = pixels[static_cast<std::size_t>(y) * width + x];
        return {static_cast<int>(value & 255u), static_cast<int>((value >> 8) & 255u),
            static_cast<int>((value >> 16) & 255u), static_cast<int>(value >> 24)};
    }
};

bool Close(const Rgba& value, int r, int g, int b, int tolerance = 3)
{
    return std::abs(value.r - r) <= tolerance && std::abs(value.g - g) <= tolerance &&
        std::abs(value.b - b) <= tolerance;
}
// DEFAULT_CLEARCOLOR 0x00555555, the build-1935 editor background.
bool IsBackground(const Rgba& value) { return Close(value, 85, 85, 85, 2); }

void Report(const char* label, const Rgba& value)
{
    std::cerr << "  " << label << " = (" << value.r << ", " << value.g << ", " << value.b << ")\n";
}

EditorViewportState View(float x = 0, float y = 0, float z = -10, float yaw = 0,
    float pitch = 0, int width = Width, int height = Height)
{
    EditorViewportState state;
    state.width = width; state.height = height;
    state.camera.x = x; state.camera.y = y; state.camera.z = z;
    state.camera.yaw = yaw; state.camera.pitch = pitch;
    return state;
}

Rgba Projected(const Image& image, const EditorViewportState& state, float x, float y, float z)
{
    const auto point = ProjectEditorWorldPoint({x, y, z}, MakeEditorRenderFrameContext(state));
    return image.At(static_cast<int>(point.screenX), static_cast<int>(point.screenY));
}

EditorD3D11RenderOptions Textured(bool shaded = false)
{
    EditorD3D11RenderOptions options;
    options.texturedPreview = true;
    options.shadedMeshes = shaded;
    options.shadingMode = EditorSolidShadingMode::SmoothSolid;
    options.shadows = false;
    options.smallObjectCulling = false;
    // Specular is added after the albedo multiply; without it shaded pixels
    // compare directly with clay.
    options.studioLighting.specularEnabled = false;
    return options;
}

// --- texels (BGRA) ----------------------------------------------------------

Bytes Fill(std::uint32_t width, std::uint32_t height, unsigned char b, unsigned char g,
    unsigned char r, unsigned char a)
{
    Bytes texels;
    for (std::uint32_t i = 0; i < width * height; ++i)
        texels.insert(texels.end(), {b, g, r, a});
    return texels;
}

// 8x8 quadrants: top-left red, top-right green, bottom-left blue,
// bottom-right white.
Bytes Quadrants(bool swapped = false)
{
    Bytes texels;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
        {
            const int quadrant = (y >= 4 ? 2 : 0) + (x >= 4 ? 1 : 0);
            static const unsigned char colors[4][4] = {
                {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 0, 0, 255}, {255, 255, 255, 255}};
            const auto& c = colors[swapped ? 3 - quadrant : quadrant];
            texels.insert(texels.end(), {c[0], c[1], c[2], c[3]});
        }
    return texels;
}

// 16x16 A8R8G8B8 with a stored chain whose levels are red, green, blue,
// white and yellow, so the sampled level is visible.
Bytes MipColors()
{
    static const unsigned char colors[5][4] = {
        {0, 0, 255, 255}, {0, 255, 0, 255}, {255, 0, 0, 255}, {255, 255, 255, 255},
        {0, 255, 255, 255}};
    Bytes payload;
    for (std::uint32_t level = 0, size = 16; level < 5; ++level, size /= 2)
        for (std::uint32_t i = 0; i < size * size; ++i)
            payload.insert(payload.end(), colors[level], colors[level] + 4);
    return BuildDds(16, 16, nullptr, 5, payload, 32, 0x00ff0000, 0x0000ff00, 0x000000ff,
        0xff000000);
}

// 8x8 yellow; the left half has alpha 0.
// Texture sequence whose first listed frame has no .dds.
Bytes AnimSequence()
{
    const std::string text = "cycled\r\n15\r\ntest\\anim_000.tga\r\ntest\\anim_001.tga\r\n";
    return Bytes(text.begin(), text.end());
}

Bytes Cutout()
{
    Bytes texels;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            texels.insert(texels.end(), {0, 255, 255, static_cast<unsigned char>(x < 4 ? 0 : 255)});
    return texels;
}

// --- meshes -----------------------------------------------------------------

// Faces the default camera (clockwise on screen is the D3D front face);
// `reversed` faces away from it.
MeshSpec UvQuad(bool reversed = false)
{
    MeshSpec quad{{{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}},
        reversed ? std::vector<Triangle>{{0, 1, 2}, {0, 2, 3}} :
            std::vector<Triangle>{{0, 2, 1}, {0, 3, 2}}};
    for (const Triangle& face : quad.triangles)
        for (std::uint32_t index : {face.a, face.b, face.c})
        {
            const Position& p = quad.positions[index];
            quad.cornerUvs.push_back({(p.x + 1.0f) * 0.5f, (1.0f - p.y) * 0.5f});
        }
    return quad;
}

// Horizontal square in the XZ plane, front face up.
MeshSpec UvPlate(float half, float tiles)
{
    MeshSpec plate{{{-half, 0, -half}, {half, 0, -half}, {half, 0, half}, {-half, 0, half}},
        {{0, 2, 1}, {0, 3, 2}}};
    for (const Triangle& face : plate.triangles)
        for (std::uint32_t index : {face.a, face.b, face.c})
        {
            const Position& p = plate.positions[index];
            plate.cornerUvs.push_back({(p.x + half) / (2 * half) * tiles,
                (p.z + half) / (2 * half) * tiles});
        }
    return plate;
}

// Half cylinder (radius 1, axis +Y) bulging toward the default camera, with
// shared corner normals so smooth shading has no facet steps.
MeshSpec UvArc(int segments)
{
    MeshSpec arc;
    for (int i = 0; i <= segments; ++i)
    {
        const float angle = 3.14159265f * static_cast<float>(i) / segments;
        const float x = -std::cos(angle), z = -std::sin(angle);
        arc.positions.push_back({x, -1.0f, z});
        arc.positions.push_back({x, 1.0f, z});
    }
    for (int i = 0; i < segments; ++i)
    {
        const std::uint32_t b0 = i * 2, t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
        arc.triangles.push_back({b0, t0, t1});
        arc.triangles.push_back({b0, t1, b1});
    }
    for (const Triangle& face : arc.triangles)
        for (std::uint32_t index : {face.a, face.b, face.c})
            arc.cornerUvs.push_back({static_cast<float>(index / 2) / segments,
                arc.positions[index].y > 0 ? 0.0f : 1.0f});
    return arc;
}

SurfaceSpec Surface(const char* name, const char* shader, const char* texture,
    std::uint32_t flags = 0)
{
    SurfaceSpec surface;
    surface.name = name; surface.shader = shader; surface.texture = texture;
    surface.flags = flags;
    return surface;
}

struct Fixture
{
    std::filesystem::path root;
    EditorObjectLibrary library;
    EditorRenderAssetRegistry registry;
    EditorRenderGeometryCache cache;
    EditorGameDataRoot gameData;

    bool Create()
    {
        const auto unique = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        root = std::filesystem::temp_directory_path() /
            ("xr-wx-d3d11-textured-" + std::to_string(unique));
        const auto textures = root / "gamedata" / "textures" / "test";
        Bytes dxt1Chain;
        const Bytes redBlock = {0x00, 0xf8, 0x00, 0xf8, 0, 0, 0, 0};
        for (int i = 0; i < 4 + 1 + 1 + 1; ++i)
            dxt1Chain.insert(dxt1Chain.end(), redBlock.begin(), redBlock.end());
        bool ok = Write(root / "gamedata" / "shaders.xr", StandardShaderLibrary()) &&
            Write(textures / "checker.dds", BuildBgraDds(8, 8, Quadrants())) &&
            Write(textures / "mipcolors.dds", MipColors()) &&
            Write(textures / "red.dds", BuildBgraDds(4, 4, Fill(4, 4, 0, 0, 255, 255))) &&
            Write(textures / "blue.dds", BuildBgraDds(4, 4, Fill(4, 4, 255, 0, 0, 255))) &&
            Write(textures / "gray.dds", BuildBgraDds(4, 4, Fill(4, 4, 128, 128, 128, 255))) &&
            Write(textures / "detail.dds", BuildBgraDds(4, 4, Fill(4, 4, 64, 64, 64, 255))) &&
            Write(textures / "half.dds", BuildBgraDds(4, 4, Fill(4, 4, 255, 255, 255, 128))) &&
            Write(textures / "clear.dds", BuildBgraDds(4, 4, Fill(4, 4, 0, 0, 255, 0))) &&
            Write(textures / "cutout.dds", BuildBgraDds(8, 8, Cutout())) &&
            Write(textures / "anim.dds", BuildBgraDds(4, 4, Fill(4, 4, 0, 0, 255, 255))) &&
            Write(textures / "anim_001.dds", BuildBgraDds(4, 4, Fill(4, 4, 255, 0, 0, 255))) &&
            Write(textures / "anim.seq", AnimSequence()) &&
            Write(textures / "dxt1.dds", BuildDds(8, 8, "DXT1", 4, dxt1Chain)) &&
            Write(textures / "cube.dds", BuildDds(4, 4, "DXT1", 1, redBlock, 0, 0, 0, 0, 0, 0xfe00)) &&
            Write(textures / "broken.dds", Bytes(64, 0)) &&
            // A second game-data root with the checker colors swapped.
            Write(root / "gamedata2" / "shaders.xr", StandardShaderLibrary()) &&
            Write(root / "gamedata2" / "textures" / "test" / "checker.dds",
                BuildBgraDds(8, 8, Quadrants(true)));
        const auto objects = root / "objects";
        const auto object = [&](const char* name, const MeshSpec& mesh,
            const std::vector<SurfaceSpec>& surfaces)
        { ok = ok && Write(objects / (std::string(name) + ".object"),
            BuildObject({mesh}, false, 0x0011, surfaces)); };
        MeshSpec twoMaterials = UvQuad();
        twoMaterials.faceSurface = {0, 1};
        object("checker", UvQuad(), {Surface("s", "default", "test\\checker")});
        object("mipquad", UvQuad(), {Surface("s", "default", "test\\mipcolors")});
        object("twomat", twoMaterials, {Surface("red", "default", "test\\red"),
            Surface("blue", "default", "test\\blue")});
        object("shared", UvQuad(), {Surface("s", "default", "test\\red")});
        object("missing", UvQuad(), {Surface("s", "default", "test\\nothing")});
        object("cube", UvQuad(), {Surface("s", "default", "test\\cube")});
        object("broken", UvQuad(), {Surface("s", "default", "test\\broken")});
        object("additive", UvQuad(), {Surface("s", "def_add", "test\\red")});
        object("wallmark", UvQuad(), {Surface("s", "effects\\wallmark", "test\\red")});
        object("asfalt", UvQuad(), {Surface("s", "levels\\asfalt", "test\\gray")});
        object("ownbase", UvQuad(), {Surface("s", "test\\glass_own", "test\\red")});
        object("animated", UvQuad(), {Surface("s", "default", "test\\anim")});
        object("cutout", UvQuad(), {Surface("s", "def_aref", "test\\cutout")});
        MeshSpec tiled = UvQuad();
        for (Uv& uv : tiled.cornerUvs) { uv.u *= 64.0f; uv.v *= 64.0f; }
        object("cutouttiled", tiled, {Surface("s", "def_aref", "test\\cutout")});
        object("opaquealpha", UvQuad(), {Surface("s", "default", "test\\cutout")});
        object("blend", UvQuad(), {Surface("s", "def_trans", "test\\half")});
        object("transcut", UvQuad(), {Surface("s", "def_trans", "test\\cutout")});
        object("twosided", UvQuad(true), {Surface("s", "default", "test\\gray", 1)});
        object("onesided", UvQuad(true), {Surface("s", "default", "test\\gray")});
        object("gray", UvQuad(), {Surface("s", "default", "test\\gray")});
        object("arc", UvArc(24), {Surface("s", "default", "test\\gray")});
        object("dxt1", UvQuad(), {Surface("s", "default", "test\\dxt1")});
        object("ground", UvPlate(12, 4), {Surface("s", "default", "test\\gray")});
        object("plateclear", UvPlate(1.5f, 1), {Surface("s", "def_aref", "test\\clear")});
        object("plateopaque", UvPlate(1.5f, 1), {Surface("s", "default", "test\\clear")});
        object("platehalf", UvPlate(1.5f, 1), {Surface("s", "def_aref", "test\\cutout")});
        object("nouv", MeshSpec{UvQuad().positions, UvQuad().triangles},
            {Surface("s", "default", "test\\red")});
        // eoHOM occluders: the surface shader and texture must not be used.
        const auto homObject = [&](const char* name, const MeshSpec& mesh,
            const std::vector<SurfaceSpec>& surfaces)
        { ok = ok && Write(objects / (std::string(name) + ".object"),
            BuildObject({mesh}, false, 0x0011, surfaces, 0x0907, EditorObjectHomFlag)); };
        homObject("hom", UvQuad(), {Surface("s", "def_aref", "test\\homonly")});
        // xrLC def_kolizion: collision only, never drawn by the game.
        SurfaceSpec collision = Surface("s", "default", "test\\red");
        collision.compilerShader = "def_shaders\\def_kolizion";
        object("collisionwall", UvQuad(), {collision});
        ok = ok && Write(root / "gamedata" / "shaders_xrlc.xr", StandardCompilerShaderLibrary());
        homObject("homplate", UvPlate(1.5f, 1), {Surface("s", "default", "test\\gray")});
        if (!ok) return false;
        std::string reason;
        EditorObjectLibraryLoadStatistics statistics;
        if (!EditorObjectLibraryLoader().Load(objects, library, statistics, &reason) ||
            !registry.Build(library, &reason))
        {
            std::cerr << reason << '\n';
            return false;
        }
        cache.Bind(library.Root(), &registry);
        for (const auto& asset : registry.Assets())
            if (!cache.Request(asset, &reason)) { std::cerr << asset.assetId << ": " << reason << '\n'; return false; }
        return gameData.Configure(root / "gamedata").Usable();
    }

    EditorRenderInstance Instance(const char* id, float x, float y, float z,
        bool selected = false) const
    {
        EditorRenderInstance instance;
        instance.assetId = id;
        instance.logicalPath = std::string(id) + "@" + std::to_string(x) + "," +
            std::to_string(y) + "," + std::to_string(z);
        instance.transform.x = x; instance.transform.y = y; instance.transform.z = z;
        instance.selected = selected;
        if (const auto* asset = registry.Find(id))
        {
            instance.objectBounds = asset->bounds;
            instance.readiness = asset->readiness;
            instance.fallback = !asset->bounds.valid;
        }
        return instance;
    }

    ~Fixture()
    {
        std::error_code ignored;
        if (!root.empty()) std::filesystem::remove_all(root, ignored);
    }
};

// Renders until geometry and textures stop changing: requested textures are
// loaded synchronously between frames.
bool Settle(EditorD3D11Renderer& renderer, EditorTextureWorkingSet& textures,
    const EditorViewportState& state, const EditorD3D11RenderOptions& options,
    Image* image = nullptr)
{
    bool ok = false;
    for (int frame = 0; frame < 32; ++frame)
    {
        ok = renderer.Render(state, options);
        if (!ok) break;
        const auto& d = renderer.Diagnostics();
        const bool busy = d.uploadsThisFrame != 0 || d.textureUploadsThisFrame != 0 ||
            d.pendingTextureSlots != 0 || textures.HasPendingWork();
        textures.LoadQueuedNow();
        if (!busy) break;
    }
    if (ok && image) ok = renderer.ReadPixels(image->pixels, image->width, image->height);
    return ok;
}

std::size_t Count(const Image& image, bool (*predicate)(const Rgba&))
{
    std::size_t count = 0;
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x)
            count += predicate(image.At(x, y)) ? 1u : 0u;
    return count;
}
}

bool RunTexturedRendererTests()
{
    bool ok = true;
    Fixture fixture;
    ok &= Check(fixture.Create(), "synthetic game-data root, textures, shaders.xr and objects");
    if (!ok) return false;
    const auto& report = fixture.gameData.Report();
    ok &= Check(report.texturesIndexed && report.shadersLoaded && report.textures.textures == 14 &&
        report.textures.sequences == 1 &&
        report.blenders == 11, "game-data root indexes textures and loads shaders.xr");

    EditorD3D11Renderer renderer;
    std::string reason;
    ok &= Check(renderer.InitializeOffscreen(Width, Height, true, &reason),
        "production renderer initializes offscreen on WARP");
    if (!ok) { std::cerr << reason << '\n'; return false; }
    renderer.Bind(&fixture.registry, &fixture.cache);
    EditorTextureWorkingSet textures;
    textures.Bind(&fixture.gameData);
    renderer.BindTextures(&textures);
    const EditorViewportState front = View();

    const auto render = [&](std::initializer_list<EditorRenderInstance> instances,
        const EditorD3D11RenderOptions& options, Image& image,
        const EditorViewportState& state)
    {
        EditorRenderScene scene;
        for (const auto& instance : instances) scene.Add(instance);
        renderer.SetScene(scene);
        return Settle(renderer, textures, state, options, &image);
    };

    // One mesh, one surface, one UV map, one DDS, one textured draw.
    {
        Image image;
        ok &= Check(render({fixture.Instance("checker", 0, 0, 0)}, Textured(), image, front),
            "textured checker frame renders");
        const auto& d = renderer.Diagnostics();
        const Rgba tl = Projected(image, front, -0.5f, 0.5f, 0);
        const Rgba tr = Projected(image, front, 0.5f, 0.5f, 0);
        const Rgba bl = Projected(image, front, -0.5f, -0.5f, 0);
        const Rgba br = Projected(image, front, 0.5f, -0.5f, 0);
        const bool regions = Close(tl, 255, 0, 0) && Close(tr, 0, 255, 0) &&
            Close(bl, 0, 0, 255) && Close(br, 255, 255, 255);
        ok &= Check(regions, "UV regions sample the expected checker quadrants");
        if (!regions) { Report("tl", tl); Report("tr", tr); Report("bl", bl); Report("br", br); }
        ok &= Check(d.texturedPreview && d.texturedSlots == 1 && d.materialDraws == 1 &&
            d.texturesResident == 1 && d.textureGpuBytes == 256 + 64 + 16 + 4 &&
            d.pendingTextureSlots == 0 && d.drawCalls == 1,
            "one textured slot, one draw, one resident texture with its generated mips");
        const EditorTextureRecord* checker = textures.Find("test\\checker");
        ok &= Check(checker && checker->sourceMipLevels == 1 && checker->generatedMips &&
            checker->mipLevels == 4 && !checker->decompressedFromBlocks,
            "a single-level BGRA texture gets a complete box-filtered chain");
        ok &= Check(d.normalInputLayout.find("TEXCOORD0@24") != std::string::npos,
            "the input layout carries TEXCOORD0 at byte 24");
        ok &= Check(textures.Statistics().resident == 1 && textures.Statistics().readyBytes == 0,
            "uploaded textures release their CPU texels");
    }

    // Selection stays visible on a textured surface.
    {
        Image image;
        render({fixture.Instance("checker", 0, 0, 0, true)}, Textured(), image, front);
        const Rgba tl = Projected(image, front, -0.5f, 0.5f, 0);
        ok &= Check(Close(tl, 255, 37, 7, 4), "selected textured surfaces blend toward the selection color");
        if (!Close(tl, 255, 37, 7, 4)) Report("selected", tl);
    }

    // Two surfaces on one mesh, a texture shared with another asset, and
    // instancing kept per asset (one draw per material slot per batch).
    {
        Image image;
        ok &= Check(render({fixture.Instance("twomat", -2.5f, 0, 0),
            fixture.Instance("shared", 2.5f, 0, 0)}, Textured(), image, front),
            "two-material and shared-texture frame renders");
        const auto& d = renderer.Diagnostics();
        ok &= Check(Close(Projected(image, front, -2.0f, -0.5f, 0), 255, 0, 0) &&
            Close(Projected(image, front, -3.0f, 0.5f, 0), 0, 0, 255),
            "each face draws with its own surface texture");
        ok &= Check(Close(Projected(image, front, 2.5f, 0, 0), 255, 0, 0),
            "a second asset reuses the same red texture");
        ok &= Check(d.texturedSlots == 3 && d.materialDraws == 3 && d.texturesResident >= 2,
            "three slots draw from two textures");
        const std::size_t loadsBefore = textures.Statistics().loads;
        EditorRenderScene many;
        for (int i = 0; i < 50; ++i)
        {
            EditorRenderInstance instance = fixture.Instance("twomat",
                static_cast<float>(i % 10) * 0.5f - 2.5f, static_cast<float>(i / 10) * 0.5f - 1.0f, 4.0f);
            instance.transform.sx = instance.transform.sy = instance.transform.sz = 0.2f;
            many.Add(instance);
        }
        renderer.SetScene(many);
        ok &= Check(Settle(renderer, textures, front, Textured()), "50 instances render");
        const auto& m = renderer.Diagnostics();
        ok &= Check(m.mainBatches == 1 && m.instancesDrawn == 50 && m.materialDraws == 2 &&
            m.instanceMaps == 1 && textures.Statistics().loads == loadsBefore,
            "fifty instances of a two-material asset are two instanced draws without reloads");
        EditorD3D11RenderOptions clay = Textured();
        clay.texturedPreview = false;
        ok &= Check(renderer.Render(front, clay) && renderer.Diagnostics().drawCalls == 1 &&
            renderer.Diagnostics().materialDraws == 0,
            "solid clay draws each batch once over all its surfaces");
    }

    // Fallbacks: missing, unsupported and malformed textures, an unsupported
    // blender, faces without UVs.
    {
        Image image;
        render({fixture.Instance("missing", -2.5f, 1.2f, 0), fixture.Instance("cube", 0, 1.2f, 0),
            fixture.Instance("broken", 2.5f, 1.2f, 0), fixture.Instance("wallmark", -2.5f, -1.2f, 0),
            fixture.Instance("nouv", 0, -1.2f, 0)}, Textured(), image, front);
        const auto& d = renderer.Diagnostics();
        const auto magenta = [](const Rgba& p) { return p.r > 100 && p.b > 80 && p.g < p.r / 2; };
        const auto orange = [](const Rgba& p) { return p.r > 110 && p.g > p.b + 30 && p.b < 60; };
        const Rgba missing = Projected(image, front, -2.5f, 1.2f, 0);
        const Rgba cube = Projected(image, front, 0, 1.2f, 0);
        const Rgba broken = Projected(image, front, 2.5f, 1.2f, 0);
        const Rgba additive = Projected(image, front, -2.5f, -1.2f, 0);
        const Rgba noUv = Projected(image, front, 0, -1.2f, 0);
        ok &= Check(magenta(missing), "missing textures draw the magenta checker");
        ok &= Check(orange(cube) && orange(broken), "unsupported and malformed textures draw orange");
        ok &= Check(additive.b > additive.r + 50 && additive.g > additive.r + 40,
            "an unsupported blender (S_SET MUL_2X (B^D)) draws the cyan checker");
        ok &= Check(Close(noUv, 217, 204, 77), "faces without UVs draw flat yellow");
        if (!magenta(missing) || !orange(cube) || !orange(broken))
        { Report("missing", missing); Report("cube", cube); Report("broken", broken); Report("additive", additive); Report("nouv", noUv); }
        ok &= Check(d.missingTextureSlots == 1 && d.unsupportedTextureSlots == 2 &&
            d.unsupportedMaterialSlots == 1 && d.noUvSlots == 1 && d.texturedSlots == 0,
            "fallback slots are counted by cause");
        ok &= Check(textures.Statistics().missing >= 1 && textures.Statistics().unsupported >= 1 &&
            textures.Statistics().malformed >= 1, "the working set records each failure");
    }

    // A surface whose xrLC shader is not rendered draws as build 1935 drew it
    // (here opaque red) until game-invisible surfaces are hidden; hidden, it
    // is not drawn in any mode and a click passes through it.
    {
        Image shown, hidden, clay;
        render({fixture.Instance("collisionwall", 0, 0, 0)}, Textured(), shown, front);
        EditorD3D11RenderOptions hide = Textured();
        hide.drawGameInvisibleSurfaces = false;
        render({fixture.Instance("collisionwall", 0, 0, 0)}, hide, hidden, front);
        const auto& d = renderer.Diagnostics();
        const bool skipped = d.gameInvisibleSlots == 1 && d.gameInvisibleSlotsSkipped == 1;
        EditorD3D11RenderOptions hideClay = hide;
        hideClay.texturedPreview = false;
        render({fixture.Instance("collisionwall", 0, 0, 0)}, hideClay, clay, front);
        ok &= Check(Close(Projected(shown, front, 0.5f, -0.5f, 0), 255, 0, 0) &&
            IsBackground(Projected(hidden, front, 0.5f, -0.5f, 0)) && skipped &&
            IsBackground(Projected(clay, front, 0.5f, -0.5f, 0)),
            "game-invisible surfaces draw as specified, or not at all when hidden");
        EditorRenderScene scene;
        scene.Add(fixture.Instance("collisionwall", 0, 0, 0));
        const auto point = ProjectEditorWorldPoint({0.5f, -0.5f, 0}, MakeEditorRenderFrameContext(front));
        const EditorStaticMeshSurfaceFilter skip = [&](const EditorStaticAssetGeometry& geometry,
            std::uint32_t surface) { return fixture.gameData.IsGameInvisible(geometry.surfaces[surface]); };
        ok &= Check(fixture.gameData.Report().compilerShadersLoaded &&
            PickEditorStaticMesh(scene, fixture.cache, front, point.screenX, point.screenY, true).hit &&
            !PickEditorStaticMesh(scene, fixture.cache, front, point.screenX, point.screenY, true, skip).hit,
            "a click passes through hidden game-invisible surfaces");
    }

    // A spawn point's game model (gamedata\meshes\*.ogf) draws like an Object
    // Library mesh: its child's texture, its winding facing the camera.
    {
        OgfChildSpec door;
        door.texture = "test\\checker";
        door.shader = "default";
        door.positions = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
        for (const Position& p : door.positions) door.uvs.push_back({(p.x + 1.0f) * 0.5f, (1.0f - p.y) * 0.5f});
        door.triangles = {{0, 2, 1}, {0, 3, 2}};
        const auto meshes = fixture.root / "gamedata" / "meshes";
        const std::string id = EditorGameModelAssetId("dynamics\\door");
        const EditorRenderObjectAsset* asset = nullptr;
        if (Write(meshes / "dynamics" / "door.ogf", BuildOgfModel({door})) &&
            fixture.registry.SetGameModels(meshes, {"dynamics\\door"}) == 1)
            asset = fixture.registry.Find(id);
        ok &= Check(asset && fixture.cache.Request(*asset, &reason), "the game model decodes into the cache");
        Image image;
        ok &= Check(asset && render({fixture.Instance(id.c_str(), 0, 0, 0)}, Textured(), image, front),
            "a game model frame renders");
        const bool regions = Close(Projected(image, front, -0.5f, 0.5f, 0), 255, 0, 0) &&
            Close(Projected(image, front, 0.5f, 0.5f, 0), 0, 255, 0) &&
            Close(Projected(image, front, -0.5f, -0.5f, 0), 0, 0, 255) &&
            Close(Projected(image, front, 0.5f, -0.5f, 0), 255, 255, 255);
        ok &= Check(regions && renderer.Diagnostics().texturedSlots == 1,
            "a game model draws its child texture with back faces culled");
        fixture.registry.SetGameModels({}, {});
    }

    // Compiled-level parts draw with the scene's materials and lighting:
    // shaders.xr classifies their surfaces (def_aref alpha-tests), and their
    // decoded vertex normals shade them.  Three quads face the camera: gray
    // with normals up (x -2.5), gray with normals down (x 0), cutout (x 2.5).
    {
        const auto quadAt = [](float x, Position normal)
        {
            std::vector<CompiledVertexSpec> vertices;
            for (const Position& p : {Position{-1, -1, 0}, Position{1, -1, 0}, Position{1, 1, 0}, Position{-1, 1, 0}})
                vertices.push_back({{p.x + x, p.y, 0}, normal, {(p.x + 1.0f) * 0.5f, (1.0f - p.y) * 0.5f}});
            return vertices;
        };
        CompiledBufferSpec buffer;
        for (const auto& quad : {quadAt(-2.5f, {0, 1, 0}), quadAt(0.0f, {0, -1, 0}), quadAt(2.5f, {0, 0, -1})})
            buffer.vertices.insert(buffer.vertices.end(), quad.begin(), quad.end());
        std::vector<CompiledVisualSpec> visuals(3);
        visuals[0] = {0, 1, 0, 0, 4, 0, 0, 6};
        visuals[1] = {0, 1, 0, 4, 4, 0, 0, 6};
        visuals[2] = {0, 2, 0, 8, 4, 0, 0, 6};
        const Bytes file = BuildCompiledLevel({"", "default/test\\gray,lmap#1", "def_aref/test\\cutout"},
            {buffer}, {{0, 2, 1, 0, 3, 2}}, visuals);
        EditorCompiledLevel level;
        ok &= Check(ParseEditorCompiledLevel(file.data(), file.size(), level, &reason),
            "a synthetic compiled level parses");
        EditorCompiledLevelRemainder remainder = BuildEditorCompiledLevelRemainder(level, {});
        std::vector<std::shared_ptr<const EditorCompiledLevelPart>> parts;
        for (EditorCompiledLevelPart& part : remainder.parts)
        {
            part.geometry.assetId = EditorCompiledLevelAssetId("warp", part.label);
            parts.push_back(std::make_shared<const EditorCompiledLevelPart>(std::move(part)));
        }
        fixture.registry.SetCompiledLevel("warp", parts);
        EditorRenderScene scene;
        bool cached = !parts.empty();
        for (const EditorRenderObjectAsset* asset : fixture.registry.CompiledLevelParts())
        {
            cached = cached && fixture.cache.Request(*asset, &reason);
            scene.Add(fixture.Instance(asset->assetId.c_str(), 0, 0, 0));
        }
        ok &= Check(cached && remainder.statistics.remainingTriangles == 6, "compiled parts enter the cache");
        renderer.SetScene(scene);
        Image shaded, unlit;
        ok &= Check(Settle(renderer, textures, front, Textured(true), &shaded), "a shaded compiled frame renders");
        const auto& d = renderer.Diagnostics();
        const bool alphaTested = d.alphaTestSlots == 1;
        ok &= Check(Settle(renderer, textures, front, Textured(), &unlit), "an unlit compiled frame renders");
        const Rgba up = Projected(shaded, front, -2.5f, 0.5f, 0), down = Projected(shaded, front, 0.0f, 0.5f, 0);
        const Rgba flatUp = Projected(unlit, front, -2.5f, 0.5f, 0), flatDown = Projected(unlit, front, 0.0f, 0.5f, 0);
        ok &= Check(up.r > down.r + 20 && Close(flatUp, flatDown.r, flatDown.g, flatDown.b, 2),
            "compiled vertex normals shade under View > Lighting and not when unlit");
        if (!(up.r > down.r + 20)) { Report("up", up); Report("down", down); }
        ok &= Check(alphaTested && IsBackground(Projected(unlit, front, 2.0f, 0, 0)) &&
            Close(Projected(unlit, front, 3.0f, 0, 0), 255, 255, 0),
            "a compiled def_aref surface alpha-tests like an object surface");
        for (const EditorRenderObjectAsset* asset : fixture.registry.CompiledLevelParts())
            fixture.cache.Erase(asset->assetId);
        fixture.registry.SetCompiledLevel("warp", {});
    }

    // HOM occluders (eoHOM) draw as CEditableObject::Render did: editor\wire
    // (opaque, unlit white, no texture) with black edges.
    {
        Image image;
        render({fixture.Instance("hom", 0, 0, 0)}, Textured(true), image, front);
        const auto& d = renderer.Diagnostics();
        // Off the shared diagonal of the quad's two triangles.
        const Rgba fill = Projected(image, front, 0.5f, -0.5f, 0);
        const auto black = [](const Rgba& p) { return Close(p, 0, 0, 0, 2); };
        const std::size_t edges = Count(image, black);
        ok &= Check(Close(fill, 255, 255, 255, 1) && edges > 40,
            "a HOM object draws lit scenes as unlit white with black edges");
        if (!Close(fill, 255, 255, 255, 1) || edges <= 40)
        { Report("hom fill", fill); std::cerr << "  black pixels " << edges << '\n'; }
        ok &= Check(d.homOccluderInstances == 1 && d.homEdgeDrawCalls >= 1 &&
            d.texturedSlots == 1 && d.alphaTestSlots == 0 && d.missingTextureSlots == 0 &&
            !textures.Find("test\\homonly"), "its surface shader and texture are not used");
        Image clay;
        EditorD3D11RenderOptions clayOptions = Textured(true);
        clayOptions.texturedPreview = false;
        render({fixture.Instance("hom", 0, 0, 0)}, clayOptions, clay, front);
        ok &= Check(renderer.Diagnostics().homEdgeDrawCalls == 0 && Count(clay, black) == 0 &&
            !Close(Projected(clay, front, 0.5f, -0.5f, 0), 255, 255, 255, 1),
            "Solid Clay draws a HOM object as plain geometry");
    }

    // Alpha test (LM_AREF, D3DCMP_GREATER at 33) versus an opaque blender
    // with the same alpha-bearing texture.
    {
        Image image;
        render({fixture.Instance("cutout", -1.5f, 0, 0), fixture.Instance("opaquealpha", 1.5f, 0, 0)},
            Textured(), image, front);
        ok &= Check(IsBackground(Projected(image, front, -2.0f, 0, 0)) &&
            Close(Projected(image, front, -1.0f, 0, 0), 255, 255, 0),
            "alpha-tested surfaces discard texels at or below the reference");
        ok &= Check(Close(Projected(image, front, 1.0f, 0, 0), 255, 255, 0) &&
            Close(Projected(image, front, 2.0f, 0, 0), 255, 255, 0),
            "an opaque blender ignores the texture's alpha channel");
        ok &= Check(renderer.Diagnostics().alphaTestSlots == 1, "one alpha-test slot");
    }

    // A single-level cutout keeps its one level, as build 1935 did: tiled 64
    // times and minified far past 1 x 1, it stays about half see-through.
    // An averaged chain would end in alpha 128 > 33 and draw solid yellow.
    {
        Image image;
        render({fixture.Instance("cutouttiled", 0, 0, 0)}, Textured(), image, front);
        const auto* record = textures.Find("test\\cutout");
        ok &= Check(record && record->mipLevels == 1 && !record->generatedMips &&
            record->mipNote.find("transparent texels") != std::string::npos,
            "a single-level texture with transparent texels keeps one level");
        const auto corner = [&](float x, float y)
        { return ProjectEditorWorldPoint({x, y, 0}, MakeEditorRenderFrameContext(front)); };
        const auto a = corner(-0.8f, 0.8f), b = corner(0.8f, -0.8f);
        std::size_t yellow = 0, background = 0, total = 0;
        for (int y = static_cast<int>((std::min)(a.screenY, b.screenY));
             y <= static_cast<int>((std::max)(a.screenY, b.screenY)); ++y)
            for (int x = static_cast<int>((std::min)(a.screenX, b.screenX));
                 x <= static_cast<int>((std::max)(a.screenX, b.screenX)); ++x)
            {
                const Rgba p = image.At(x, y);
                ++total;
                yellow += Close(p, 255, 255, 0, 3) ? 1u : 0u;
                background += IsBackground(p) ? 1u : 0u;
            }
        ok &= Check(total > 400 && yellow > total / 5 && background > total / 5,
            "a minified single-level cutout stays see-through instead of turning solid");
        if (!(total > 400 && yellow > total / 5 && background > total / 5))
            std::cerr << "  tiled cutout pixels " << total << " yellow " << yellow
                << " background " << background << '\n';
    }

    // S_SET ADD (def_add): ONE/ONE over what is behind, unlit even in a lit
    // view (Lighting = 0), no depth writes.
    {
        Image image;
        render({fixture.Instance("additive", 0, 0, 0)}, Textured(true), image, front);
        const Rgba added = Projected(image, front, 0, 0, 0);
        ok &= Check(Close(added, 255, 85, 85, 2) && renderer.Diagnostics().blendDrawCalls == 1,
            "S_SET ADD adds the unlit texel to the background");
        if (!Close(added, 255, 85, 85, 2)) Report("additive", added);
    }

    // CBlender_BmmD detail map: base * detail * 2 (64/255 detail halves it).
    {
        Image image;
        render({fixture.Instance("asfalt", 0, 0, 0)}, Textured(), image, front);
        const Rgba detailed = Projected(image, front, 0, 0, 0);
        ok &= Check(Close(detailed, 64, 64, 64, 2) && renderer.Diagnostics().detailSlots == 1,
            "the detail stage modulates the base texture by detail * 2");
        if (!Close(detailed, 64, 64, 64, 2)) Report("detail", detailed);
    }

    // A literal base texture in the blender replaces the surface texture.
    {
        Image image;
        render({fixture.Instance("ownbase", 0, 0, 0)}, Textured(), image, front);
        ok &= Check(Close(Projected(image, front, 0, 0, 0), 0, 0, 255),
            "the blender's own base texture is drawn instead of the surface texture");
    }

    // "test\anim.seq" lists anim_000 (absent) and anim_001 (blue): the
    // surface draws frame anim_001, not the red same-named anim.dds and not
    // the missing-texture checker.
    {
        Image image;
        render({fixture.Instance("animated", 0, 0, 0)}, Textured(), image, front);
        const Rgba frame = Projected(image, front, 0, 0, 0);
        const EditorTextureRecord* record = textures.Find("test\\anim");
        ok &= Check(Close(frame, 0, 0, 255) && record && record->sequence.present &&
            record->sequence.frameIndex == 1 && renderer.Diagnostics().missingTextureSlots == 0,
            "a texture sequence draws its first frame that has a .dds");
        if (!Close(frame, 0, 0, 255)) Report("sequence frame", frame);
    }

    // Two overlapping blended instances of one asset draw far to near: the
    // near half-transparent quad blends over the far one (213), whereas
    // near-first drawing would let depth writes hide the far one (170).
    {
        Image image;
        render({fixture.Instance("blend", 0.3f, 0, 3.0f), fixture.Instance("blend", 0, 0, 0)},
            Textured(), image, front);
        const Rgba overlap = Projected(image, front, 0.05f, 0, 0);
        ok &= Check(Close(overlap, 213, 213, 213, 4) &&
            renderer.Diagnostics().sortedTransparentInstances == 2,
            "blended instances are sorted far to near inside one batch");
        if (!Close(overlap, 213, 213, 213, 4)) Report("overlap", overlap);
        ok &= Check(renderer.Diagnostics().transparentRuns == 1 &&
            renderer.Diagnostics().blendDrawCalls == 1,
            "consecutive sorted instances of one batch are one instanced draw");
    }

    // A different blended asset between two instances of one batch splits
    // the run: far white half, opaque yellow, near white half gives
    // (255, 255, 128).  Merging the two white quads would draw them first and
    // let the near one's depth write hide the yellow quad (213, 213, 213).
    {
        Image image;
        render({fixture.Instance("blend", 0, 0, 3.0f), fixture.Instance("transcut", 0, 0, 1.5f),
            fixture.Instance("blend", 0, 0, 0)}, Textured(), image, front);
        const Rgba layered = Projected(image, front, 0.3f, 0, 0);
        const auto& d = renderer.Diagnostics();
        ok &= Check(Close(layered, 255, 255, 128, 4) && d.sortedTransparentInstances == 3 &&
            d.transparentRuns == 3 && d.blendDrawCalls == 3,
            "interleaved blended batches keep far-to-near order across runs");
        if (!Close(layered, 255, 255, 128, 4)) Report("layered", layered);
    }

    // When the instance in between shares no screen area with the batch's
    // instances, the near instance joins the far one's run: two draws, and
    // the same pixels as drawing all three in sorted order.
    {
        Image merged, ordered;
        const auto scene = {fixture.Instance("blend", -2.5f, 0, 3.0f),
            fixture.Instance("transcut", 2.5f, 0, 1.5f), fixture.Instance("blend", -2.5f, 0, 0)};
        render(scene, Textured(), merged, front);
        const auto& d = renderer.Diagnostics();
        const bool mergedRuns = d.sortedTransparentInstances == 3 && d.transparentRuns == 2 &&
            d.blendDrawCalls == 2;
        EditorD3D11TestHooks unmerged;
        unmerged.unmergedTransparentRuns = true;
        renderer.SetTestHooks(unmerged);
        render(scene, Textured(), ordered, front);
        const bool separate = renderer.Diagnostics().transparentRuns == 3;
        renderer.SetTestHooks({});
        ok &= Check(mergedRuns && separate && merged.pixels == ordered.pixels &&
            Close(Projected(merged, front, -2.5f, 0, 0), 213, 213, 213, 4) &&
            Close(Projected(merged, front, 2.8f, 0, 1.5f), 255, 255, 0, 4),
            "instances that share no screen area merge into one run with identical pixels");
        if (!mergedRuns || !separate)
            std::cerr << "  runs " << d.transparentRuns << " blend draws " << d.blendDrawCalls << '\n';
    }

    // Above the sorting limit whole batches are ordered by their nearest
    // instance and drawn with one instanced draw each.
    {
        EditorRenderScene crowd;
        for (int i = 0; i < 4097; ++i)
        {
            EditorRenderInstance instance = fixture.Instance("blend",
                static_cast<float>(i % 64) * 0.08f - 2.5f, static_cast<float>(i / 64) * 0.04f - 1.3f,
                static_cast<float>(i % 7) * 0.1f);
            instance.transform.sx = instance.transform.sy = instance.transform.sz = 0.03f;
            crowd.Add(instance);
        }
        renderer.SetScene(crowd);
        ok &= Check(Settle(renderer, textures, front, Textured()), "4,097 blended instances render");
        const auto& d = renderer.Diagnostics();
        ok &= Check(d.instancesDrawn == 4097 && d.sortedTransparentInstances == 0 &&
            d.transparentRuns == 0 && d.blendDrawCalls == 1 && !d.usingFallbackInstancing,
            "above the sorting limit the late pass draws whole batches");
        if (!(d.instancesDrawn == 4097 && d.blendDrawCalls == 1))
            std::cerr << "  instances " << d.instancesDrawn << " blend draws " << d.blendDrawCalls
                << " runs " << d.transparentRuns << '\n';
    }

    // Blending (LM_AREF, reference 0, Alpha-blend) after opaque geometry.
    {
        Image image;
        render({fixture.Instance("blend", 0, 0, 0), fixture.Instance("shared", 0.5f, 0, 1.0f)},
            Textured(), image, front);
        const Rgba overBackground = Projected(image, front, -0.6f, 0.6f, 0);
        const Rgba overRed = Projected(image, front, 0.6f, 0, 0);
        ok &= Check(Close(overBackground, 170, 170, 170, 3),
            "a half-transparent texel blends over the background");
        ok &= Check(Close(overRed, 255, 128, 128, 3),
            "blending runs after opaque surfaces behind it");
        if (!Close(overBackground, 170, 170, 170, 3) || !Close(overRed, 255, 128, 128, 3))
        { Report("over background", overBackground); Report("over red", overRed); }
        ok &= Check(renderer.Diagnostics().blendDrawCalls == 1 &&
            renderer.Diagnostics().blendBatches == 1, "one blended draw");
    }

    // Two-sided surfaces are not culled and light the side facing the camera.
    {
        Image image;
        render({fixture.Instance("twosided", -1.5f, 0, 0), fixture.Instance("onesided", 1.5f, 0, 0),
            fixture.Instance("gray", 0, 2.5f, 0)}, Textured(true), image, front);
        const Rgba twoSided = Projected(image, front, -1.5f, 0, 0);
        const Rgba facing = Projected(image, front, 0, 2.5f, 0);
        ok &= Check(!IsBackground(twoSided) && IsBackground(Projected(image, front, 1.5f, 0, 0)),
            "back faces of two-sided surfaces draw; one-sided ones are culled");
        ok &= Check(Close(twoSided, facing.r, facing.g, facing.b, 4),
            "two-sided back faces shade like front faces");
        if (!Close(twoSided, facing.r, facing.g, facing.b, 4)) { Report("two-sided", twoSided); Report("front", facing); }
        ok &= Check(renderer.Diagnostics().twoSidedSlots == 1, "one two-sided slot");

        // Picking with back-face culling selects what is drawn: the culled
        // one-sided quad is missed, the two-sided one is hit.  Mirroring
        // flips winding, not facing: a mirrored front-facing quad is drawn
        // and hit, a mirrored away-facing one is culled and missed.
        EditorRenderInstance mirrored = fixture.Instance("gray", 0, -2.5f, 0);
        mirrored.transform.sx = -1.0f;
        EditorRenderInstance mirroredAway = fixture.Instance("onesided", 0, 2.5f, 0);
        mirroredAway.transform.sx = -1.0f;
        EditorRenderScene scene;
        for (const auto& instance : {fixture.Instance("twosided", -1.5f, 0, 0),
                 fixture.Instance("onesided", 1.5f, 0, 0), mirrored, mirroredAway})
            scene.Add(instance);
        Image mirroredImage;
        render({mirrored, mirroredAway}, Textured(true), mirroredImage, front);
        const auto pick = [&](float x, float y, bool cull)
        {
            const auto point = ProjectEditorWorldPoint({x, y, 0}, MakeEditorRenderFrameContext(front));
            return PickEditorStaticMesh(scene, fixture.cache, front, point.screenX, point.screenY, cull);
        };
        const bool twoSidedHit = pick(-1.5f, 0, true).hit, culledMissed = !pick(1.5f, 0, true).hit,
            unculledHit = pick(1.5f, 0, false).hit, mirroredHit = pick(0, -2.5f, true).hit,
            mirroredDrawn = !IsBackground(Projected(mirroredImage, front, 0, -2.5f, 0)),
            awayMissed = !pick(0, 2.5f, true).hit,
            awayCulled = IsBackground(Projected(mirroredImage, front, 0, 2.5f, 0));
        const bool picks = twoSidedHit && culledMissed && unculledHit && mirroredHit &&
            mirroredDrawn && awayMissed && awayCulled;
        ok &= Check(picks, "culled picks hit exactly the faces the renderer draws, mirrored ones included");
        if (!picks)
            std::cerr << "  two-sided hit " << twoSidedHit << ", culled missed " << culledMissed
                << ", unculled hit " << unculledHit << ", mirrored hit " << mirroredHit
                << ", mirrored drawn " << mirroredDrawn << ", mirrored away missed " << awayMissed
                << ", mirrored away culled " << awayCulled << '\n';
    }

    // Mip chain selection: a quad far smaller than its 16x16 texture samples
    // the stored small levels; with mipmaps off it keeps level 0 (red).
    {
        EditorRenderInstance tiny = fixture.Instance("mipquad", 0, 0, 0);
        tiny.transform.sx = tiny.transform.sy = tiny.transform.sz = 0.06f;
        EditorD3D11RenderOptions mips = Textured();
        mips.textureFilter = EditorTextureFilter::Trilinear;
        EditorD3D11RenderOptions noMips = mips;
        noMips.mipmaps = false;
        Image withMips, withoutMips, near;
        render({tiny}, mips, withMips, front);
        const Rgba sampled = Projected(withMips, front, 0, 0, 0);
        render({tiny}, noMips, withoutMips, front);
        const Rgba levelZero = Projected(withoutMips, front, 0, 0, 0);
        render({fixture.Instance("mipquad", 0, 0, 0)}, mips, near, front);
        const Rgba magnified = Projected(near, front, 0, 0, 0);
        const bool selected = (sampled.g > 100 || sampled.b > 100) && !Close(sampled, 255, 0, 0, 40) &&
            Close(levelZero, 255, 0, 0) && Close(magnified, 255, 0, 0);
        ok &= Check(selected, "minified surfaces sample stored mip levels; mipmaps off keeps level 0");
        if (!selected) { Report("minified", sampled); Report("no mips", levelZero); Report("magnified", magnified); }
        ok &= Check(renderer.Diagnostics().samplerCreations >= 2,
            "material samplers are created per filter setting");
        const std::size_t created = renderer.Diagnostics().samplerCreations;
        render({tiny}, mips, withMips, front);
        ok &= Check(renderer.Diagnostics().samplerCreations == created,
            "unchanged filter settings reuse their samplers");
    }

    // Sampler filtering: magnified point sampling shows only texel colors;
    // trilinear filtering blends across texel edges.
    {
        const auto intermediates = [&](EditorTextureFilter filter)
        {
            EditorD3D11RenderOptions options = Textured();
            options.textureFilter = filter;
            Image image;
            render({fixture.Instance("checker", 0, 0, 0)}, options, image, front);
            const auto a = ProjectEditorWorldPoint({-0.9f, 0.9f, 0}, MakeEditorRenderFrameContext(front));
            const auto b = ProjectEditorWorldPoint({0.9f, -0.9f, 0}, MakeEditorRenderFrameContext(front));
            std::size_t count = 0;
            for (int y = static_cast<int>(a.screenY); y < static_cast<int>(b.screenY); ++y)
                for (int x = static_cast<int>(a.screenX); x < static_cast<int>(b.screenX); ++x)
                {
                    const Rgba p = image.At(x, y);
                    const bool texel = Close(p, 255, 0, 0, 1) || Close(p, 0, 255, 0, 1) ||
                        Close(p, 0, 0, 255, 1) || Close(p, 255, 255, 255, 1);
                    count += texel ? 0u : 1u;
                }
            return count;
        };
        const std::size_t point = intermediates(EditorTextureFilter::Point);
        const std::size_t linear = intermediates(EditorTextureFilter::Trilinear);
        ok &= Check(point == 0 && linear > 20,
            "point filtering keeps texel colors; trilinear blends between texels");
        if (!(point == 0 && linear > 20))
            std::cerr << "  intermediate pixels: point " << point << " trilinear " << linear << '\n';
    }

    // View > Material Debug: session views of the textured preview.
    {
        const auto debugView = [](EditorMaterialDebugMode mode)
        {
            EditorD3D11RenderOptions options = Textured(true);
            options.materialDebug = mode;
            return options;
        };
        Image image;

        // Unlit Texture: the texel without light in a shaded view.
        render({fixture.Instance("gray", 0, 0, 0)},
            debugView(EditorMaterialDebugMode::UnlitTexture), image, front);
        ok &= Check(Close(Projected(image, front, 0, 0, 0), 128, 128, 128, 1) &&
            renderer.Diagnostics().materialDebug == EditorMaterialDebugMode::UnlitTexture,
            "Unlit Texture shows texels without lighting");

        // Material IDs: equal shader + texture share a color, others differ.
        render({fixture.Instance("twomat", -2.5f, 0, 0), fixture.Instance("shared", 2.5f, 0, 0)},
            debugView(EditorMaterialDebugMode::MaterialIds), image, front);
        const Rgba redSurface = Projected(image, front, -2.0f, -0.5f, 0);
        const Rgba blueSurface = Projected(image, front, -3.0f, 0.5f, 0);
        const Rgba sharedSurface = Projected(image, front, 2.5f, 0, 0);
        const bool ids = Close(redSurface, sharedSurface.r, sharedSurface.g, sharedSurface.b, 1) &&
            !Close(redSurface, blueSurface.r, blueSurface.g, blueSurface.b, 20) &&
            !IsBackground(redSurface);
        ok &= Check(ids, "Material IDs color by shader and texture, not by object");
        if (!ids) { Report("red", redSurface); Report("blue", blueSurface); Report("shared", sharedSurface); }

        // UV Checker: neighboring UV cells alternate brightness.
        render({fixture.Instance("gray", 0, 0, 0)},
            debugView(EditorMaterialDebugMode::UvChecker), image, front);
        const Rgba cellA = Projected(image, front, -0.875f, 0.875f, 0);
        const Rgba cellB = Projected(image, front, -0.625f, 0.875f, 0);
        const int sumA = cellA.r + cellA.g + cellA.b, sumB = cellB.r + cellB.g + cellB.b;
        ok &= Check(std::abs(sumA - sumB) > 60, "UV Checker alternates per UV cell");
        if (std::abs(sumA - sumB) <= 60) { Report("cell a", cellA); Report("cell b", cellB); }

        // Alpha Mask: the cut half is shown black instead of discarded.
        render({fixture.Instance("cutout", 0, 0, 0)},
            debugView(EditorMaterialDebugMode::AlphaMask), image, front);
        const Rgba cut = Projected(image, front, -0.5f, 0, 0);
        const Rgba kept = Projected(image, front, 0.5f, 0, 0);
        ok &= Check(Close(cut, 0, 0, 0, 2) && Close(kept, 255, 255, 255, 2),
            "Alpha Mask shows alpha with the alpha test disabled");
        if (!Close(cut, 0, 0, 0, 2) || !Close(kept, 255, 255, 255, 2)) { Report("cut", cut); Report("kept", kept); }

        // Mip Level: a magnified quad samples level 0; a minified one does not.
        EditorRenderInstance tiny = fixture.Instance("mipquad", 0, 0, 0);
        tiny.transform.sx = tiny.transform.sy = tiny.transform.sz = 0.06f;
        render({fixture.Instance("mipquad", 0, 0, 0)},
            debugView(EditorMaterialDebugMode::MipLevel), image, front);
        const Rgba levelZero = Projected(image, front, 0, 0, 0);
        render({tiny}, debugView(EditorMaterialDebugMode::MipLevel), image, front);
        const Rgba minified = Projected(image, front, 0, 0, 0);
        ok &= Check(!Close(levelZero, minified.r, minified.g, minified.b, 20) &&
            !IsBackground(minified), "Mip Level distinguishes sampled levels");
        if (Close(levelZero, minified.r, minified.g, minified.b, 20)) { Report("level 0", levelZero); Report("minified", minified); }

        // Missing Textures and Unsupported Blender highlight their slots only.
        render({fixture.Instance("missing", -2.5f, 0, 0), fixture.Instance("gray", 0, 0, 0),
            fixture.Instance("wallmark", 2.5f, 0, 0)},
            debugView(EditorMaterialDebugMode::MissingTextures), image, front);
        const Rgba missing = Projected(image, front, -2.5f, 0, 0);
        const Rgba resolved = Projected(image, front, 0, 0, 0);
        ok &= Check(Close(missing, 230, 51, 204, 2) &&
            resolved.r == resolved.g && resolved.g == resolved.b,
            "Missing Textures marks missing texture slots, others gray");
        if (!Close(missing, 230, 51, 204, 2)) { Report("missing", missing); Report("resolved", resolved); }
        render({fixture.Instance("missing", -2.5f, 0, 0), fixture.Instance("gray", 0, 0, 0),
            fixture.Instance("wallmark", 2.5f, 0, 0)},
            debugView(EditorMaterialDebugMode::UnsupportedBlenders), image, front);
        const Rgba unsupported = Projected(image, front, 2.5f, 0, 0);
        const Rgba supported = Projected(image, front, 0, 0, 0);
        ok &= Check(Close(unsupported, 38, 204, 230, 2) && supported.r == supported.b,
            "Unsupported Blender marks unsupported blender classes, others gray");
        if (!Close(unsupported, 38, 204, 230, 2)) Report("unsupported", unsupported);

        // Debug views draw blended materials opaque: S_SET ADD shows its
        // texel instead of adding it to the background.
        render({fixture.Instance("additive", 0, 0, 0)},
            debugView(EditorMaterialDebugMode::UnlitTexture), image, front);
        ok &= Check(Close(Projected(image, front, 0, 0, 0), 255, 0, 0, 2),
            "Material Debug views draw blended materials opaque");

        // Solid clay ignores the mode, and it never reaches the diagnostics.
        EditorD3D11RenderOptions clay = debugView(EditorMaterialDebugMode::MaterialIds);
        clay.texturedPreview = false;
        render({fixture.Instance("gray", 0, 0, 0)}, clay, image, front);
        ok &= Check(renderer.Diagnostics().materialDebug == EditorMaterialDebugMode::Off,
            "Material Debug is inactive outside the textured preview");
    }

    // Color handling: texels and the target are UNORM end to end, as in the
    // build-1935 fixed-function pipeline; a mid-grey texel survives unlit
    // unchanged (an sRGB view or target would move it to about 55 or 188).
    {
        Image image;
        render({fixture.Instance("gray", 0, 0, 0)}, Textured(), image, front);
        const Rgba gray = Projected(image, front, 0, 0, 0);
        ok &= Check(Close(gray, 128, 128, 128, 1), "unlit texels pass through without color conversion");
        if (!Close(gray, 128, 128, 128, 1)) Report("unlit gray", gray);
    }

    // Directional response matches the CPU reference lighting model for a
    // camera-facing quad and an up-facing plate, in both lighting rigs.
    {
        const EditorViewportState above = View(0, 6, -9, 0, -28);
        for (EditorLightingRig rig : {EditorLightingRig::Studio, EditorLightingRig::LibraryPreview})
        {
            EditorD3D11RenderOptions lit = Textured(true);
            lit.studioLighting.rig = rig;
            Image facing, ground;
            render({fixture.Instance("gray", 0, 0, 0)}, lit, facing, front);
            render({fixture.Instance("ground", 0, 0, 2)}, lit, ground, above);
            const auto expected = [&](const EditorGeometryNormal& normal)
            {
                const auto sample = EvaluateEditorStudioLight(normal, {0, 0, -1}, false, 1.0f,
                    lit.studioLighting);
                return static_cast<int>(std::lround(128.0 * (std::min)(1.0f,
                    sample.ambient + sample.diffuse)));
            };
            const Rgba quad = Projected(facing, front, 0, 0, 0);
            const Rgba plate = Projected(ground, above, 0, 0, 4);
            const int quadExpected = expected({0, 0, -1});
            const int plateExpected = expected({0, 1, 0});
            const bool match = std::abs(quad.r - quadExpected) <= 3 &&
                std::abs(plate.r - plateExpected) <= 3;
            ok &= Check(match, rig == EditorLightingRig::Studio ?
                "studio lighting matches the CPU reference model" :
                "library preview lights match the CPU reference model");
            if (!match)
            {
                Report("facing quad", quad); Report("ground", plate);
                std::cerr << "  expected " << quadExpected << " and " << plateExpected << '\n';
            }
        }
    }

    // Smooth shading on a curved surface is a gradient, not facets: its
    // largest pixel step is well below that of flat shading of the arc.
    {
        const auto scan = [&](EditorSolidShadingMode mode, int& range)
        {
            Image image;
            EditorD3D11RenderOptions lit = Textured(true);
            lit.shadingMode = mode;
            render({fixture.Instance("arc", 0, 0, 2)}, lit, image, front);
            const auto left = ProjectEditorWorldPoint({-0.8f, 0, 1.4f}, MakeEditorRenderFrameContext(front));
            const auto right = ProjectEditorWorldPoint({0.8f, 0, 1.4f}, MakeEditorRenderFrameContext(front));
            const int y = static_cast<int>(left.screenY);
            int largestStep = 0, lowest = 255, highest = 0;
            for (int x = static_cast<int>(left.screenX); x < static_cast<int>(right.screenX); ++x)
            {
                const int value = image.At(x, y).r, next = image.At(x + 1, y).r;
                largestStep = (std::max)(largestStep, std::abs(next - value));
                lowest = (std::min)(lowest, value); highest = (std::max)(highest, value);
            }
            range = highest - lowest;
            return largestStep;
        };
        int smoothRange = 0, flatRange = 0;
        const int smoothStep = scan(EditorSolidShadingMode::SmoothSolid, smoothRange);
        const int flatStep = scan(EditorSolidShadingMode::Flat, flatRange);
        ok &= Check(smoothRange >= 15 && flatStep >= smoothStep + 3,
            "smooth corner normals shade a curved surface as a continuous gradient");
        if (!(smoothRange >= 15 && flatStep >= smoothStep + 3))
            std::cerr << "  smooth range " << smoothRange << " step " << smoothStep
                << ", flat range " << flatRange << " step " << flatStep << '\n';
    }

    // Studio lighting modulates the texture exactly as it does clay.
    {
        Image textured, clay;
        render({fixture.Instance("gray", 0, 0, 0)}, Textured(true), textured, front);
        EditorD3D11RenderOptions clayOptions = Textured(true);
        clayOptions.texturedPreview = false;
        render({fixture.Instance("gray", 0, 0, 0)}, clayOptions, clay, front);
        const Rgba t = Projected(textured, front, 0, 0, 0);
        const Rgba c = Projected(clay, front, 0, 0, 0);
        const int expected = static_cast<int>(std::lround(c.r * 128.0 / 138.0));
        ok &= Check(t.r > 0 && std::abs(t.r - expected) <= 3 && t.r == t.g && t.g == t.b,
            "shaded texels scale with the same light as clay");
        if (std::abs(t.r - expected) > 3) { Report("textured", t); Report("clay", c); }
    }

    // A block-compressed mip chain uploads as BC1.
    {
        Image image;
        render({fixture.Instance("dxt1", 0, 0, 0)}, Textured(), image, front);
        ok &= Check(Close(Projected(image, front, 0, 0, 0), 255, 0, 0) &&
            renderer.Diagnostics().textureUploadFailures == 0,
            "DXT1 with four mips samples red");
    }

    // Cutout shadows: alpha-tested casters keep their holes in the shadow map.
    {
        const EditorViewportState state = View(0, 6, -9, 0, -28);
        EditorD3D11RenderOptions factor = Textured(true);
        factor.shadingMode = EditorSolidShadingMode::SmoothSolidShadows;
        factor.shadows = true;
        factor.backfaceCulling = false;
        factor.debugMode = EditorShadingDebugMode::ShadowFactor;
        const auto shadowed = [](const Rgba& p)
        { return p.r < 100 && p.g < 100 && !IsBackground(p); };
        Image none, clear, opaque, half, hom;
        render({fixture.Instance("ground", 0, 0, 2)}, factor, none, state);
        const std::size_t groundCasters = renderer.Diagnostics().shadowCasters;
        render({fixture.Instance("ground", 0, 0, 2), fixture.Instance("plateclear", 0, 2, 2)},
            factor, clear, state);
        const std::size_t cutoutDraws = renderer.Diagnostics().shadowCutoutDraws;
        render({fixture.Instance("ground", 0, 0, 2), fixture.Instance("plateopaque", 0, 2, 2)},
            factor, opaque, state);
        const std::size_t plateCasters = renderer.Diagnostics().shadowCasters;
        // Its black edges would pass for shadow here, so count casters.
        render({fixture.Instance("ground", 0, 0, 2), fixture.Instance("homplate", 0, 2, 2)},
            factor, hom, state);
        ok &= Check(groundCasters >= 1 && plateCasters == groundCasters + 1 &&
            renderer.Diagnostics().shadowCasters == groundCasters &&
            renderer.Diagnostics().homOccluderInstances == 1,
            "a HOM occluder casts no shadow (xrLC never sees it)");
        render({fixture.Instance("ground", 0, 0, 2), fixture.Instance("platehalf", 0, 2, 2)},
            factor, half, state);
        const std::size_t base = Count(none, shadowed);
        const std::size_t fullyClipped = Count(clear, shadowed);
        const std::size_t solid = Count(opaque, shadowed);
        const std::size_t partial = Count(half, shadowed);
        ok &= Check(cutoutDraws >= 1, "alpha-tested casters use the cutout shadow shader");
        ok &= Check(fullyClipped <= base + 10 && solid > base + 300,
            "a fully transparent cutout casts no shadow; the same plate opaque does");
        ok &= Check(partial > base + 100 && partial + 100 < solid,
            "a half-cut plate casts about half the shadow");
        if (!(partial > base + 100 && partial + 100 < solid))
            std::cerr << "  shadow pixels: none " << base << " clear " << fullyClipped
                << " half " << partial << " opaque " << solid << '\n';
    }

    // Texture creation failure falls back without losing the frame.
    {
        EditorD3D11TestHooks hooks;
        hooks.failTextureCreation = true;
        renderer.SetTestHooks(hooks);
        renderer.ClearGeometryCache();
        EditorTextureWorkingSet fresh;
        fresh.Bind(&fixture.gameData);
        renderer.BindTextures(&fresh);
        EditorRenderScene scene;
        scene.Add(fixture.Instance("checker", 0, 0, 0));
        renderer.SetScene(scene);
        Image image;
        ok &= Check(Settle(renderer, fresh, front, Textured(), &image) &&
            renderer.Diagnostics().unsupportedTextureSlots == 1 &&
            Projected(image, front, 0, 0, 0).r > 110,
            "a refused texture draws the unsupported fallback");
        renderer.SetTestHooks({});
        renderer.BindTextures(&textures);
    }

    // GPU texture budget: the least recently drawn texture is evicted and
    // reloaded on demand.
    {
        EditorD3D11TestHooks hooks;
        hooks.maximumTextureBytes = 400;  // one 8x8 BGRA texture with its mips
        renderer.SetTestHooks(hooks);
        Image image;
        render({fixture.Instance("checker", -1.5f, 0, 0), fixture.Instance("opaquealpha", 1.5f, 0, 0)},
            Textured(), image, front);
        render({fixture.Instance("checker", -1.5f, 0, 0)}, Textured(), image, front);
        ok &= Check(renderer.Diagnostics().texturesResident == 1 &&
            renderer.Diagnostics().textureGpuBytes <= 400,
            "textures not drawn this frame are evicted beyond the budget");
        render({fixture.Instance("opaquealpha", 1.5f, 0, 0)}, Textured(), image, front);
        ok &= Check(Close(Projected(image, front, 1.5f, 0, 0), 255, 255, 0) &&
            renderer.Diagnostics().texturedSlots == 1,
            "an evicted texture reloads when drawn again");
        renderer.SetTestHooks({});
    }

    // Resize and full device re-creation keep the textured preview.
    {
        Image image;
        const EditorViewportState small = View(0, 0, -10, 0, 0, 200, 150);
        ok &= Check(renderer.Resize(200, 150, &reason) &&
            render({fixture.Instance("checker", 0, 0, 0)}, Textured(), image, small) &&
            Close(Projected(image, small, -0.5f, 0.5f, 0), 255, 0, 0),
            "resized targets keep textures");
        renderer.Shutdown();
        ok &= Check(textures.Statistics().resident == 0,
            "releasing the device forgets resident textures");
        ok &= Check(renderer.InitializeOffscreen(Width, Height, true, &reason),
            "renderer re-initializes");
        renderer.Bind(&fixture.registry, &fixture.cache);
        renderer.BindTextures(&textures);
        ok &= Check(render({fixture.Instance("checker", 0, 0, 0)}, Textured(), image, front) &&
            Close(Projected(image, front, -0.5f, 0.5f, 0), 255, 0, 0),
            "textures reload after device re-creation");
    }

    // A different game-data root replaces every material and texture.
    {
        Image image;
        fixture.gameData.Configure(fixture.root / "gamedata2");
        ok &= Check(render({fixture.Instance("checker", 0, 0, 0)}, Textured(), image, front) &&
            Close(Projected(image, front, -0.5f, 0.5f, 0), 255, 255, 255),
            "reconfiguring the root reloads textures from the new root");
        fixture.gameData.Clear();
        ok &= Check(render({fixture.Instance("checker", 0, 0, 0)}, Textured(), image, front) &&
            Close(Projected(image, front, -0.5f, 0.5f, 0), 138, 138, 138) &&
            renderer.Diagnostics().claySlots == 1,
            "without a game-data root textured slots draw as clay");
        renderer.BindTextures(nullptr);
        ok &= Check(render({fixture.Instance("checker", 0, 0, 0)}, Textured(), image, front) &&
            Close(Projected(image, front, -0.5f, 0.5f, 0), 138, 138, 138),
            "without a texture source textured slots draw as clay");
    }
    renderer.Shutdown();
    return ok;
}

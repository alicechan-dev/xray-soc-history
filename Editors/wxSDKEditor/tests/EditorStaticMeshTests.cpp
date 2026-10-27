#include "editor_assets/EditorObjectLibraryLoader.h"
#include "editor_assets/EditorOgfModel.h"
#include "editor_assets/EditorStaticMeshDecoder.h"
#include "editor_model/EditorTreeModel.h"
#include "editor_model/EditorTreeSnapshot.h"
#include "editor_render/EditorGeometryDecodeWorker.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderAssetWorkingSet.h"
#include "editor_render/EditorRenderBatch.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorRenderProjection.h"
#include "editor_render/EditorSolidShading.h"
#include "editor_render/EditorStaticMeshPicking.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_scene/EditorHistoricalSceneDocument.h"
#include "editor_render/EditorSoftwareWireframeRenderer.h"
#include "editor_view/EditorCameraFraming.h"
#include "editor_view/EditorViewportController.h"

#include "EditorTestObjectFiles.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <thread>
#include <vector>

namespace
{
using editor_test_objects::Bytes;
using editor_test_objects::MeshSpec;
using editor_test_objects::BuildObject;
using editor_test_objects::Write;

int Check(bool condition, const char* message)
{
    if (condition) return 0;
    std::cerr << "Static geometry test failed: " << message << '\n';
    return 1;
}

EditorRenderObjectAsset Asset(const char* id, const char* file,
    const std::vector<MeshSpec>& specs)
{
    EditorRenderObjectAsset asset;
    asset.assetId = id;
    asset.sourceRelativeFile = file;
    asset.objectKind = EditorObjectKind::Static;
    asset.readiness = EditorRenderAssetReadiness::StaticGeometryDecodeCandidate;
    asset.meshCount = specs.size();
    for (const auto& spec : specs)
    {
        asset.totalVertices += spec.positions.size();
        asset.totalTriangles += spec.triangles.size();
    }
    return asset;
}

EditorWireframeCamera Camera()
{
    EditorWireframeCamera camera;
    camera.y = 0.0f;
    camera.viewportWidth = 800;
    camera.viewportHeight = 600;
    return camera;
}

EditorRenderInstance Instance(const EditorRenderObjectAsset& asset)
{
    EditorRenderInstance instance;
    instance.assetId = asset.assetId;
    instance.objectBounds = asset.bounds;
    instance.readiness = asset.readiness;
    instance.fallback = false;
    return instance;
}

EditorStaticGeometryDecodeStatus DecodeOgf(const Bytes& bytes, EditorStaticAssetGeometry& geometry,
    std::string* reason = nullptr)
{
    return DecodeEditorOgfModel(bytes.data(), bytes.size(), geometry, reason);
}

// Spawn-point game models (gamedata\meshes\*.ogf): decoding, the registry's
// path guard and the historical scene placement.  `registry` already holds
// Object Library assets, which must survive.
int RunGameModelTests(const std::filesystem::path& root, EditorRenderAssetRegistry& registry)
{
    using editor_test_objects::OgfChildSpec;
    using editor_test_objects::BuildOgfModel;
    int failures = 0;
    OgfChildSpec body;
    body.texture = "act\\act_trader";
    body.shader = "models\\model";
    body.positions = {{0.0f, 0.0f, 0.0f}, {0.0f, 2.0f, 0.0f}, {1.0f, 0.0f, 0.0f}};
    body.uvs = {{0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 1.0f}};
    body.triangles = {{0, 1, 2}};
    OgfChildSpec head;
    head.texture = "act\\act_head";
    head.shader = "models\\model_alpha";
    head.positions = {{-1.0f, 2.0f, -1.0f}, {-1.0f, 3.0f, -1.0f}, {1.0f, 3.0f, 1.0f}, {1.0f, 2.0f, 1.0f}};
    head.uvs = {{0.25f, 0.75f}, {0.25f, 0.25f}, {0.75f, 0.25f}, {0.75f, 0.75f}};
    head.triangles = {{0, 1, 2}, {0, 2, 3}};
    head.twoLink = true;
    const Bytes model = BuildOgfModel({body, head});

    EditorOgfSummary summary;
    failures += Check(ReadEditorOgfSummary(model.data(), model.size(), summary) && summary.supported &&
        summary.formatVersion == 4 && summary.type == 10 && summary.children == 2 &&
        summary.vertices == 7 && summary.triangles == 3 && summary.bounds.valid &&
        summary.bounds.minX == -1.0f && summary.bounds.maxY == 3.0f,
        "OGF summary reads the header bounds and child counts");
    EditorStaticAssetGeometry geometry;
    std::string reason;
    failures += Check(DecodeOgf(model, geometry, &reason) == EditorStaticGeometryDecodeStatus::Decoded &&
        geometry.meshes.size() == 2 && geometry.surfaces.size() == 2 && geometry.totalTriangles == 3 &&
        geometry.totalVertices == 7, "OGF children decode into one mesh each");
    if (geometry.meshes.size() == 2 && geometry.surfaces.size() == 2)
    {
        const auto& first = geometry.meshes[0];
        const auto& second = geometry.meshes[1];
        failures += Check(geometry.surfaces[0].texture == "act\\act_trader" &&
            geometry.surfaces[0].shader == "models\\model" &&
            geometry.surfaces[1].texture == "act\\act_head" &&
            geometry.surfaces[1].shader == "models\\model_alpha",
            "each OGF child is a surface with its texture and engine shader");
        failures += Check(first.buffer.positions.size() == 3 && first.buffer.positions[1].y == 2.0f &&
            first.buffer.renderVertices[2].uv.u == 1.0f && first.buffer.renderVertices[2].uv.v == 1.0f &&
            first.buffer.normals[0].y == 1.0f, "1-link vertices read P, N and UV");
        failures += Check(second.buffer.positions.size() == 4 && second.buffer.positions[0].x == -1.0f &&
            second.buffer.positions[2].z == 1.0f && second.buffer.renderVertices[1].uv.u == 0.25f &&
            second.buffer.renderVertices[1].uv.v == 0.25f,
            "2-link vertices skip the two bone indices and the weight");
        failures += Check(first.buffer.triangles.size() == 1 && first.buffer.triangles[0].a == 0 &&
            first.buffer.triangles[0].b == 1 && first.buffer.triangles[0].c == 2 &&
            second.buffer.triangles.size() == 2 && second.buffer.triangles[1].c == 3 &&
            first.faceSurfaces == std::vector<std::uint32_t>{0} &&
            second.faceSurfaces == std::vector<std::uint32_t>{1, 1} &&
            second.buffer.cornerUvs.size() == 6 && second.uvStatus == EditorMeshUvStatus::Available,
            "OGF triangles keep their order, surface and corner UVs");
    }
    {
        const Bytes animated = BuildOgfModel({body}, 3);
        failures += Check(DecodeOgf(animated, geometry) == EditorStaticGeometryDecodeStatus::Decoded,
            "MT_SKELETON_ANIM models decode at the bind pose");
    }
    {
        Bytes truncated = model;
        truncated.pop_back();
        Bytes oldVersion = model;
        oldVersion[8] = 3;  // OGF_HEADER format version
        Bytes normal = model;
        normal[9] = 0;      // MT_NORMAL
        OgfChildSpec badIndex = body;
        badIndex.triangles = {{0, 1, 3}};
        Bytes compressed = model;
        compressed[3] |= 0x80;  // CFS_CompressMark on OGF_HEADER
        EditorStaticAssetGeometry untouched;
        untouched.assetId = "keep";
        failures += Check(DecodeOgf(truncated, untouched) == EditorStaticGeometryDecodeStatus::Malformed &&
            DecodeOgf(oldVersion, untouched) == EditorStaticGeometryDecodeStatus::Malformed &&
            DecodeOgf(normal, untouched) == EditorStaticGeometryDecodeStatus::Unsupported &&
            DecodeOgf(BuildOgfModel({badIndex}), untouched) == EditorStaticGeometryDecodeStatus::Malformed &&
            DecodeOgf(compressed, untouched) == EditorStaticGeometryDecodeStatus::Malformed &&
            DecodeOgf(BuildOgfModel({}), untouched) == EditorStaticGeometryDecodeStatus::Malformed &&
            untouched.assetId == "keep" && untouched.meshes.empty(),
            "malformed or unsupported OGF files are refused without output");
    }

    // Registry: names under the meshes folder only, supported models only.
    const auto meshes = root / "gamedata" / "meshes";
    failures += Check(Write(meshes / "actors" / "trader.ogf", model) &&
        Write(meshes / "broken.ogf", Bytes{1, 2, 3}) &&
        Write(root / "gamedata" / "outside.ogf", model) &&
        Write(root / "gamedata" / "meshes_extra" / "trader.ogf", model), "write game model fixtures");
    const std::size_t generation = registry.Generation();
    const std::size_t registered = registry.SetGameModels(meshes, {"Actors\\Trader", "actors\\trader",
        "missing", "broken", "..\\outside", "..\\meshes_extra\\trader",
        (root / "gamedata" / "outside").string(), ""});
    const EditorRenderObjectAsset* trader = registry.Find(EditorGameModelAssetId("ACTORS\\trader"));
    failures += Check(registered == 1 && trader && trader->source == EditorRenderAssetSource::GameModel &&
        trader->assetId == "ogf:actors\\trader" && trader->bounds.valid && trader->totalTriangles == 3 &&
        trader->readiness == EditorRenderAssetReadiness::StaticGeometryDecodeCandidate &&
        registry.Find("triangle") && registry.Generation() != generation,
        "registry adds supported game models and keeps Object Library assets");
    failures += Check(!registry.Find(EditorGameModelAssetId("broken")) &&
        !registry.Find(EditorGameModelAssetId("..\\outside")) &&
        !registry.Find(EditorGameModelAssetId("..\\meshes_extra\\trader")),
        "registry skips unreadable models and names outside the meshes folder");
    const std::size_t sameGeneration = registry.Generation();
    failures += Check(registry.SetGameModels(meshes, {"actors\\trader"}) == 1 &&
        registry.Generation() == sameGeneration, "an unchanged model set keeps the generation");
    if (trader)
    {
        EditorStaticAssetGeometry decoded;
        failures += Check(EditorStaticMeshDecoder().Decode(root / "unused-library", *trader, decoded, &reason) ==
            EditorStaticGeometryDecodeStatus::Decoded && decoded.totalTriangles == 3 &&
            decoded.assetId == trader->assetId, "the static mesh decoder reads game models from their root");
    }

    // Historical scene: a spawn point draws its registered model at its transform.
    EditorSceneManifest manifest;
    manifest.hasVersion = true;
    manifest.version = 5;
    manifest.sourceFile = "fixture.level";
    const auto spawn = [](std::uint32_t index, const char* name, const char* visual)
    {
        EditorSceneObjectRecord object;
        object.recordIndex = index;
        object.sourceOffset = 100 * index;
        object.hasClassId = true;
        object.classId = 6;  // OBJCLASS_SPAWNPOINT
        object.hasName = true;
        object.name = name;
        object.hasTransform = true;
        object.position = {5.0f, 0.0f, -2.0f};
        object.scale = {1.0f, 1.0f, 1.0f};
        object.bodyDecode.status = EditorHistoricalObjectDecodeStatus::Partial;
        object.bodyDecode.hasSpawnPoint = true;
        object.bodyDecode.spawnPoint.hasVisualCandidate = visual != nullptr;
        if (visual) object.bodyDecode.spawnPoint.visualCandidate = visual;
        return object;
    };
    manifest.objects.push_back(spawn(1, "trader", "actors\\Trader"));
    manifest.objects.push_back(spawn(2, "trader_copy", "actors\\trader"));
    manifest.objects.push_back(spawn(3, "graph_point", "not_a_model"));
    manifest.objects.push_back(spawn(4, "zone", nullptr));
    EditorHistoricalSceneDocument document;
    failures += Check(document.BuildFromManifest(std::move(manifest), &reason), "spawn scene document");
    const std::vector<std::string> names = CollectEditorSpawnVisualNames(document);
    failures += Check(names == std::vector<std::string>{"actors\\Trader", "actors\\trader", "not_a_model"},
        "spawn visual names are collected once each");
    const EditorRenderScene scene = BuildHistoricalRenderScene(document, registry);
    std::size_t placed = 0, fallbacks = 0;
    for (const EditorRenderInstance& instance : scene.Instances())
    {
        if (instance.assetId == "ogf:actors\\trader" && !instance.fallback &&
            instance.objectBounds.valid && instance.transform.x == 5.0f)
            ++placed;
        if (instance.assetId.empty() && instance.fallback) ++fallbacks;
    }
    failures += Check(scene.Instances().size() == 4 && placed == 2 && fallbacks == 2,
        "spawn points with a registered model draw it; the others stay markers");

    failures += Check(registry.SetGameModels({}, {"actors\\trader"}) == 0 &&
        !registry.Find(EditorGameModelAssetId("actors\\trader")) && registry.Find("triangle"),
        "clearing the meshes root removes only the game models");
    return failures;
}
}

int RunEditorStaticMeshTests()
{
    int failures = 0;
    const auto unique = std::chrono::high_resolution_clock::now()
        .time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
        ("xr-wx-static-geometry-" + std::to_string(unique));
    const MeshSpec triangle{{{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}}, {{0, 1, 2}}};
    const MeshSpec second{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {{2, 1, 0}}};
    const MeshSpec quad{{{-2, -2, 0}, {2, -2, 0}, {2, 2, 0}, {-2, 2, 0}},
        {{0, 1, 2}, {0, 2, 3}}};
    const MeshSpec nearCross{{{-0.2f, -0.2f, -0.1f},
        {0.2f, -0.2f, 0.1f}, {0.0f, 0.2f, 0.1f}}, {{0, 1, 2}}};
    const MeshSpec reversed{{{-1, -1, 0}, {1, -1, 0}, {0, 1, 0}},
        {{0, 2, 1}}};
    Write(root / "triangle.object", BuildObject({triangle}));
    Write(root / "multiple.object", BuildObject({triangle, second}));
    Write(root / "quad.object", BuildObject({quad}));
    Write(root / "near.object", BuildObject({nearCross}));
    Write(root / "reversed.object", BuildObject({reversed}));
    Write(root / "skeletal.object", BuildObject({triangle}, true));

    EditorStaticMeshDecoder decoder;
    EditorStaticAssetGeometry geometry;
    std::string reason;
    auto triangleAsset = Asset("triangle", "triangle.object", {triangle});
    failures += Check(decoder.Decode(root, triangleAsset, geometry, &reason) ==
        EditorStaticGeometryDecodeStatus::Decoded, "one triangle decodes");
    failures += Check(geometry.meshes.size() == 1 &&
        geometry.meshes[0].buffer.positions[1].x == 1.0f &&
        geometry.meshes[0].buffer.triangles[0].a == 0 &&
        geometry.meshes[0].buffer.triangles[0].b == 1 &&
        geometry.meshes[0].buffer.triangles[0].c == 2,
        "positions, direct indices, and winding are exact");
    failures += Check(geometry.normalsGeneratedMeshes == 1 &&
        geometry.meshes[0].buffer.normalStatus ==
            EditorGeometryNormalStatus::NormalsGenerated &&
        geometry.meshes[0].buffer.renderVertices.size() == 3 &&
        geometry.meshes[0].buffer.renderVertices[0].normal.z > 0.99f,
        "single triangle receives deterministic generated corner normals");
    EditorGeometryBuffer flatQuad;
    flatQuad.positions = {{0,0,0},{1,0,0},{1,1,0},{0,1,0}};
    flatQuad.triangles = {{0,1,2},{0,2,3}};
    failures += Check(GenerateEditorGeometryNormals(flatQuad) &&
        flatQuad.normals.size() == 4 && flatQuad.normals[2].z > 0.99f,
        "flat quad shares a stable area-weighted normal");
    EditorGeometryBuffer degenerate;
    degenerate.positions = {{0,0,0},{1,0,0},{2,0,0}};
    degenerate.triangles = {{0,1,2}};
    std::size_t ignored = 0;
    failures += Check(!GenerateEditorGeometryNormals(degenerate, &ignored) &&
        ignored == 1 && degenerate.normalStatus ==
            EditorGeometryNormalStatus::NormalGenerationFailed,
        "zero-area-only geometry fails normals safely");
    EditorGeometryBuffer invalidNormals;
    invalidNormals.positions = {{0,0,0}};
    invalidNormals.triangles = {{0,1,2}};
    failures += Check(!GenerateEditorGeometryNormals(invalidNormals),
        "normal generation rejects invalid indices");
    EditorGeometryBuffer crease;
    crease.positions={{0,0,0},{1,0,0},{0,1,0},{0,0,1}};
    crease.triangles={{0,1,2},{0,3,1}};
    failures += Check(GenerateEditorGeometryCornerNormals(crease,{1,2},true)&&
        crease.renderVertices.size()==6,
        "incompatible smoothing masks split shared hard-edge corners");
    EditorGeometryBuffer smoothCrease=crease;
    smoothCrease.renderVertices.clear();smoothCrease.renderTriangles.clear();
    failures += Check(GenerateEditorGeometryCornerNormals(smoothCrease,{1,1},true)&&
        smoothCrease.renderVertices.size()==4,
        "shared smoothing mask interpolates compatible corners");
    EditorGeometryBuffer zeroMask=crease;
    zeroMask.renderVertices.clear();zeroMask.renderTriangles.clear();
    failures += Check(GenerateEditorGeometryCornerNormals(zeroMask,{0,0},true)&&
        zeroMask.renderVertices.size()==6,
        "zero smoothing mask remains face-hard as build-1935 defines");
    EditorGeometryBuffer legacySmooth=crease;
    legacySmooth.renderVertices.clear();legacySmooth.renderTriangles.clear();
    failures += Check(GenerateEditorGeometryCornerNormals(legacySmooth,
        {0xffffffffu,0xffffffffu},false)&&legacySmooth.renderVertices.size()==4,
        "legacy all-smooth group follows build-1935 semantics");
    EditorGeometryBuffer deterministic=crease;
    deterministic.renderVertices.clear();deterministic.renderTriangles.clear();
    GenerateEditorGeometryCornerNormals(deterministic,{1,2},true);
    failures += Check(deterministic.renderVertices.size()==crease.renderVertices.size()&&
        deterministic.renderTriangles.size()==crease.renderTriangles.size()&&
        deterministic.renderVertices[0].normal.z==crease.renderVertices[0].normal.z,
        "corner-normal splitting is deterministic");

    std::array<float,9> normalMatrix{};
    EditorTransform normalTransform;
    EditorGeometryNormal transformedNormal;
    failures += Check(ComputeEditorNormalMatrix(normalTransform,normalMatrix)&&
        TransformEditorNormal(normalMatrix,{0,1,0},transformedNormal)&&
        transformedNormal.y>0.999f,"identity normal matrix preserves normals");
    // Fmatrix::setHPB(h = 90 degrees): local +Z turns to world -X.
    normalTransform.yaw=1.57079632679f;
    failures += Check(ComputeEditorNormalMatrix(normalTransform,normalMatrix)&&
        TransformEditorNormal(normalMatrix,{0,0,1},transformedNormal)&&
        transformedNormal.x<-0.999f,"rotation normal matrix rotates normals");

    // Object rotation follows build-1935 CCustomObject: setHPB(yaw, pitch,
    // roll) after the scale.  Single-axis cases from Fmatrix::setHPB, and a
    // tree whose compiled OGF_TREEDEF2 xform in l01_escape's level
    // (1.015 0 -0.251 / 0 1.046 0 / 0.251 0 1.015) matches its scene
    // record (yaw -0.243, scale 1.046).
    {
        const auto near=[](const std::array<float,9>& b,std::array<float,9> expected)
        {
            for(int i=0;i<9;++i) if(std::fabs(b[i]-expected[i])>0.002f) return false;
            return true;
        };
        const float half=1.57079632679f;
        EditorTransform t;
        t.yaw=half;
        failures += Check(near(ComputeEditorTransformBasis(t),{0,0,1, 0,1,0, -1,0,0}),
            "yaw turns local +X toward world +Z");
        t=EditorTransform{}; t.pitch=half;
        failures += Check(near(ComputeEditorTransformBasis(t),{1,0,0, 0,0,-1, 0,1,0}),
            "pitch turns local +Y toward world -Z");
        t=EditorTransform{}; t.roll=half;
        failures += Check(near(ComputeEditorTransformBasis(t),{0,-1,0, 1,0,0, 0,0,1}),
            "roll turns local +X toward world -Y");
        t=EditorTransform{}; t.yaw=-0.243f; t.sx=t.sy=t.sz=1.046f;
        failures += Check(near(ComputeEditorTransformBasis(t),
            {1.015f,0,-0.2517f, 0,1.046f,0, 0.2517f,0,1.015f}),
            "a scene transform matches the compiled game level's matrix for it");
        t.x=332.69f;
        const auto world=ComputeEditorWorldMatrix(t);
        failures += Check(world[2]<-0.25f&&world[8]>0.25f&&world[12]==332.69f&&world[15]==1.0f,
            "the instance world matrix uses the same basis");
    }
    normalTransform={};normalTransform.sx=2.0f;
    failures += Check(ComputeEditorNormalMatrix(normalTransform,normalMatrix)&&
        TransformEditorNormal(normalMatrix,{0.7071067f,0.7071067f,0},transformedNormal)&&
        transformedNormal.y>transformedNormal.x,
        "inverse-transpose handles nonuniform scale");
    normalTransform.sx=-1.0f;
    failures += Check(ComputeEditorNormalMatrix(normalTransform,normalMatrix)&&
        TransformEditorNormal(normalMatrix,{1,0,0},transformedNormal)&&
        transformedNormal.x< -0.999f,"normal matrix supports negative scale");
    normalTransform.sx=0.0f;
    failures += Check(!ComputeEditorNormalMatrix(normalTransform,normalMatrix),
        "singular transform is rejected");

    EditorStudioLightingSettings studio;
    EditorGeometryNormal toward{-studio.keyDirection.x,-studio.keyDirection.y,
        -studio.keyDirection.z};
    const auto lit=EvaluateEditorStudioLight(toward,{0,0,1},false,1.0f,studio);
    const auto away=EvaluateEditorStudioLight(studio.keyDirection,{0,0,1},false,1.0f,studio);
    const auto up=EvaluateEditorStudioLight({0,1,0},{0,0,1},false,1.0f,studio);
    const auto down=EvaluateEditorStudioLight({0,-1,0},{0,0,1},false,1.0f,studio);
    failures += Check(lit.diffuse>away.diffuse&&up.ambient>down.ambient,
        "studio key and hemisphere distinguish toward/away and sky/ground");
    EditorStudioLightingSettings matte=studio;matte.specularEnabled=false;
    const auto keyFacing=EvaluateEditorStudioLight(toward,{0,0,1},false,1.0f,matte);
    const float keyLight=keyFacing.ambient+keyFacing.diffuse;
    failures += Check(keyLight>0.9f&&keyLight<=1.0001f,
        "a surface facing the studio key reaches, but never exceeds, unlit brightness");
    bool neverAboveUnlit=true;
    for(int i=0;i<64;++i)
    {
        const float a=static_cast<float>(i)*0.3f,b=static_cast<float>(i)*0.7f;
        const EditorGeometryNormal n{std::cos(a)*std::cos(b),std::sin(b),std::sin(a)*std::cos(b)};
        const auto s=EvaluateEditorStudioLight(n,{0,0,1},false,1.0f,matte);
        neverAboveUnlit=neverAboveUnlit&&s.ambient+s.diffuse<=1.0001f;
    }
    failures += Check(neverAboveUnlit,"normalized studio light never exceeds 1");
    const auto shadowedKey=EvaluateEditorStudioLight(toward,{0,0,1},false,0.0f,matte);
    failures += Check(shadowedKey.diffuse==0.0f&&shadowedKey.ambient>0.3f,
        "shadow removes the key light only");
    EditorStudioLightingSettings libraryRig=studio;
    libraryRig.rig=EditorLightingRig::LibraryPreview;
    const EditorGeometryNormal towardLibraryKey{-EditorLibraryKeyDirection.x,
        -EditorLibraryKeyDirection.y,-EditorLibraryKeyDirection.z};
    const auto libraryKey=EvaluateEditorStudioLight(towardLibraryKey,{0,0,1},false,1.0f,libraryRig);
    const auto libraryAway=EvaluateEditorStudioLight({0,0,1},{0,0,1},false,1.0f,libraryRig);
    const auto libraryDown=EvaluateEditorStudioLight({0,-1,0},{0,0,1},false,1.0f,libraryRig);
    failures += Check(libraryKey.diffuse>0.999f&&libraryKey.ambient==0.0f&&
        libraryKey.specular==0.0f&&libraryDown.diffuse==0.0f&&
        libraryAway.diffuse<libraryKey.diffuse,
        "library preview lights: key at 1.0 clamps, no ambient, unlit from below");
    float azimuth=0.0f,elevation=0.0f;
    EditorLightAnglesFromDirection(studio.keyDirection,azimuth,elevation);
    const auto roundTrip=EditorLightDirectionFromAngles(azimuth,elevation);
    failures += Check(std::abs(elevation-35.264f)<0.01f&&
        std::abs(roundTrip.x-studio.keyDirection.x)<1e-4f&&
        std::abs(roundTrip.y-studio.keyDirection.y)<1e-4f&&
        std::abs(roundTrip.z-studio.keyDirection.z)<1e-4f,
        "light angles round-trip the default (1,-1,1) key direction");
    EditorStudioLightingSettings noSpecular=studio;noSpecular.specularEnabled=false;
    failures += Check(EvaluateEditorStudioLight(toward,toward,false,1.0f,
        noSpecular).specular==0.0f,"studio specular toggle disables highlight");
    const auto selectedLit=EvaluateEditorStudioLight(toward,{0,0,1},true,1.0f,studio);
    const auto selectedAway=EvaluateEditorStudioLight(studio.keyDirection,
        {0,0,1},true,1.0f,studio);
    failures += Check(selectedLit.red-selectedAway.red>0.05f&&
        selectedLit.red>selectedLit.green,
        "selected tint remains orange while preserving a light gradient");
    auto multipleAsset = Asset("multiple", "multiple.object", {triangle, second});
    failures += Check(decoder.Decode(root, multipleAsset, geometry, &reason) ==
        EditorStaticGeometryDecodeStatus::Decoded && geometry.meshes.size() == 2 &&
        geometry.totalTriangles == 2, "multiple meshes decode deterministically");

    MeshSpec invalid = triangle; invalid.triangles[0].c = 7;
    Write(root / "invalid.object", BuildObject({invalid}));
    auto invalidAsset = Asset("invalid", "invalid.object", {invalid});
    geometry.assetId = "atomic-sentinel";
    failures += Check(decoder.Decode(root, invalidAsset, geometry, &reason) ==
        EditorStaticGeometryDecodeStatus::Malformed &&
        geometry.assetId == "atomic-sentinel", "out-of-range index fails atomically");
    Bytes truncated = BuildObject({triangle}); truncated.resize(truncated.size() - 5);
    Write(root / "truncated.object", truncated);
    auto truncatedAsset = Asset("truncated", "truncated.object", {triangle});
    failures += Check(decoder.Decode(root, truncatedAsset, geometry, &reason) ==
        EditorStaticGeometryDecodeStatus::Malformed, "truncated face or vertex data fails");
    EditorStaticMeshDecoderLimits tiny; tiny.maximumVerticesPerMesh = 2;
    failures += Check(EditorStaticMeshDecoder(tiny).Decode(root, triangleAsset,
        geometry, &reason) == EditorStaticGeometryDecodeStatus::Malformed,
        "excessive vertex count is bounded");
    MeshSpec nonFinite = triangle;
    nonFinite.positions[0].x = std::numeric_limits<float>::quiet_NaN();
    Write(root / "nonfinite.object", BuildObject({nonFinite}));
    auto nonFiniteAsset = Asset("nonfinite", "nonfinite.object", {nonFinite});
    failures += Check(decoder.Decode(root, nonFiniteAsset, geometry, &reason) ==
        EditorStaticGeometryDecodeStatus::Malformed, "non-finite position fails");
    MeshSpec empty;
    Write(root / "empty.object", BuildObject({empty}));
    auto emptyAsset = Asset("empty", "empty.object", {empty});
    failures += Check(decoder.Decode(root, emptyAsset, geometry, &reason) ==
        EditorStaticGeometryDecodeStatus::Malformed, "empty mesh fails");

    EditorObjectLibrary library;
    EditorObjectLibraryLoadStatistics load;
    failures += Check(EditorObjectLibraryLoader().Load(root, library, load, &reason),
        "synthetic Object Library loads");
    EditorRenderAssetRegistry registry;
    failures += Check(registry.Build(library, &reason), "synthetic registry builds");
    EditorRenderGeometryCache cache;
    cache.Bind(library.Root(), &registry);
    auto* registeredTriangle = registry.Find("triangle");
    failures += Check(registeredTriangle != nullptr, "triangle registry entry exists");
    const auto* first = cache.Request(*registeredTriangle, &reason);
    const auto* secondRequest = cache.Request(*registeredTriangle, &reason);
    failures += Check(first && first == secondRequest &&
        cache.Statistics().decoded == 1 && cache.Statistics().hits == 1 &&
        registeredTriangle->readiness == EditorRenderAssetReadiness::StaticGeometryDecoded,
        "cache decodes once and transitions readiness");

    {
        // Background decode: the worker decodes copies; the owning thread
        // stores results with the same bookkeeping as a synchronous Request.
        EditorRenderAssetRegistry workerRegistry;
        workerRegistry.Build(library, &reason);
        EditorRenderGeometryCache workerCache;
        workerCache.Bind(library.Root(), &workerRegistry);
        EditorGeometryDecodeWorker worker;
        const auto* quadAsset = workerRegistry.Find("quad");
        const auto* skinnedAsset = workerRegistry.Find("skeletal");
        worker.Submit(7, workerCache.Root(), *quadAsset, workerCache.DecoderLimits());
        worker.Submit(7, workerCache.Root(), *skinnedAsset, workerCache.DecoderLimits());
        std::vector<EditorGeometryDecodeResult> finished;
        for (int wait = 0; wait < 500 && finished.size() < 2; ++wait)
        {
            for (auto& result : worker.Collect()) finished.push_back(std::move(result));
            if (finished.size() < 2) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        bool storedQuad = false, rejectedSkinned = false;
        for (auto& result : finished)
        {
            const auto* stored = workerCache.Store(result.asset, result.status,
                std::move(result.geometry), std::move(result.reason), &reason);
            if (result.asset.assetId == "quad")
                storedQuad = stored && stored->totalTriangles == 2 &&
                    workerRegistry.Find("quad")->readiness ==
                        EditorRenderAssetReadiness::StaticGeometryDecoded;
            if (result.asset.assetId == "skeletal") rejectedSkinned = stored == nullptr;
        }
        failures += Check(finished.size() == 2 && storedQuad && rejectedSkinned &&
            worker.InFlight() == 0 && workerCache.Find("quad") &&
            workerCache.Statistics().decoded == 1,
            "worker decodes off-thread and Store matches Request bookkeeping");
        failures += Check(workerCache.Store(*quadAsset,
                EditorStaticGeometryDecodeStatus::Decoded, {}, {}, &reason) ==
                workerCache.Find("quad") && workerCache.Statistics().hits == 1,
            "storing an already cached asset keeps the first result");
        worker.Submit(8, workerCache.Root(), *quadAsset, workerCache.DecoderLimits());
        worker.Cancel(9);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        failures += Check(worker.Collect().empty() && worker.InFlight() == 0,
            "cancelled generations never return results");
        worker.Stop();
        worker.Submit(10, workerCache.Root(), *quadAsset, workerCache.DecoderLimits());
        failures += Check(worker.InFlight() == 0 && worker.Collect().empty(),
            "a stopped worker accepts no work");
    }

    EditorTreeModel model;
    auto& modelRoot = model.CreateRoot("Scene");
    model.AddChild(modelRoot, "node", "object", EditorItemKind::Object);
    std::string before, after;
    SerializeEditorTreeSnapshot(model, before, &reason);
    cache.Request(*registeredTriangle, &reason);
    SerializeEditorTreeSnapshot(model, after, &reason);
    failures += Check(before == after, "geometry cache does not mutate document");

    EditorRenderScene scene;
    EditorRenderInstance instance = Instance(*registeredTriangle);
    instance.selected = true;
    scene.Add(instance);
    EditorRenderInstance duplicateInstance = instance;
    duplicateInstance.selected = false;
    duplicateInstance.transform.x = 2.0f;
    scene.Add(duplicateInstance);
    EditorRenderInstance missingWorkingSetInstance;
    missingWorkingSetInstance.assetId = "not-in-library";
    scene.Add(missingWorkingSetInstance);
    EditorRenderAssetWorkingSet workingSet;
    workingSet.Rebuild(scene, registry);
    failures += Check(workingSet.Statistics().uniqueAssets == 2 &&
        workingSet.Statistics().referencedInstances == 3 &&
        workingSet.Statistics().staticAssets == 1 &&
        workingSet.Statistics().missingAssets == 1 &&
        workingSet.Entries()[0].assetId == "triangle" &&
        workingSet.Entries()[0].instanceCount == 2 &&
        workingSet.Entries()[0].selected,
        "active-scene working set deduplicates assets and prioritizes selection");
    scene = {};
    scene.Add(instance);
    EditorSoftwareWireframeRenderer renderer;
    auto frame = renderer.Render(scene, registry, cache, Camera(), false);
    failures += Check(frame.validCamera && frame.statistics.trianglesSubmitted == 1 &&
        frame.lines.size() == 3 && frame.lines[0].selected,
        "triangle emits three selected semantic segments");
    EditorViewportState pickState;
    pickState.width=800;pickState.height=600;pickState.camera.y=0.0f;
    instance.logicalPath="triangle-node";
    EditorRenderScene pickScene;pickScene.Add(instance);
    const EditorStaticMeshPickResult centerPick=PickEditorStaticMesh(
        pickScene,cache,pickState,400.0f,300.0f);
    const EditorStaticMeshPickResult emptyPick=PickEditorStaticMesh(
        pickScene,cache,pickState,799.0f,0.0f);
    failures += Check(centerPick.hit&&centerPick.logicalPath=="triangle-node"&&
        centerPick.assetId=="triangle"&&!emptyPick.hit,
        "solid static mesh picking returns the nearest triangle object");
    const EditorWireframeCameraBasis zeroYawBasis =
        ComputeEditorWireframeCameraBasis(Camera());
    failures += Check(zeroYawBasis.right.x == 1.0f &&
        zeroYawBasis.up.y == 1.0f && zeroYawBasis.forward.z == 1.0f,
        "X-Ray editor mapping is Y-up with yaw zero looking along positive Z");

    EditorViewportState pitchedState;
    pitchedState.width = 800;
    pitchedState.height = 600;
    pitchedState.camera.pitch = 28.0f;
    const EditorWireframeCamera pitchedCamera =
        MakeEditorWireframeCamera(pitchedState);
    const EditorWireframeCameraBasis pitchedBasis =
        ComputeEditorWireframeCameraBasis(pitchedCamera);
    const EditorProjectedPoint pitchedForward = ProjectEditorWorldPoint(
        {pitchedState.camera.x + pitchedBasis.forward.x * 10.0f,
         pitchedState.camera.y + pitchedBasis.forward.y * 10.0f,
         pitchedState.camera.z + pitchedBasis.forward.z * 10.0f},
        MakeEditorRenderFrameContext(pitchedState));
    failures += Check(pitchedCamera.pitchDegrees == pitchedState.camera.pitch &&
        pitchedForward.insideViewport &&
        std::fabs(pitchedForward.screenX - 400.0f) < 0.01f &&
        std::fabs(pitchedForward.screenY - 300.0f) < 0.01f,
        "pitched visibility camera agrees with the D3D projection frustum");

    const EditorWireframeWorldBounds framedBounds =
        ComputeEditorWireframeWorldBounds(instance);
    EditorViewportController framedController;
    framedController.OnResize(800, 600);
    framedController.FrameCameraOn(framedBounds.center.x,
        framedBounds.center.y, framedBounds.center.z, framedBounds.radius);
    const EditorWireframeCamera framedCamera =
        MakeEditorWireframeCamera(framedController.State());
    const auto framed = renderer.Render(scene, registry, cache,
        framedCamera, false);
    failures += Check(framed.selectedDiagnostic.present &&
        framed.selectedDiagnostic.cameraSpaceCenter.z > framedCamera.nearPlane &&
        framed.selectedDiagnostic.cullReason == EditorWireframeCullReason::None &&
        framed.statistics.visibleInstances == 1 &&
        framed.statistics.decodedAssets == 1 && !framed.lines.empty(),
        "framed selected target is in front, survives culling, and renders");

    EditorRenderScene behindScene;
    EditorRenderInstance behind = instance;
    behind.transform.z = -7.0f;
    behindScene.Add(behind);
    const auto behindFrame = renderer.Render(behindScene, registry, cache,
        Camera(), false);
    failures += Check(behindFrame.statistics.culledInstances == 1 &&
        behindFrame.selectedDiagnostic.cullReason ==
            EditorWireframeCullReason::BehindNearPlane,
        "object wholly behind camera is coarsely culled with a reason");
    const float originalX = frame.lines[0].x1;
    EditorRenderScene translatedScene;
    instance.transform.x = 1.0f;
    translatedScene.Add(instance);
    const auto translated = renderer.Render(translatedScene, registry, cache,
        Camera(), false);
    failures += Check(!translated.lines.empty() &&
        translated.lines[0].x1 > originalX, "translation affects projection");
    EditorRenderScene transformedScene;
    instance.transform.x = 0.0f;
    instance.transform.yaw = 0.5f;
    instance.transform.sx = 2.0f;
    transformedScene.Add(instance);
    const auto transformed = renderer.Render(transformedScene, registry, cache,
        Camera(), false);
    failures += Check(!transformed.lines.empty() &&
        transformed.lines[0].x1 != originalX &&
        transformed.statistics.visibleInstances == 1,
        "rotated and scaled bounds remain visible and affect projection");

    auto* quadAsset = registry.Find("quad");
    EditorRenderScene quadScene;
    quadScene.Add(Instance(*quadAsset));
    EditorWireframeBudget oneTriangle; oneTriangle.maximumTriangles = 1;
    oneTriangle.maximumLines = 3;
    const auto budgeted = renderer.Render(quadScene, registry, cache,
        Camera(), false, oneTriangle);
    failures += Check(budgeted.budgetExceeded && budgeted.lines.size() == 3,
        "triangle and line budgets truncate deterministically");
    const auto repeatedEdges = renderer.Render(quadScene, registry, cache,
        Camera(), false);
    failures += Check(repeatedEdges.lines.size() == 6,
        "wireframe emits three segments per triangle and retains shared edges");
    auto* reversedAsset = registry.Find("reversed");
    EditorRenderScene reversedScene;
    reversedScene.Add(Instance(*reversedAsset));
    const auto unculled = renderer.Render(reversedScene, registry, cache,
        Camera(), false);
    const auto culled = renderer.Render(reversedScene, registry, cache,
        Camera(), true);
    failures += Check(!unculled.lines.empty() && culled.lines.empty(),
        "backface culling follows preserved winding");

    auto* nearAsset = registry.Find("near");
    EditorRenderScene nearScene;
    EditorRenderInstance nearInstance = Instance(*nearAsset);
    nearInstance.transform.z = -4.98f;
    nearScene.Add(nearInstance);
    const auto nearFrame = renderer.Render(nearScene, registry, cache,
        Camera(), false);
    failures += Check(!nearFrame.lines.empty(),
        "segments crossing the near plane are clipped and retained");

    {
        // Frame Selected line of sight against decoded static meshes: the
        // small "near" mesh is the target, scaled quads are terrain and walls.
        cache.Request(*quadAsset, &reason);
        cache.Request(*nearAsset, &reason);
        EditorRenderInstance target = Instance(*nearAsset);
        target.logicalPath = "framed-target";
        target.selected = true;
        const EditorCameraFramingTarget framingTarget =
            MakeEditorCameraFramingTarget(ComputeEditorWireframeWorldBounds(target));
        const auto quadInstance = [&](const char* path)
        {
            EditorRenderInstance result = Instance(*quadAsset);
            result.logicalPath = path;
            result.transform.sx = 10.0f;
            result.transform.sy = 10.0f;
            return result;
        };
        const auto frameIn = [&](const EditorRenderScene& framingScene,
            EditorViewportController& framing)
        {
            framing.OnResize(800, 600);
            return framing.FrameCameraOn(framingTarget,
                MakeEditorStaticMeshFramingOcclusion(framingScene, cache,
                    target.logicalPath));
        };
        const auto centered = [&](const EditorViewportState& state)
        {
            const EditorProjectedPoint point = ProjectEditorWorldPoint(
                {framingTarget.x, framingTarget.y, framingTarget.z},
                MakeEditorRenderFrameContext(state));
            return point.insideViewport &&
                std::fabs(point.screenX - 400.0f) < 0.5f &&
                std::fabs(point.screenY - 300.0f) < 0.5f;
        };
        // Independent check: first hit from a pose toward the target center,
        // stopping extra units past the bounding sphere's near side.
        const auto castToTarget = [&](const EditorRenderScene& framingScene,
            const EditorCameraFramingPose& pose, float extra,
            const std::string& ignored)
        {
            EditorStaticMeshRay ray;
            ray.originX = pose.x; ray.originY = pose.y; ray.originZ = pose.z;
            ray.directionX = framingTarget.x - pose.x;
            ray.directionY = framingTarget.y - pose.y;
            ray.directionZ = framingTarget.z - pose.z;
            ray.maximumDistance = std::sqrt(ray.directionX * ray.directionX +
                ray.directionY * ray.directionY + ray.directionZ * ray.directionZ) -
                framingTarget.radius + extra;
            return CastEditorStaticMeshRay(framingScene, cache, ray, ignored);
        };
        const auto poseOf = [](const EditorViewportState& state)
        {
            return EditorCameraFramingPose{state.camera.x, state.camera.y,
                state.camera.z, state.camera.yaw, state.camera.pitch};
        };

        EditorRenderScene openScene;
        openScene.Add(target);
        EditorRenderInstance ground = quadInstance("ground");
        ground.transform.pitch = 1.57079632679f;
        // Keep the quad's diagonal edge away from the target center.
        ground.transform.x = 0.37f;
        ground.transform.z = 0.21f;
        openScene.Add(ground);
        EditorViewportController open;
        open.SetCameraOrientation(20.0f, 5.0f);
        const EditorCameraFramingResult openResult = frameIn(openScene, open);
        const EditorCameraFramingPose openPose = poseOf(open.State());
        failures += Check(openResult.unobstructed && openResult.candidate == 0 &&
            std::fabs(open.State().camera.yaw - 20.0f) < 0.001f &&
            std::fabs(open.State().camera.pitch + 25.0f) < 0.001f &&
            open.State().camera.y > framingTarget.maximumY &&
            centered(open.State()) &&
            !castToTarget(openScene, openPose, 0.0f, target.logicalPath).hit &&
            castToTarget(openScene, openPose, framingTarget.radius + 0.05f,
                target.logicalPath).logicalPath == "ground",
            "unobstructed framing keeps yaw, centers the target and ignores terrain inside its bounds");

        EditorRenderScene tallScene;
        tallScene.Add(target);
        EditorRenderInstance tallWall = quadInstance("tall-wall");
        tallWall.transform.z = -0.6f;
        tallScene.Add(tallWall);
        const auto tallCandidates = EditorCameraFramingCandidates(framingTarget, 0.0f);
        EditorViewportController tall;
        const EditorCameraFramingResult tallResult = frameIn(tallScene, tall);
        failures += Check(castToTarget(tallScene, tallCandidates[0], 0.0f, {})
                .logicalPath == "tall-wall" &&
            castToTarget(tallScene, tallCandidates[0], framingTarget.radius + 0.5f,
                "tall-wall").logicalPath == "framed-target" &&
            tallResult.unobstructed && tallResult.candidate == 5 &&
            std::fabs(tall.State().camera.yaw - 90.0f) < 0.001f &&
            std::fabs(tall.State().camera.pitch + 25.0f) < 0.001f &&
            centered(tall.State()) &&
            !castToTarget(tallScene, poseOf(tall.State()), 0.0f,
                target.logicalPath).hit,
            "a wall hiding the target from every elevation turns to an unblocked heading");

        EditorRenderScene lowScene;
        lowScene.Add(target);
        EditorRenderInstance lowWall = quadInstance("low-wall");
        lowWall.transform.sy = 0.25f;
        lowWall.transform.y = 0.3f;
        lowWall.transform.z = -1.2f;
        lowScene.Add(lowWall);
        EditorViewportController low;
        const EditorCameraFramingResult lowResult = frameIn(lowScene, low);
        failures += Check(castToTarget(lowScene, tallCandidates[0], 0.0f,
                target.logicalPath).logicalPath == "low-wall" &&
            lowResult.unobstructed && lowResult.candidate == 1 &&
            std::fabs(low.State().camera.yaw) < 0.001f &&
            std::fabs(low.State().camera.pitch + 45.0f) < 0.001f &&
            centered(low.State()) &&
            !castToTarget(lowScene, poseOf(low.State()), 0.0f,
                target.logicalPath).hit,
            "a low obstacle raises the camera and keeps the heading");
    }

    EditorWireframeCamera zeroCamera = Camera(); zeroCamera.viewportWidth = 0;
    failures += Check(!renderer.Render(scene, registry, cache, zeroCamera, false)
        .validCamera, "zero viewport is safe");
    EditorWireframeCamera badCamera = Camera();
    badCamera.x = std::numeric_limits<float>::infinity();
    failures += Check(!renderer.Render(scene, registry, cache, badCamera, false)
        .validCamera, "non-finite camera is rejected");
    EditorWireframeCamera clippedCamera = Camera(); clippedCamera.viewportWidth = 80;
    clippedCamera.viewportHeight = 60;
    const auto clipped = renderer.Render(quadScene, registry, cache,
        clippedCamera, false);
    bool inside = !clipped.lines.empty();
    for (const auto& line : clipped.lines)
        inside &= line.x1 >= 0 && line.x1 <= 79 && line.x2 >= 0 && line.x2 <= 79 &&
            line.y1 >= 0 && line.y1 <= 59 && line.y2 >= 0 && line.y2 <= 59;
    failures += Check(inside, "projected lines are clipped to viewport");

    EditorRenderScene missingScene;
    EditorRenderInstance missing; missing.assetId = "missing";
    missing.objectBounds = registeredTriangle->bounds;
    missingScene.Add(missing);
    failures += Check(renderer.Render(missingScene, registry, cache, Camera(), false)
        .statistics.fallbackBounds == 1, "missing asset keeps bounds fallback");
    EditorRenderScene partialScene;
    partialScene.Add(Instance(*registeredTriangle));
    partialScene.Add(missing);
    const auto partialFrame = renderer.Render(partialScene, registry, cache,
        Camera(), false);
    failures += Check(!partialFrame.lines.empty() &&
        partialFrame.statistics.decodedAssets == 1 &&
        partialFrame.statistics.fallbackBounds == 1,
        "partial Object Library renders matching references and falls back for missing ones");
    auto* skeletalAsset = registry.Find("skeletal");
    EditorRenderScene skeletalScene; skeletalScene.Add(Instance(*skeletalAsset));
    failures += Check(renderer.Render(skeletalScene, registry, cache, Camera(), false)
        .statistics.fallbackBounds == 1, "skeletal asset stays deferred fallback");

    cache.Clear();
    failures += Check(registeredTriangle->readiness ==
        EditorRenderAssetReadiness::StaticGeometryDecodeCandidate,
        "cache clear restores candidate readiness");
    const auto cleared = renderer.Render(scene, registry, cache, Camera(), false);
    failures += Check(cleared.statistics.fallbackBounds == 1,
        "cache clear safely restores fallback");
    cache.Bind(library.Root(), &registry);
    const auto reloaded = renderer.Render(scene, registry, cache, Camera(), false);
    failures += Check(reloaded.lines.size() == 3,
        "cache rebind restores wireframe");

    EditorRenderGeometryCacheLimits oneByte;
    oneByte.maximumTotalBytes = 1;
    EditorRenderGeometryCache bounded(oneByte);
    bounded.Bind(library.Root(), &registry);
    registry.UpdateReadiness("triangle",
        EditorRenderAssetReadiness::StaticGeometryDecodeCandidate);
    failures += Check(!bounded.Request(*registeredTriangle, &reason) &&
        bounded.Statistics().unsupported == 1,
        "cache memory accounting refuses over-budget geometry");
    bounded.Clear();

    failures += RunGameModelTests(root, registry);

    std::error_code error;
    std::filesystem::remove_all(root, error);
    return failures;
}

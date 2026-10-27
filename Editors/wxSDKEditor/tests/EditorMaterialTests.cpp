#include "editor_assets/EditorDdsTexture.h"
#include "editor_assets/EditorGameDataRoot.h"
#include "editor_assets/EditorHistoricalMaterial.h"
#include "editor_assets/EditorHistoricalTexture.h"
#include "editor_assets/EditorStaticMeshDecoder.h"
#include "editor_assets/EditorObjectLibrary.h"
#include "editor_render/EditorMaterialInspection.h"
#include "editor_render/EditorTextureWorkingSet.h"

#include "EditorTestObjectFiles.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

// Headless, wx-free and D3D-free tests for historical surfaces, UV decoding,
// shaders.xr classification, texture resolution, DDS decoding, the
// game-data root and the texture working set.  Every
// input is synthetic; no historical asset is read.

namespace
{
using editor_test_objects::Bytes;
using editor_test_objects::BuildDds;
using editor_test_objects::BuildObject;
using editor_test_objects::BuildSurfaces;
using editor_test_objects::MeshSpec;
using editor_test_objects::SurfaceSpec;
using editor_test_objects::Write;

int Check(bool condition, const char* message)
{
    if (condition) return 0;
    std::cerr << "Material test failed: " << message << '\n';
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

int SurfaceTests()
{
    int failures = 0;
    std::vector<SurfaceSpec> specs(2);
    specs[0].name = "wall"; specs[0].shader = "def_aref";
    specs[0].texture = "Prop\\Fence"; specs[0].flags = 1;
    specs[1].name = "floor"; specs[1].texture = "floor/tile";
    for (std::uint32_t chunk : {0x0905u, 0x0906u, 0x0907u})
    {
        const Bytes payload = BuildSurfaces(specs, chunk);
        std::vector<EditorHistoricalSurface> surfaces;
        std::string reason;
        failures += Check(ParseEditorHistoricalSurfaces(payload.data(), payload.size(),
            chunk, surfaces, &reason) && surfaces.size() == 2,
            "every historical surface layout parses");
        if (surfaces.size() != 2) continue;
        failures += Check(surfaces[0].name == "wall" && surfaces[0].shader == "def_aref" &&
            surfaces[0].texture == "Prop\\Fence" && surfaces[0].vmap == "Texture" &&
            surfaces[0].TwoSided() && !surfaces[1].TwoSided() &&
            surfaces[0].textureCoordinateSets == 1 && surfaces[0].sourceChunk == chunk,
            "surface fields keep their serialized values");
        failures += Check(chunk == 0x0905 ? surfaces[0].compilerShader == "default" &&
            surfaces[0].gameMaterial.empty() : chunk == 0x0906 ?
            surfaces[0].gameMaterial.empty() : surfaces[0].gameMaterial == "materials\\default",
            "layout-specific fields follow EditObjectIO.cpp");
        std::vector<EditorHistoricalSurface> untouched(1);
        failures += Check(!ParseEditorHistoricalSurfaces(payload.data(), payload.size() - 1,
            chunk, untouched) && untouched.size() == 1, "truncated surfaces are rejected");
        Bytes trailing = payload; trailing.push_back(0);
        failures += Check(!ParseEditorHistoricalSurfaces(trailing.data(), trailing.size(),
            chunk, surfaces), "trailing surface bytes are rejected");
    }
    const Bytes three = BuildSurfaces(specs, 0x0907);
    std::vector<EditorHistoricalSurface> surfaces;
    failures += Check(!ParseEditorHistoricalSurfaces(three.data(), three.size(), 0x0906,
        surfaces), "a SURFACES3 payload is not accepted as SURFACES2");
    failures += Check(!ParseEditorHistoricalSurfaces(three.data(), three.size(), 0x0910,
        surfaces), "non-surface chunk IDs are rejected");
    Bytes noSets = three;
    noSets[noSets.size() - 4] = 0;  // last surface: tc count = 0
    failures += Check(!ParseEditorHistoricalSurfaces(noSets.data(), noSets.size(), 0x0907,
        surfaces), "surfaces without a texture-coordinate set are rejected");
    EditorHistoricalSurfaceLimits limits;
    limits.maximumSurfaces = 1;
    failures += Check(!ParseEditorHistoricalSurfaces(three.data(), three.size(), 0x0907,
        surfaces, nullptr, limits), "surface count limit is enforced");
    return failures;
}

int ShaderLibraryTests()
{
    int failures = 0;
    EditorHistoricalShaderLibrary library;
    const Bytes file = editor_test_objects::StandardShaderLibrary();
    std::string reason;
    failures += Check(library.Parse(file.data(), file.size(), &reason) &&
        library.Count() == 11 && library.MatrixCount() == 1,
        "synthetic shaders.xr parses every blender and matrix");
    const auto* aref = library.Find("DEF_AREF");
    failures += Check(aref && aref->classId == "LM_AREF" && aref->alphaReference == 33 &&
        aref->alphaBlendPresent && !aref->alphaBlend && aref->propertiesComplete &&
        aref->version == 1, "blender class, version and alpha properties are read");
    const auto* trans = library.Find("def_trans");
    failures += Check(trans && trans->strictSorting && trans->alphaBlend,
        "strict sorting and alpha-blend flags are read");
    const auto* additive = library.Find("def_add");
    failures += Check(additive && additive->propertiesComplete && additive->classId == "S_SET" &&
        additive->blendToken == 2 && additive->textureClamp && additive->zTest &&
        !additive->zWrite && !additive->lighting,
        "S_SET Blending token, clamp, Z-test, Z-write and Lighting are read");
    const auto* asphalt = library.Find("levels\\asfalt");
    const auto* scale = library.FindMatrix("000D");
    failures += Check(asphalt && asphalt->textures.size() == 2 &&
        asphalt->textures[0].section == "Base Texture" && asphalt->textures[0].texture == "$base0" &&
        asphalt->textures[1].section == "Detail map" && asphalt->textures[1].texture == "test\\detail" &&
        asphalt->textures[1].transform == "000d" && scale && scale->mode == EditorHistoricalMatrix::Tcm &&
        scale->tcm == 1 && scale->scaleU.Evaluate(5.0f) == 4.0f,
        "texture stage bindings, transforms and constant matrices are read");

    auto material = [&](const char* shader, const char* texture = "a\\b", std::uint32_t flags = 0)
    {
        EditorHistoricalSurface surface;
        surface.name = "s"; surface.shader = shader; surface.texture = texture;
        surface.flags = flags; surface.textureCoordinateSets = 1;
        return ResolveEditorHistoricalMaterial(surface, &library);
    };
    const auto opaque = material("default");
    failures += Check(opaque.status == EditorMaterialStatus::Resolved &&
        opaque.alphaMode == EditorMaterialAlphaMode::Opaque && opaque.textureId == "a\\b",
        "LM blender is opaque");
    failures += Check(opaque.blendOp == EditorMaterialBlendOp::None && !opaque.alphaTest &&
        opaque.depthTest && opaque.depthWrite && opaque.lit && opaque.castsShadow &&
        opaque.fidelity == EditorMaterialFidelity::Exact, "LM editor path: depth test and write, lit, casts");
    const auto cutout = material("def_aref");
    failures += Check(cutout.alphaMode == EditorMaterialAlphaMode::AlphaTest &&
        cutout.alphaReferenceValue == 33 && cutout.alphaTest &&
        cutout.alphaReference > 32.9f / 255.0f && cutout.alphaReference < 33.1f / 255.0f &&
        cutout.depthWrite && cutout.castsShadow,
        "LM_AREF uses its serialized alpha reference");
    const auto transMaterial = material("def_trans");
    failures += Check(transMaterial.alphaMode == EditorMaterialAlphaMode::Blend &&
        transMaterial.blendOp == EditorMaterialBlendOp::Alpha && transMaterial.alphaTest &&
        transMaterial.alphaReferenceValue == 0 && transMaterial.depthWrite && !transMaterial.castsShadow,
        "blended LM_AREF keeps alpha test at reference 0 and depth writes (editor path)");
    const auto tree = material("flora\\leaf_wave");
    failures += Check(tree.alphaMode == EditorMaterialAlphaMode::AlphaTestBlend &&
        tree.alphaReference > 199.0f / 255.0f && tree.castsShadow &&
        tree.fidelity == EditorMaterialFidelity::Approximate,
        "D_TREE uses the editor reference 200 and is drawn as an approximate cutout");
    const auto window = material("models\\window");
    failures += Check(window.alphaMode == EditorMaterialAlphaMode::Blend && !window.depthWrite &&
        !window.alphaTest && window.fidelity == EditorMaterialFidelity::Partial,
        "MODELEbB with blending: no depth write, environment stage reported as partial");
    failures += Check(material("models\\transparent").alphaMode ==
        EditorMaterialAlphaMode::Blend, "MODEL with alpha channel and zero reference blends");
    failures += Check(material("def_vertex").alphaMode == EditorMaterialAlphaMode::Opaque,
        "V blender is opaque even when the texture carries alpha");
    const auto add = material("def_add");
    failures += Check(add.status == EditorMaterialStatus::Resolved &&
        add.alphaMode == EditorMaterialAlphaMode::Blend &&
        add.blendOp == EditorMaterialBlendOp::Additive && !add.alphaTest && add.depthTest &&
        !add.depthWrite && !add.lit && add.clampAddress && !add.castsShadow,
        "S_SET ADD renders additively, unlit, clamped, without depth writes");
    const auto unsupported = material("effects\\wallmark");
    failures += Check(unsupported.status == EditorMaterialStatus::UnsupportedBlender &&
        unsupported.alphaMode == EditorMaterialAlphaMode::Unsupported &&
        unsupported.fidelity == EditorMaterialFidelity::Unsupported &&
        !unsupported.fidelityNote.empty() && !unsupported.castsShadow,
        "S_SET MUL_2X (B^D) stays unsupported with a reason");
    const auto detail = material("levels\\asfalt");
    failures += Check(detail.alphaMode == EditorMaterialAlphaMode::Opaque &&
        detail.detailTextureId == "test\\detail" && detail.detailScaleU == 4.0f &&
        detail.detailScaleV == 2.0f && detail.textureId == "a\\b",
        "BmmDold keeps the surface base texture and adds its scaled detail map");
    const auto own = material("test\\glass_own");
    failures += Check(own.textureFromBlender && own.textureId == "test\\blue" &&
        own.textureReference == "test\\blue", "a literal blender base texture replaces the surface texture");
    failures += Check(material("missing").status == EditorMaterialStatus::UnknownShader,
        "unknown engine shaders are reported");
    failures += Check(material("default", "").status == EditorMaterialStatus::MissingTexture,
        "surfaces without a texture are reported");
    failures += Check(material("default", "..\\escape").status ==
        EditorMaterialStatus::InvalidTexture, "unsafe texture references are reported");
    failures += Check(material("default", "a", 1).twoSided, "two-sided flag reaches the material");
    // eoHOM: CEditableObject::Render draws every surface with editor\wire.
    const auto hom = EditorHomOccluderMaterial(material("def_aref", "a\\b", 1));
    failures += Check(hom.homOccluder && hom.blenderClass == "E_WIRE" && hom.shader == "def_aref" &&
        hom.surfaceName == "s" && hom.whiteBase && hom.textureId.empty() &&
        hom.alphaMode == EditorMaterialAlphaMode::Opaque && !hom.alphaTest &&
        hom.blendOp == EditorMaterialBlendOp::None && hom.depthTest && hom.depthWrite &&
        !hom.lit && !hom.castsShadow && hom.twoSided && hom.colorScale == 1.0f &&
        hom.status == EditorMaterialStatus::Resolved && hom.fidelity == EditorMaterialFidelity::Exact &&
        !hom.fidelityNote.empty(), "HOM surfaces draw editor\\wire: opaque unlit white, no shadow");
    const auto homDetail = EditorHomOccluderMaterial(material("levels\\asfalt"));
    const auto homUnsupported = EditorHomOccluderMaterial(material("effects\\wallmark"));
    const auto homMissing = EditorHomOccluderMaterial(material("default", ""));
    failures += Check(homDetail.detailTextureId.empty() && homDetail.baseScaleU == 1.0f &&
        !homDetail.twoSided && homUnsupported.alphaMode == EditorMaterialAlphaMode::Opaque &&
        homUnsupported.status == EditorMaterialStatus::Resolved &&
        homMissing.status == EditorMaterialStatus::Resolved && homMissing.whiteBase,
        "the surface shader does not matter to a HOM surface");
    // shaders_xrlc.xr: which surfaces the level compiler renders.
    EditorHistoricalCompilerShaderLibrary compiler;
    const Bytes compilerFile = editor_test_objects::StandardCompilerShaderLibrary();
    failures += Check(compiler.Parse(compilerFile.data(), compilerFile.size()) && compiler.Count() == 2 &&
        compiler.Find("DEF_SHADERS\\Def_Kolizion") && compiler.Find("def_shaders\\def_kolizion")->flags == 0x09 &&
        !compiler.Find("missing") && DescribeEditorCompilerShaderFlags(0x09) == "Collision, LIGHT_Vertex",
        "compiler shader records are read and found case-insensitively");
    Bytes torn = compilerFile; torn.pop_back();
    Bytes unterminated(144, 'a');
    failures += Check(!compiler.Parse(torn.data(), torn.size()) && !compiler.IsLoaded() &&
        !compiler.Parse(unterminated.data(), unterminated.size()) && !compiler.Parse(nullptr, 0),
        "partial records and unterminated names are rejected");
    EditorHistoricalSurface surface;
    surface.shader = "def_aref"; surface.texture = "x";
    const auto noLibrary = ResolveEditorHistoricalMaterial(surface, nullptr);
    failures += Check(noLibrary.status == EditorMaterialStatus::NoShaderLibrary &&
        noLibrary.alphaMode == EditorMaterialAlphaMode::Opaque,
        "without shaders.xr materials stay opaque and say why");

    EditorHistoricalShaderLibrary invalid;
    Bytes truncated = file; truncated.resize(truncated.size() - 3);
    failures += Check(!invalid.Parse(truncated.data(), truncated.size()) && !invalid.IsLoaded(),
        "truncated shader libraries are rejected");
    const char compressed[] = "shENGINE........";
    failures += Check(!invalid.Parse(reinterpret_cast<const std::uint8_t*>(compressed),
        sizeof(compressed) - 1), "compressed shader libraries are reported unsupported");
    Bytes noBlenders; editor_test_objects::Chunk(noBlenders, 0, Bytes{});
    failures += Check(!invalid.Parse(noBlenders.data(), noBlenders.size()),
        "shader libraries without blenders are rejected");
    Bytes shortDesc; Bytes list; editor_test_objects::Chunk(list, 0, Bytes(100, 0));
    editor_test_objects::Chunk(shortDesc, 2, list);
    failures += Check(!invalid.Parse(shortDesc.data(), shortDesc.size()),
        "short blender descriptions are rejected");
    EditorHistoricalShaderLibraryLimits limits;
    limits.maximumBlenders = 2;
    failures += Check(!invalid.Parse(file.data(), file.size(), nullptr, limits),
        "blender count limit is enforced");
    return failures;
}

int ReferenceTests()
{
    int failures = 0;
    std::string id;
    failures += Check(NormalizeEditorTextureReference("Prop\\Prop_Fence", id) &&
        id == "prop\\prop_fence", "references are lower-cased");
    failures += Check(NormalizeEditorTextureReference("prop/sub\\Tex", id) &&
        id == "prop\\sub\\tex", "mixed separators normalize");
    for (const char* bad : {"", "..\\x", "a\\..\\b", ".\\a", "\\a", "\\\\server\\share\\a",
             "c:\\a", "a::$DATA", "a\\\\b", "a\\", "a.\\b", "a \\b", "a*b", "a?b", "a|b"})
        failures += Check(!NormalizeEditorTextureReference(bad, id) && id.empty(),
            "unsafe references are rejected");
    failures += Check(!NormalizeEditorTextureReference(std::string("a\x01" "b"), id),
        "control characters are rejected");
    failures += Check(!NormalizeEditorTextureReference(std::string(241, 'a'), id),
        "overlong references are rejected");
    return failures;
}

Bytes Bc1Block()
{
    // color0 = red, color1 = blue, all indices 0.
    return {0x00, 0xf8, 0x1f, 0x00, 0, 0, 0, 0};
}

int DdsTests()
{
    int failures = 0;
    EditorDdsTexture texture;
    std::string reason;
    auto decode = [&](const Bytes& file, EditorDdsLimits limits = {})
    { return DecodeEditorDdsTexture(file.data(), file.size(), texture, &reason, limits); };

    failures += Check(decode(BuildDds(4, 4, "DXT1", 1, Bc1Block())) ==
        EditorTextureDecodeStatus::Decoded && texture.format == EditorTextureFormat::BC1 &&
        texture.mips.size() == 1 && texture.mips[0].rowPitch == 8 &&
        texture.bytes.size() == 8 && texture.sourceFormat == "DXT1",
        "DXT1 decodes as BC1 without conversion");
    Bytes chain;
    const Bytes block = Bc1Block();
    for (int i = 0; i < 4 + 1 + 1 + 1; ++i) chain.insert(chain.end(), block.begin(), block.end());
    failures += Check(decode(BuildDds(8, 8, "DXT1", 4, chain)) ==
        EditorTextureDecodeStatus::Decoded && texture.mips.size() == 4 &&
        texture.mips[3].width == 1 && texture.mips[3].size == 8 &&
        texture.mips[3].offset == 4 * 8 + 8 + 8, "BC1 mip chain uses whole blocks per level");
    failures += Check(decode(BuildDds(4, 4, "DXT3", 1, Bytes(16, 0))) ==
        EditorTextureDecodeStatus::Decoded && texture.format == EditorTextureFormat::BC2,
        "DXT3 decodes as BC2");
    failures += Check(decode(BuildDds(4, 4, "DXT5", 1, Bytes(16, 0))) ==
        EditorTextureDecodeStatus::Decoded && texture.format == EditorTextureFormat::BC3 &&
        texture.alphaChannel, "DXT5 decodes as BC3");
    const Bytes bgra = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    failures += Check(decode(BuildDds(2, 2, nullptr, 1, bgra, 32, 0x00ff0000, 0x0000ff00,
        0x000000ff, 0xff000000)) == EditorTextureDecodeStatus::Decoded &&
        texture.format == EditorTextureFormat::BGRA8 && texture.bytes == bgra &&
        texture.alphaChannel, "A8R8G8B8 passes through as BGRA8");
    failures += Check(decode(BuildDds(2, 2, nullptr, 1, bgra, 32, 0x00ff0000, 0x0000ff00,
        0x000000ff)) == EditorTextureDecodeStatus::Decoded && texture.bytes[3] == 255 &&
        texture.bytes[15] == 255 && texture.bytes[2] == 3 && !texture.alphaChannel,
        "X8R8G8B8 gets opaque alpha");
    failures += Check(decode(BuildDds(1, 1, nullptr, 1, {10, 20, 30}, 24, 0x00ff0000,
        0x0000ff00, 0x000000ff)) == EditorTextureDecodeStatus::Decoded &&
        texture.bytes == Bytes({10, 20, 30, 255}), "R8G8B8 expands to BGRA8");
    failures += Check(decode(BuildDds(1, 1, nullptr, 1, {0x00, 0xf8}, 16, 0xf800, 0x07e0,
        0x001f)) == EditorTextureDecodeStatus::Decoded &&
        texture.bytes == Bytes({0, 0, 255, 255}), "R5G6B5 expands to BGRA8");

    const EditorDdsTexture kept = texture;
    Bytes badMagic = BuildDds(4, 4, "DXT1", 1, Bc1Block()); badMagic[0] = 'X';
    failures += Check(decode(badMagic) == EditorTextureDecodeStatus::Malformed &&
        texture.bytes == kept.bytes, "invalid magic is malformed and leaves output untouched");
    Bytes badHeader = BuildDds(4, 4, "DXT1", 1, Bc1Block()); badHeader[4] = 100;
    failures += Check(decode(badHeader) == EditorTextureDecodeStatus::Malformed,
        "invalid header size is malformed");
    failures += Check(decode(Bytes(64, 0)) == EditorTextureDecodeStatus::Malformed,
        "files shorter than a header are malformed");
    failures += Check(decode(BuildDds(0, 4, "DXT1", 1, Bc1Block())) ==
        EditorTextureDecodeStatus::Malformed, "zero dimensions are malformed");
    failures += Check(decode(BuildDds(8, 8, "DXT1", 4, Bytes(chain.begin(), chain.end() - 1))) ==
        EditorTextureDecodeStatus::Malformed, "truncated mip data is malformed");
    failures += Check(decode(BuildDds(4, 4, "DXT1", 5, Bytes(40, 0))) ==
        EditorTextureDecodeStatus::Malformed, "mip count beyond the dimensions is malformed");
    failures += Check(decode(BuildDds(6, 6, "DXT1", 1, Bytes(32, 0))) ==
        EditorTextureDecodeStatus::UnsupportedFormat, "non-block-aligned BC is unsupported");
    failures += Check(decode(BuildDds(4, 4, "DX10", 1, Bytes(64, 0))) ==
        EditorTextureDecodeStatus::UnsupportedFormat, "DX10 headers are unsupported");
    failures += Check(decode(BuildDds(4, 4, "DXT1", 1, Bc1Block(), 0, 0, 0, 0, 0, 0x200)) ==
        EditorTextureDecodeStatus::UnsupportedFormat, "cube maps are unsupported");
    failures += Check(decode(BuildDds(1, 1, nullptr, 1, {1}, 8, 0xff, 0, 0)) ==
        EditorTextureDecodeStatus::UnsupportedFormat, "luminance layouts are unsupported");
    EditorDdsLimits small;
    small.maximumDimension = 4;
    failures += Check(decode(BuildDds(8, 8, "DXT1", 1, Bytes(32, 0)), small) ==
        EditorTextureDecodeStatus::UnsupportedFormat, "oversized dimensions are refused");
    small = {};
    small.maximumDecodedBytes = 4;
    failures += Check(decode(BuildDds(4, 4, "DXT1", 1, Bc1Block()), small) ==
        EditorTextureDecodeStatus::UnsupportedFormat, "decoded-size limit is enforced");
    small = {};
    small.maximumFileBytes = 64;
    failures += Check(decode(BuildDds(4, 4, "DXT1", 1, Bc1Block()), small) ==
        EditorTextureDecodeStatus::Malformed, "file-size limit is enforced");
    return failures;
}

EditorDdsTexture Bgra(std::uint32_t width, std::uint32_t height, const Bytes& texels)
{
    EditorDdsTexture texture;
    const Bytes file = editor_test_objects::BuildBgraDds(width, height, texels);
    DecodeEditorDdsTexture(file.data(), file.size(), texture);
    return texture;
}

int MipTests()
{
    int failures = 0;
    EditorDdsTexture single = Bgra(1, 1, {1, 2, 3, 4});
    failures += Check(GenerateEditorTextureMips(single) && single.mips.size() == 1 &&
        !single.generatedMips && single.sourceMipLevels == 1, "a 1x1 texture is already complete");

    Bytes odd;
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 5; ++x)
            odd.insert(odd.end(), {static_cast<unsigned char>(x * 10 + y), 0, 0, 255});
    EditorDdsTexture oddTexture = Bgra(5, 3, odd);
    failures += Check(GenerateEditorTextureMips(oddTexture) && oddTexture.generatedMips &&
        oddTexture.mips.size() == 3 && oddTexture.mips[1].width == 2 &&
        oddTexture.mips[1].height == 1 && oddTexture.mips[2].width == 1 &&
        oddTexture.bytes.size() == (15 + 2 + 1) * 4u, "odd dimensions get a valid 5x3, 2x1, 1x1 chain");
    if (oddTexture.mips.size() == 3)
    {
        const std::uint8_t* level1 = oddTexture.bytes.data() + oddTexture.mips[1].offset;
        // Exact footprints: columns {0,1} and {2,3,4}, all three rows.
        failures += Check(level1[0] == 6 && level1[4] == 31 && level1[3] == 255,
            "each generated texel averages its exact source footprint");
    }

    // Transparent texels keep the file's single level (build 1935 never
    // generated levels; averaging would change the alpha test).
    EditorDdsTexture alpha = Bgra(2, 2, {9, 9, 9, 0, 9, 9, 9, 255, 9, 9, 9, 0, 9, 9, 9, 255});
    const Bytes alphaBefore = alpha.bytes;
    std::string note;
    failures += Check(EditorTextureHasTransparentTexels(alpha) &&
        GenerateEditorTextureMips(alpha, {}, &note) && alpha.mips.size() == 1 &&
        !alpha.generatedMips && alpha.bytes == alphaBefore &&
        note.find("transparent texels") != std::string::npos,
        "a texture with transparent texels keeps its single level and says why");
    EditorMipGenerationLimits averaging;
    averaging.keepTransparentSingleLevel = false;
    failures += Check(GenerateEditorTextureMips(alpha, averaging) && alpha.mips.size() == 2 &&
        alpha.bytes[alpha.mips[1].offset + 3] == 128 && alpha.bytes[3] == 0 && alpha.bytes[7] == 255,
        "without that policy alpha is averaged in generated levels and kept in level 0");
    EditorDdsTexture almost = Bgra(2, 1, {1, 2, 3, 255, 1, 2, 3, 254});
    EditorDdsTexture opaque = Bgra(2, 1, {1, 2, 3, 255, 1, 2, 3, 255});
    failures += Check(EditorTextureHasTransparentTexels(almost) && !EditorTextureHasTransparentTexels(opaque) &&
        GenerateEditorTextureMips(opaque) && opaque.generatedMips,
        "any alpha below 255 counts; fully opaque textures still get a chain");

    Bytes gray;
    for (int i = 0; i < 8 * 8; ++i) gray.insert(gray.end(), {7, 7, 7, 255});
    EditorDdsTexture limited = Bgra(8, 8, gray);
    EditorMipGenerationLimits small;
    small.maximumBytes = 300;
    std::string reason;
    failures += Check(!GenerateEditorTextureMips(limited, small, &reason) &&
        limited.mips.size() == 1 && limited.bytes.size() == 256 && !reason.empty(),
        "a chain beyond the memory limit is refused and the texture kept");
    EditorMipGenerationLimits disabled;
    disabled.enabled = false;
    failures += Check(GenerateEditorTextureMips(limited, disabled) && limited.mips.size() == 1,
        "generation can be disabled");

    // BC1 four-color block: color0 red > color1 blue, indices 0,1,2,3.
    const Bytes redBlue = {0x00, 0xf8, 0x1f, 0x00, 0xe4, 0, 0, 0};
    EditorDdsTexture bc1;
    Bytes file = BuildDds(4, 4, "DXT1", 1, redBlue);
    DecodeEditorDdsTexture(file.data(), file.size(), bc1);
    failures += Check(DecompressEditorBlockTexture(bc1, 1024) && bc1.format == EditorTextureFormat::BGRA8 &&
        bc1.decompressedFromBlocks && bc1.bytes.size() == 64, "BC1 decodes to BGRA8");
    if (bc1.bytes.size() == 64)
    {
        const auto texel = [&](int i) { return std::vector<int>{bc1.bytes[i * 4 + 2],
            bc1.bytes[i * 4 + 1], bc1.bytes[i * 4], bc1.bytes[i * 4 + 3]}; };
        failures += Check(texel(0) == std::vector<int>({255, 0, 0, 255}) &&
            texel(1) == std::vector<int>({0, 0, 255, 255}) &&
            texel(2) == std::vector<int>({170, 0, 85, 255}) &&
            texel(3) == std::vector<int>({85, 0, 170, 255}),
            "BC1 four-color mode interpolates thirds");
    }
    // Three-color mode (color0 <= color1): index 3 is transparent black.
    const Bytes blueRed = {0x1f, 0x00, 0x00, 0xf8, 0xe4, 0, 0, 0};
    EditorDdsTexture bc1Alpha;
    file = BuildDds(4, 4, "DXT1", 1, blueRed);
    DecodeEditorDdsTexture(file.data(), file.size(), bc1Alpha);
    failures += Check(DecompressEditorBlockTexture(bc1Alpha, 1024) &&
        bc1Alpha.bytes[2 * 4 + 2] == 128 && bc1Alpha.bytes[2 * 4] == 128 &&
        bc1Alpha.bytes[3 * 4 + 3] == 0 && bc1Alpha.bytes[3 * 4 + 2] == 0 && bc1Alpha.bytes[3] == 255,
        "BC1 three-color mode halves and keeps transparent black");
    // BC2: explicit 4-bit alpha nibble n -> n * 17.
    Bytes bc2Block = {0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe};
    bc2Block.insert(bc2Block.end(), redBlue.begin(), redBlue.end());
    EditorDdsTexture bc2;
    file = BuildDds(4, 4, "DXT3", 1, bc2Block);
    DecodeEditorDdsTexture(file.data(), file.size(), bc2);
    failures += Check(DecompressEditorBlockTexture(bc2, 1024) && bc2.bytes[3] == 0 &&
        bc2.bytes[4 + 3] == 17 && bc2.bytes[15 * 4 + 3] == 255 && bc2.bytes[2] == 255,
        "BC2 explicit alpha expands nibbles");
    // BC3: alpha0 255 > alpha1 0, texel 0 index 1 (0), texel 1 index 2 (6/7).
    Bytes bc3Block = {255, 0, 0x11, 0, 0, 0, 0, 0};
    bc3Block.insert(bc3Block.end(), redBlue.begin(), redBlue.end());
    EditorDdsTexture bc3;
    file = BuildDds(4, 4, "DXT5", 1, bc3Block);
    DecodeEditorDdsTexture(file.data(), file.size(), bc3);
    failures += Check(DecompressEditorBlockTexture(bc3, 1024) && bc3.bytes[3] == 0 &&
        bc3.bytes[4 + 3] == 219 && bc3.bytes[2 * 4 + 3] == 255,
        "BC3 interpolates eight alpha levels");
    failures += Check(!DecompressEditorBlockTexture(bc3, 8) || bc3.format == EditorTextureFormat::BGRA8,
        "decoded size limit applies before decoding");

    // A single-level BC texture is decoded once and gets a chain; a texture
    // with source levels keeps them untouched.
    EditorDdsTexture singleBc;
    Bytes eight;
    for (int i = 0; i < 4; ++i) eight.insert(eight.end(), redBlue.begin(), redBlue.end());
    file = BuildDds(8, 8, "DXT1", 1, eight);
    DecodeEditorDdsTexture(file.data(), file.size(), singleBc);
    failures += Check(GenerateEditorTextureMips(singleBc) && singleBc.decompressedFromBlocks &&
        singleBc.generatedMips && singleBc.mips.size() == 4 && singleBc.format == EditorTextureFormat::BGRA8,
        "a single-level BC1 texture becomes a decoded BGRA8 chain");
    // Transparency is read from the blocks: BC1 index 3 in three-color mode,
    // BC2 nibbles below 15, BC3 interpolated alpha below 255.
    const auto block = [](EditorTextureFormat format, std::uint32_t width, std::uint32_t height,
        const Bytes& bytes)
    {
        EditorDdsTexture texture;
        texture.format = format;
        texture.width = width; texture.height = height;
        texture.bytes = bytes;
        texture.mips.push_back({width, height, 0, 0, bytes.size()});
        return texture;
    };
    Bytes cutoutBc1;
    for (int i = 0; i < 4; ++i) cutoutBc1.insert(cutoutBc1.end(), blueRed.begin(), blueRed.end());
    EditorDdsTexture cutout = block(EditorTextureFormat::BC1, 8, 8, cutoutBc1);
    failures += Check(EditorTextureHasTransparentTexels(cutout) && GenerateEditorTextureMips(cutout) &&
        !cutout.generatedMips && cutout.format == EditorTextureFormat::BC1 && cutout.bytes == cutoutBc1,
        "a single-level BC1 cutout stays compressed with its one level");
    const Bytes threeColorOpaque = {0x1f, 0x00, 0x00, 0xf8, 0x00, 0x00, 0x00, 0x00};
    const Bytes outsideOnly = {0x1f, 0x00, 0x00, 0xf8, 0xf0, 0xf0, 0xff, 0xff};
    failures += Check(!EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC1, 4, 4, threeColorOpaque)) &&
        !EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC1, 4, 4, redBlue)) &&
        !EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC1, 2, 2, outsideOnly)) &&
        EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC1, 4, 4, outsideOnly)),
        "BC1 counts index 3 only in three-color mode and only inside the image");
    Bytes opaqueBc2(8, 0xff);
    opaqueBc2.insert(opaqueBc2.end(), redBlue.begin(), redBlue.end());
    Bytes opaqueBc3 = {255, 255, 0, 0, 0, 0, 0, 0};
    opaqueBc3.insert(opaqueBc3.end(), redBlue.begin(), redBlue.end());
    failures += Check(EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC2, 4, 4, bc2Block)) &&
        !EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC2, 4, 4, opaqueBc2)) &&
        EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC3, 4, 4, bc3Block)) &&
        !EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC3, 4, 4, opaqueBc3)) &&
        !EditorTextureHasTransparentTexels(block(EditorTextureFormat::BC1, 8, 8, threeColorOpaque)),
        "BC2 and BC3 alpha are read per texel; a truncated level reports none");
    EditorDdsTexture chain;
    Bytes chainBytes;
    for (int i = 0; i < 7; ++i) chainBytes.insert(chainBytes.end(), redBlue.begin(), redBlue.end());
    file = BuildDds(8, 8, "DXT1", 4, chainBytes);
    DecodeEditorDdsTexture(file.data(), file.size(), chain);
    const Bytes before = chain.bytes;
    failures += Check(GenerateEditorTextureMips(chain) && !chain.generatedMips &&
        chain.format == EditorTextureFormat::BC1 && chain.bytes == before && chain.sourceMipLevels == 4,
        "source mip chains stay authoritative");
    return failures;
}

int CatalogTests(const std::filesystem::path& root)
{
    int failures = 0;
    const auto first = root / "textures-a";
    const auto second = root / "textures-b";
    const Bytes dds = BuildDds(4, 4, "DXT1", 1, Bc1Block());
    Write(first / "prop" / "Fence.DDS", dds);
    Write(first / "floor" / "tile.dds", dds);
    Write(first / "floor" / "readme.txt", Bytes{'x'});
    Write(first / "broken.dds", Bytes(10, 0));
    Write(second / "prop" / "other.dds", dds);
    Write(root / "outside.dds", dds);

    EditorHistoricalTextureCatalog catalog;
    failures += Check(catalog.Resolve("prop\\fence").status ==
        EditorTextureResolutionStatus::NoCatalog, "an unbuilt catalog resolves nothing");
    std::string reason;
    failures += Check(catalog.Build(first, &reason) && catalog.Statistics().textures == 3 &&
        catalog.Statistics().collisions == 0, "catalog indexes only .dds files");
    const auto fence = catalog.Resolve("Prop/FENCE");
    failures += Check(fence.status == EditorTextureResolutionStatus::Resolved &&
        fence.id == "prop\\fence", "references resolve case- and separator-insensitively");
    failures += Check(catalog.Resolve("prop\\missing").status ==
        EditorTextureResolutionStatus::Missing, "absent textures are missing");
    failures += Check(catalog.Resolve("..\\outside").status ==
        EditorTextureResolutionStatus::InvalidReference, "traversal references are invalid");
    EditorDdsTexture texture;
    failures += Check(LoadEditorHistoricalTexture(catalog.Root(), fence.relativePath, texture) ==
        EditorTextureLoadStatus::Loaded && texture.width == 4, "a resolved texture loads");
    failures += Check(LoadEditorHistoricalTexture(catalog.Root(),
        catalog.Resolve("broken").relativePath, texture) == EditorTextureLoadStatus::Malformed,
        "a malformed texture reports Malformed");
    failures += Check(LoadEditorHistoricalTexture(catalog.Root(), "..\\outside.dds", texture) ==
        EditorTextureLoadStatus::InvalidReference, "loads cannot leave the texture root");
    failures += Check(LoadEditorHistoricalTexture(catalog.Root(), root / "outside.dds", texture) ==
        EditorTextureLoadStatus::InvalidReference, "absolute load paths are refused");
    failures += Check(LoadEditorHistoricalTexture(catalog.Root(), "prop\\gone.dds", texture) ==
        EditorTextureLoadStatus::Missing, "missing files report Missing");

    const auto generation = catalog.Generation();
    failures += Check(catalog.Build(second) && catalog.Generation() != generation &&
        catalog.Resolve("prop\\fence").status == EditorTextureResolutionStatus::Missing &&
        catalog.Resolve("prop\\other").status == EditorTextureResolutionStatus::Resolved,
        "changing the root replaces the index and its generation");
    failures += Check(!catalog.Build(root / "absent") && !catalog.IsBuilt(),
        "an absent root leaves the catalog unbuilt");

    catalog.BuildFromListing(first, {"prop\\Fence.dds", "PROP\\fence.dds", "a\\b.dds"});
    failures += Check(catalog.Statistics().collisions == 1 &&
        catalog.Resolve("prop\\fence").status == EditorTextureResolutionStatus::Ambiguous &&
        catalog.Resolve("a\\b").status == EditorTextureResolutionStatus::Resolved,
        "case-only collisions are ambiguous, never guessed");

    std::error_code error;
    std::filesystem::create_directory_symlink(second, first / "linked", error);
    if (!error)
    {
        failures += Check(catalog.Build(first) && catalog.Statistics().skippedLinks == 1 &&
            catalog.Resolve("linked\\prop\\other").status ==
                EditorTextureResolutionStatus::Missing, "directory links are not followed");
        std::filesystem::remove(first / "linked", error);
    }
    else
        std::cout << "note: directory symlink test skipped (creation not permitted)\n";
    return failures;
}

int GameDataRootTests(const std::filesystem::path& root)
{
    int failures = 0;
    const Bytes dds = BuildDds(4, 4, "DXT1", 1, Bc1Block());
    Write(root / "sdk" / "objects" / "a.object", Bytes{'x'});
    Write(root / "sdk" / "gamedata" / "textures" / "det" / "grass.dds", dds);
    Write(root / "sdk" / "gamedata_unpacked" / "textures" / "prop" / "fence.dds", dds);
    Write(root / "sdk" / "gamedata_unpacked" / "shaders.xr",
        editor_test_objects::StandardShaderLibrary());
    Write(root / "sdk" / "gamedata_unpacked" / "shaders_xrlc.xr",
        editor_test_objects::StandardCompilerShaderLibrary());

    const auto candidates = FindEditorGameDataRootCandidates(root / "sdk" / "objects");
    failures += Check(candidates.size() == 2 &&
        candidates[0].filename() == "gamedata_unpacked" && candidates[1].filename() == "gamedata",
        "candidates with shaders.xr precede texture-only candidates");
    failures += Check(FindEditorGameDataRootCandidates({}).empty(),
        "no Object Library root means no candidates");

    std::filesystem::path gameData, textures;
    failures += Check(ResolveEditorGameDataRootSelection(root / "sdk" / "gamedata", gameData, textures) &&
        textures.filename() == "textures" && gameData.filename() == "gamedata",
        "a game-data folder resolves to its textures folder");
    failures += Check(ResolveEditorGameDataRootSelection(root / "sdk" / "gamedata" / "textures",
        gameData, textures) && gameData.filename() == "gamedata",
        "selecting the textures folder itself resolves to its parent");
    failures += Check(!ResolveEditorGameDataRootSelection(root / "sdk" / "objects", gameData, textures) &&
        !ResolveEditorGameDataRootSelection(root / "absent", gameData, textures),
        "folders without textures are rejected");

    EditorGameDataRoot complete;
    const auto& report = complete.Configure(root / "sdk" / "gamedata_unpacked");
    failures += Check(report.Usable() && report.shadersLoaded && report.blenders == 11 &&
        report.textures.textures == 1, "a complete root indexes textures and loads shaders.xr");
    EditorHistoricalSurface surface;
    surface.shader = "def_aref"; surface.texture = "prop\\fence";
    failures += Check(complete.ResolveMaterial(surface).alphaMode == EditorMaterialAlphaMode::AlphaTest,
        "materials resolve through the configured shaders.xr");
    // def_kolizion: collision only; the game never draws the surface.
    surface.compilerShader = "def_shaders\\def_kolizion";
    const EditorHistoricalMaterial collision = complete.ResolveMaterial(surface);
    surface.compilerShader = "default";
    const EditorHistoricalMaterial rendered = complete.ResolveMaterial(surface);
    surface.compilerShader = "not_in_library";
    const EditorHistoricalMaterial unknown = complete.ResolveMaterial(surface);
    failures += Check(report.compilerShadersLoaded && report.compilerShaders == 2 &&
        report.Summary().find("2 compiler shaders") != std::string::npos &&
        collision.gameInvisible && collision.compilerShaderKnown && collision.compilerShaderFlags == 0x09 &&
        collision.alphaMode == EditorMaterialAlphaMode::AlphaTest &&
        !rendered.gameInvisible && rendered.compilerShaderKnown &&
        !unknown.gameInvisible && !unknown.compilerShaderKnown,
        "shaders_xrlc.xr marks surfaces without flRendering as game-invisible, nothing else");
    surface.compilerShader = "def_shaders\\def_kolizion";
    failures += Check(complete.IsGameInvisible(surface) &&
        EditorHomOccluderMaterial(collision).gameInvisible,
        "the quick check agrees; HOM surfaces are game-invisible too");

    EditorGameDataRoot texturesOnly;
    const std::size_t generation = texturesOnly.Generation();
    texturesOnly.Configure(root / "sdk" / "gamedata");
    failures += Check(texturesOnly.IsUsable() && !texturesOnly.Report().shadersLoaded &&
        !texturesOnly.Report().shaderReason.empty() && texturesOnly.Generation() != generation,
        "a root without shaders.xr keeps textures usable and says why");
    failures += Check(texturesOnly.ResolveMaterial(surface).status ==
        EditorMaterialStatus::NoShaderLibrary, "materials report the missing shader library");
    texturesOnly.Configure({});
    failures += Check(!texturesOnly.IsUsable() && !texturesOnly.Report().configured,
        "an empty selection clears the root");
    return failures;
}

template <typename Done>
void Spin(EditorTextureWorkingSet& set, Done done)
{
    for (int spin = 0; spin < 2000 && !done(); ++spin)
    {
        set.Pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

int TextureWorkingSetTests(const std::filesystem::path& root)
{
    int failures = 0;
    const auto textures = root / "gamedata" / "textures";
    const Bytes dds = BuildDds(4, 4, "DXT1", 1, Bc1Block());
    for (const char* name : {"a", "b", "c", "d"})
        Write(textures / (std::string(name) + ".dds"), dds);
    Write(textures / "cube.dds", BuildDds(4, 4, "DXT1", 1, Bc1Block(), 0, 0, 0, 0, 0, 0xfe00));
    EditorGameDataRoot gameData;
    gameData.Configure(root / "gamedata");

    EditorTextureWorkingSet unbound;
    unbound.Request("a", false, 0);
    failures += Check(unbound.Find("a") && unbound.Find("a")->state == EditorTextureState::Unavailable &&
        !unbound.HasPendingWork(), "without a root requests are unavailable, not queued");

    EditorTextureWorkingSet set;
    set.Bind(&gameData);
    set.Request("missing", false, 0);
    set.Request("..\\a", false, 0);
    failures += Check(set.Find("missing")->state == EditorTextureState::Missing &&
        set.Find("..\\a")->state == EditorTextureState::InvalidReference,
        "missing and unsafe references settle immediately");
    set.Request("a", false, 5);
    set.Request("b", false, 1);
    set.Request("c", true, 9);
    set.Request("cube", false, 7);
    set.LoadQueuedNow();
    const auto* a = set.Find("a");
    failures += Check(a && a->state == EditorTextureState::Ready && a->width == 4 &&
        a->sourceFormat == "DXT1" && a->generatedMips && a->decompressedFromBlocks &&
        a->mipLevels == 3 && set.Statistics().readyBytes == 3 * (64 + 16 + 4),
        "queued textures decode into CPU memory");
    failures += Check(set.Find("cube")->state == EditorTextureState::Unsupported,
        "cube maps are reported unsupported");
    failures += Check(set.Statistics().loads == 4 && set.Statistics().queued == 0,
        "every queued texture was loaded once");

    set.MarkResident("a");
    failures += Check(set.Find("a")->state == EditorTextureState::Resident &&
        set.Find("a")->texture.bytes.empty() && set.Statistics().readyBytes == 2 * (64 + 16 + 4),
        "residency releases CPU texels");
    set.Request("d", false, 0);
    const std::size_t generation = set.Generation();
    set.Reset();
    failures += Check(set.Generation() != generation && set.Find("a") &&
        !set.Find("b") && !set.Find("d") && !set.Find("missing") &&
        set.Statistics().readyBytes == 0 && !set.HasPendingWork(),
        "a new working set keeps resident textures and drops everything else");
    set.MarkEvicted("a");
    failures += Check(!set.Find("a"), "evicted textures are forgotten");

    // Priority: with one loader slot the selected texture goes first, then
    // the lowest rank.
    EditorTextureWorkingSetLimits serial;
    serial.maximumInFlight = 1;
    EditorTextureWorkingSet ordered(serial);
    ordered.Bind(&gameData);
    ordered.Request("a", false, 5);
    ordered.Request("b", false, 1);
    ordered.Request("c", true, 9);
    std::vector<std::string> sequence;
    Spin(ordered, [&]
    {
        for (const char* id : {"a", "b", "c"})
        {
            const EditorTextureState state = ordered.Find(id)->state;
            if (state != EditorTextureState::Queued &&
                std::find(sequence.begin(), sequence.end(), id) == sequence.end())
                sequence.push_back(id);
        }
        return !ordered.HasPendingWork();
    });
    failures += Check(sequence == std::vector<std::string>({"c", "b", "a"}),
        "the loader thread takes selected, then nearest textures first");
    failures += Check(ordered.Statistics().ready == 3, "background loads complete through Pump");

    // Decoded-but-not-uploaded texels pause loading at the limit.
    EditorTextureWorkingSetLimits tight;
    tight.maximumReadyBytes = 8;
    tight.maximumInFlight = 1;
    EditorTextureWorkingSet bounded(tight);
    bounded.Bind(&gameData);
    bounded.Request("a", false, 0);
    bounded.Request("b", false, 1);
    Spin(bounded, [&] { return bounded.Statistics().ready != 0 && bounded.InFlight() == 0; });
    bounded.Pump();
    failures += Check(bounded.Statistics().ready == 1 && bounded.Statistics().queued == 1,
        "loading pauses while decoded texels exceed the limit");
    bounded.MarkResident("a");
    Spin(bounded, [&] { return bounded.Statistics().ready != 0; });
    failures += Check(bounded.Statistics().ready == 1 && bounded.Statistics().resident == 1,
        "uploading frees room for the next load");

    // Reconfiguring the root invalidates every record.
    gameData.Configure(root / "gamedata");
    bounded.Request("c", false, 0);
    failures += Check(!bounded.Find("a") && !bounded.Find("b") && bounded.Find("c"),
        "a root change clears the working set");
    return failures;
}

int UvTests(const std::filesystem::path& root)
{
    int failures = 0;
    std::vector<SurfaceSpec> surfaces(2);
    surfaces[0].name = "wall"; surfaces[0].texture = "prop\\fence";
    surfaces[1].name = "floor"; surfaces[1].texture = "floor\\tile"; surfaces[1].flags = 1;
    MeshSpec quad{{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}, {{0, 1, 2}, {0, 2, 3}}};
    quad.cornerUvs = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
    MeshSpec seam = quad;
    seam.cornerUvs = {{0, 0}, {1, 0}, {1, 1}, {0.5f, 0.5f}, {0.25f, 0.25f}, {0, 1}};
    seam.faceSurface = {0, 1};
    MeshSpec weighted = quad; weighted.weightMapFirst = true;
    MeshSpec corrupt = quad; corrupt.corruptVmrefFace = 1;
    MeshSpec unknown = quad; unknown.unknownSurfaceName = "nonexistent";
    Write(root / "quad.object", BuildObject({quad}, false, 0x0011, surfaces));
    Write(root / "seam.object", BuildObject({seam}, false, 0x0011, surfaces));
    Write(root / "weighted.object", BuildObject({weighted}, false, 0x0011, surfaces));
    Write(root / "corrupt.object", BuildObject({corrupt}, false, 0x0011, surfaces));
    Write(root / "unknown.object", BuildObject({unknown}, false, 0x0011, surfaces));
    Write(root / "legacy.object", BuildObject({quad}, false, 0x0011, surfaces, 0x0905));
    Bytes mislabeled = BuildObject({quad}, false, 0x0011, surfaces);
    mislabeled[8 + 10 + 12 + 16] = 0x06;  // SURFACES3 payload labelled SURFACES2
    Write(root / "mislabeled.object", mislabeled);
    Write(root / "plain.object", BuildObject({MeshSpec{quad.positions, quad.triangles}}));

    EditorStaticMeshDecoder decoder;
    std::string reason;
    auto decode = [&](const char* id, const char* file, const MeshSpec& spec,
        EditorStaticAssetGeometry& geometry)
    { return decoder.Decode(root, Asset(id, file, {spec}), geometry, &reason); };

    EditorStaticAssetGeometry geometry;
    failures += Check(decode("quad", "quad.object", quad, geometry) ==
        EditorStaticGeometryDecodeStatus::Decoded && geometry.surfaces.size() == 2 &&
        geometry.uvMeshes == 1 && geometry.uvSplitMeshes == 0, "one-surface UV quad decodes");
    if (geometry.meshes.size() == 1)
    {
        const auto& mesh = geometry.meshes[0];
        failures += Check(mesh.uvStatus == EditorMeshUvStatus::Available &&
            mesh.uvMapCount == 1 && mesh.buffer.cornerUvs.size() == 6 &&
            mesh.buffer.renderVertices.size() == 4, "shared UVs keep vertices shared");
        const auto& corner = mesh.buffer.renderVertices[mesh.buffer.renderTriangles[1].c];
        failures += Check(corner.uv.u == 0.0f && corner.uv.v == 1.0f &&
            corner.position.y == 1.0f, "render vertices carry their corner UV");
        failures += Check(mesh.faceSurfaces == std::vector<std::uint32_t>({0, 0}) &&
            mesh.unassignedFaces == 0, "faces map to their SFACE surface");
    }
    EditorStaticAssetGeometry repeat;
    decode("quad", "quad.object", quad, repeat);
    failures += Check(repeat.meshes.size() == 1 && geometry.meshes.size() == 1 &&
        repeat.meshes[0].buffer.renderVertices.size() == geometry.meshes[0].buffer.renderVertices.size() &&
        std::memcmp(repeat.meshes[0].buffer.renderVertices.data(),
            geometry.meshes[0].buffer.renderVertices.data(),
            geometry.meshes[0].buffer.renderVertices.size() * sizeof(EditorGeometryRenderVertex)) == 0,
        "UV decoding is deterministic");

    failures += Check(decode("seam", "seam.object", seam, geometry) ==
        EditorStaticGeometryDecodeStatus::Decoded && geometry.uvSplitMeshes == 1 &&
        geometry.meshes.size() == 1 && geometry.meshes[0].buffer.renderVertices.size() == 6 &&
        geometry.meshes[0].faceSurfaces == std::vector<std::uint32_t>({0, 1}),
        "UV seams split render vertices and two surfaces stay separate");
    failures += Check(decode("weighted", "weighted.object", weighted, geometry) ==
        EditorStaticGeometryDecodeStatus::Decoded && geometry.uvMeshes == 1 &&
        geometry.meshes.size() == 1 && geometry.meshes[0].buffer.cornerUvs.size() == 6 &&
        geometry.meshes[0].buffer.cornerUvs[4].u == 1.0f,
        "weight-map entries before the UV entry are skipped");
    failures += Check(decode("corrupt", "corrupt.object", corrupt, geometry) ==
        EditorStaticGeometryDecodeStatus::Decoded && geometry.uvFailedMeshes == 1 &&
        geometry.meshes.size() == 1 && geometry.meshes[0].uvStatus == EditorMeshUvStatus::Invalid &&
        geometry.meshes[0].buffer.cornerUvs.empty() && !geometry.diagnostics.empty(),
        "an invalid VMREF disables UVs for the mesh but keeps its geometry");
    failures += Check(decode("unknown", "unknown.object", unknown, geometry) ==
        EditorStaticGeometryDecodeStatus::Decoded && geometry.unassignedFaces == 2 &&
        geometry.meshes.size() == 1 && geometry.meshes[0].unknownSurfaceRecords == 1,
        "unknown SFACE surfaces leave faces unassigned");
    failures += Check(decode("legacy", "legacy.object", quad, geometry) ==
        EditorStaticGeometryDecodeStatus::Decoded && geometry.surfaces.size() == 2 &&
        geometry.surfaces[1].sourceChunk == 0x0905 && geometry.surfaces[1].TwoSided(),
        "legacy surface chunks feed face assignment");
    failures += Check(decode("mislabeled", "mislabeled.object", quad, geometry) ==
        EditorStaticGeometryDecodeStatus::Decoded && geometry.surfaces.empty() &&
        geometry.unassignedFaces == 2, "malformed surfaces leave geometry renderable");
    failures += Check(decode("plain", "plain.object", MeshSpec{quad.positions, quad.triangles},
        geometry) == EditorStaticGeometryDecodeStatus::Decoded && geometry.uvFailedMeshes == 1 &&
        geometry.meshes.size() == 1 && geometry.meshes[0].uvStatus == EditorMeshUvStatus::Missing,
        "corners without a UV entry report Missing");
    return failures;
}

// textures.ltx metadata: [association] and [specification] as parsed by
// build-1935 CResourceManager / CTexture::Preload, CRLF or LF, comments.
int DescriptionTests()
{
    int failures = 0;
    EditorTextureDescriptions ltx;
    ltx.Parse("[association]\r\n"
        "    Crete\\Crete_Plitka2 = crete\\crete_plitka2_detail, 4.000000, usage[diffuse]\r\n"
        "    ston/wall = det\\det_stoune, 2.5, usage[bump] ; comment\r\n"
        "    ..\\bad = x, 1, usage[diffuse]\r\n"
        "\n[Specification]\n"
        "    act\\act_arm_1 = bump_mode[use:act\\act_arm_1_bump], material[0.50]\n"
        "    $details = bump_mode[autogen:0.050], material[1.00]\n");
    const EditorTextureAssociation* plitka = ltx.FindAssociation("crete\\crete_plitka2");
    const EditorTextureAssociation* wall = ltx.FindAssociation("ston\\wall");
    failures += Check(ltx.IsLoaded() && ltx.AssociationCount() == 2 && plitka &&
        plitka->detail == "crete\\crete_plitka2_detail" && plitka->scale == 4.0f &&
        plitka->usage == "diffuse" && wall && wall->scale == 2.5f && wall->usage == "bump",
        "associations keep detail, scale and usage under normalized IDs");
    const EditorTextureSpecification* arm = ltx.FindSpecification("act\\act_arm_1");
    failures += Check(ltx.SpecificationCount() == 2 && arm &&
        arm->bumpMode == "use:act\\act_arm_1_bump" && arm->material == 0.5f &&
        ltx.FindSpecification("$details") && !ltx.FindAssociation("act\\act_arm_1"),
        "specifications keep bump mode and material");
    ltx.Clear();
    failures += Check(!ltx.IsLoaded() && !ltx.FindAssociation("ston\\wall"), "descriptions clear");
    failures += Check(!ltx.Load(std::filesystem::path("absent-textures.ltx")) && !ltx.IsLoaded(),
        "an absent textures.ltx is reported, not fatal");
    return failures;
}

// "<id>.seq" texture sequences as CTexture::Load reads them: precedence over
// "<id>.dds", frames cut at their first '.', missing frames skipped.
int SequenceTests(const std::filesystem::path& root)
{
    int failures = 0;
    const EditorTextureSequence parsed = ParseEditorTextureSequence(
        "CYCLED\r\n15\r\nwater\\pool_000.tga\r\n\r\n  water\\pool_001.tga \t\r\n\r\nlast");
    failures += Check(parsed.cycled && parsed.framesPerSecond == 15 && parsed.frames.size() == 3 &&
        parsed.frames[1] == "water\\pool_001.tga" && parsed.frames[2] == "last",
        "sequences parse cycled, rate and trimmed frames with r_string line rules");
    const EditorTextureSequence plain = ParseEditorTextureSequence("cycled \n12\nx.tga\n");
    failures += Check(!plain.cycled && plain.framesPerSecond == 0 && plain.frames.size() == 2,
        "only an exact \"cycled\" line marks a cycled sequence");

    EditorHistoricalTextureCatalog catalog;
    catalog.BuildFromListing(root, {"water/pool.dds", "water/pool_001.dds", "water/pool_002.dds",
        "movie/intro.dds", "other.dds"});
    catalog.AddSequence("water/pool.seq", ParseEditorTextureSequence(
        "cycled\n15\nwater\\pool_000.tga\nwater\\pool_001.tga\nwater\\pool_002.tga\n"));
    catalog.AddSequence("water/dotted.seq", ParseEditorTextureSequence("5\nwater\\pool_002.v2.tga\n"));
    catalog.AddSequence("water/empty.seq", ParseEditorTextureSequence("5\nwater\\absent.tga\n"));
    catalog.AddSequence("water/twice.seq", ParseEditorTextureSequence("5\nother.tga\n"));
    catalog.AddSequence("WATER/Twice.seq", ParseEditorTextureSequence("5\nother.tga\n"));
    catalog.AddVideo("movie/intro.avi");
    const EditorTextureResolution pool = catalog.Resolve("Water/Pool");
    failures += Check(pool.status == EditorTextureResolutionStatus::Resolved &&
        pool.relativePath == std::filesystem::path("water/pool_001.dds") && pool.sequence.present &&
        pool.sequence.frameIndex == 1 && pool.sequence.skipped == 1 && pool.sequence.frames == 3 &&
        pool.sequence.framesPerSecond == 15 && pool.sequence.cycled &&
        pool.sequence.frame == "water\\pool_001.tga",
        "a sequence wins over the same-named .dds and shows its first frame that has a .dds");
    failures += Check(DescribeEditorTextureSequenceFrame(pool.sequence) ==
        "frame 2 of 3 (water\\pool_001.tga), 15 fps, cycled, 1 earlier frame(s) without a .dds",
        "the shown frame is described");
    const EditorTextureResolution dotted = catalog.Resolve("water\\dotted");
    failures += Check(dotted.status == EditorTextureResolutionStatus::Resolved &&
        dotted.relativePath == std::filesystem::path("water/pool_002.dds"),
        "frame names are cut at their first '.' (CRender::texture_load)");
    const EditorTextureResolution empty = catalog.Resolve("water\\empty");
    failures += Check(empty.status == EditorTextureResolutionStatus::Missing && !empty.sequence.present &&
        empty.reason.find("none has a .dds") != std::string::npos,
        "a sequence without loadable frames is missing; no other texture is substituted");
    failures += Check(catalog.Resolve("water\\twice").status == EditorTextureResolutionStatus::Ambiguous,
        "case-only duplicate sequences are ambiguous");
    failures += Check(catalog.Resolve("movie\\intro").status == EditorTextureResolutionStatus::Unsupported &&
        catalog.Resolve("other").status == EditorTextureResolutionStatus::Resolved &&
        !catalog.Resolve("other").sequence.present &&
        catalog.Statistics().sequences == 4 && catalog.Statistics().videos == 1,
        "videos take precedence and are unsupported; plain textures are unchanged");

    // From disk, through the game-data root and the texture working set.
    const auto textures = root / "gamedata" / "textures";
    Write(root / "gamedata" / "shaders.xr", editor_test_objects::StandardShaderLibrary());
    Write(textures / "fx" / "anim_001.dds", BuildDds(4, 4, "DXT1", 1, Bc1Block()));
    Write(textures / "fx" / "anim.dds", BuildDds(8, 8, "DXT1", 1, Bytes(4 * 8, 0)));
    const std::string seq = "15\r\nfx\\anim_000.tga\r\nfx\\anim_001.tga\r\n";
    Write(textures / "fx" / "anim.seq", Bytes(seq.begin(), seq.end()));
    EditorGameDataRoot gameData;
    gameData.Configure(root / "gamedata");
    const EditorTextureResolution animated = gameData.Textures().Resolve("fx\\anim");
    failures += Check(gameData.Report().textures.sequences == 1 && animated.sequence.present &&
        animated.relativePath == std::filesystem::path("fx/anim_001.dds"),
        "building a catalog reads .seq files");
    EditorTextureWorkingSet set;
    set.Bind(&gameData);
    set.Request("fx\\anim", false, 0);
    set.LoadQueuedNow();
    const EditorTextureRecord* record = set.Find("fx\\anim");
    failures += Check(record && record->state == EditorTextureState::Ready && record->width == 4 &&
        record->sequence.present && record->sequence.frameIndex == 1,
        "the working set loads the sequence frame, not the same-named 8x8 .dds");
    EditorHistoricalSurface surface;
    surface.name = "s"; surface.shader = "default"; surface.texture = "fx\\anim";
    const EditorHistoricalMaterial material = gameData.ResolveMaterial(surface);
    failures += Check(material.status == EditorMaterialStatus::Resolved &&
        material.fidelity == EditorMaterialFidelity::Approximate &&
        material.fidelityNote.find("animated sequence fx\\anim.seq") != std::string::npos,
        "a sequence texture makes the material approximate (first frame, no animation)");
    surface.texture = "fx\\anim_001";
    failures += Check(gameData.ResolveMaterial(surface).fidelity == EditorMaterialFidelity::Exact,
        "a plain texture keeps exact fidelity");
    return failures;
}

// Material Inspector model: read-only slot descriptions from decoded
// geometry, shaders.xr, the texture catalog and the working set.
int InspectionTests(const std::filesystem::path& root)
{
    int failures = 0;
    Write(root / "gamedata" / "shaders.xr", editor_test_objects::StandardShaderLibrary());
    Write(root / "gamedata" / "textures" / "test" / "red.dds", BuildDds(4, 4, "DXT1", 1, Bc1Block()));
    Write(root / "gamedata" / "textures" / "test" / "gray.dds", BuildDds(4, 4, "DXT1", 1, Bc1Block()));
    const std::string ltx = "[association]\ntest\\red = test\\gray, 3.0, usage[diffuse]\n"
        "[specification]\ntest\\red = bump_mode[none], material[1.00]\n";
    Write(root / "gamedata" / "textures" / "textures.ltx", Bytes(ltx.begin(), ltx.end()));
    std::vector<SurfaceSpec> surfaces(3);
    surfaces[0].name = "body"; surfaces[0].shader = "default"; surfaces[0].texture = "test\\red";
    surfaces[1].name = "mark"; surfaces[1].shader = "effects\\wallmark"; surfaces[1].texture = "test\\nothing";
    surfaces[2].name = "road"; surfaces[2].shader = "levels\\asfalt"; surfaces[2].texture = "test\\gray";
    surfaces[2].flags = 1;
    MeshSpec quad{{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}}, {{0, 1, 2}, {0, 2, 3}}};
    quad.cornerUvs = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};
    quad.faceSurface = {0, 1};
    Write(root / "objects" / "prop.object", BuildObject({quad}, false, 0x0011, surfaces));

    EditorStaticAssetGeometry geometry;
    std::string reason;
    EditorStaticMeshDecoder decoder;
    failures += Check(decoder.Decode(root / "objects", Asset("prop", "prop.object", {quad}), geometry, &reason) ==
        EditorStaticGeometryDecodeStatus::Decoded, "inspection fixture decodes");
    EditorGameDataRoot gameData;
    gameData.Configure(root / "gamedata");
    EditorTextureWorkingSet textures;
    textures.Bind(&gameData);
    textures.Request("test\\red", false, 0);
    textures.LoadQueuedNow();
    const std::size_t records = textures.Statistics().records;

    const EditorMaterialInspection inspection =
        InspectEditorMaterials("prop", nullptr, &geometry, &gameData, &textures);
    failures += Check(inspection.slots.size() == 3 && inspection.geometryStatus == "decoded" &&
        inspection.meshes == 1 && inspection.triangles == 2 && !inspection.libraryEntry,
        "inspection lists every surface of the decoded asset");
    failures += Check(textures.Statistics().records == records && !textures.HasPendingWork(),
        "inspection requests no textures");
    if (inspection.slots.size() == 3)
    {
        const auto& body = inspection.slots[0];
        failures += Check(body.facesKnown && body.faces == 1 && body.meshes == 1 &&
            body.textureStatus == "Ready" && body.width == 4 && body.mipLevels == 3 &&
            body.generatedMips && body.sourceMipLevels == 1 && body.warnings.empty() &&
            body.material.blenderClass == "LM", "a resolved slot reports texture, mips and faces");
        failures += Check(gameData.Report().descriptionsLoaded &&
            body.ltxAssociation.find("detail test\\gray x3") == 0 &&
            body.ltxSpecification == "bump_mode[none] material[1]" &&
            body.material.detailReference.empty(),
            "textures.ltx is shown as metadata without adding a detail stage");
        const auto& mark = inspection.slots[1];
        const auto hasWarning = [](const EditorMaterialSlotInspection& slot, const char* text)
        {
            return std::any_of(slot.warnings.begin(), slot.warnings.end(),
                [text](const std::string& warning) { return warning.find(text) != std::string::npos; });
        };
        failures += Check(mark.material.alphaMode == EditorMaterialAlphaMode::Unsupported &&
            mark.textureStatus == "Missing" && hasWarning(mark, "Missing") &&
            hasWarning(mark, "Unsupported"), "an unsupported blender and a missing texture are warned");
        const auto& road = inspection.slots[2];
        failures += Check(road.faces == 0 && hasWarning(road, "no faces") &&
            road.textureStatus.find("not loaded") != std::string::npos && road.texturePath == "test/gray.dds" &&
            road.material.detailReference == "test\\detail" && hasWarning(road, "detail texture"),
            "an unused slot, an unloaded texture and a missing detail map are reported");
        const auto rows = DescribeEditorMaterialSlot(body);
        const auto row = [&rows](const char* key)
        {
            for (const auto& [name, value] : rows) if (name == key) return value;
            return std::string("<absent>");
        };
        failures += Check(row("Alpha Policy") == "opaque" && row("Sidedness") == "one-sided" &&
            row("Mip Levels").find("generated") != std::string::npos && row("Dimensions") == "4 x 4" &&
            row("Lighting").find("lit") == 0, "slot rows describe policy, sidedness and mips");
        const auto roadRows = DescribeEditorMaterialSlot(road);
        failures += Check(std::any_of(roadRows.begin(), roadRows.end(),
                [](const auto& entry) { return entry.first == "Detail Texture"; }) &&
            DescribeEditorMaterialAlphaPolicy(mark.material).find("unsupported") == 0,
            "detail and unsupported policies are described");
    }

    // Without a game-data root the shaders and textures stay unresolved.
    const EditorMaterialInspection bare = InspectEditorMaterials("prop", nullptr, &geometry, nullptr, nullptr);
    failures += Check(bare.slots.size() == 3 &&
        bare.slots[0].material.status == EditorMaterialStatus::NoShaderLibrary &&
        bare.slots[0].textureStatus.find("no game-data root") != std::string::npos,
        "without game data the inspector says what cannot be resolved");

    // Object Library entry without decoded geometry: faces are unknown.
    EditorObjectLibraryEntry entry;
    entry.referenceId = "prop";
    entry.sourceRelativeFile = "prop.object";
    entry.meshCount = 1;
    entry.surfaces = geometry.surfaces;
    const EditorMaterialInspection header = InspectEditorMaterials("prop", &entry, nullptr, &gameData, &textures);
    failures += Check(header.libraryEntry && header.slots.size() == 3 && !header.slots[0].facesKnown &&
        header.geometryStatus.find("not decoded") == 0 && header.sourceFile == "prop.object",
        "library entries are inspected from their surface records");
    const EditorMaterialInspection absent = InspectEditorMaterials("absent", nullptr, nullptr, &gameData, &textures);
    failures += Check(absent.slots.empty() && !absent.warnings.empty(), "an unknown asset has no slots");
    failures += Check(!inspection.homOccluder && geometry.objectFlags == 0,
        "ordinary objects are not HOM occluders");

    // eoHOM object: the decoder reports the flag and every slot is editor\wire.
    Write(root / "objects" / "hom.object", BuildObject({quad}, false, 0x0011, surfaces, 0x0907,
        EditorObjectHomFlag));
    EditorStaticAssetGeometry homGeometry;
    failures += Check(decoder.Decode(root / "objects", Asset("hom", "hom.object", {quad}), homGeometry,
        &reason) == EditorStaticGeometryDecodeStatus::Decoded &&
        homGeometry.objectFlags == EditorObjectHomFlag, "the decoder reads EOBJ_CHUNK_FLAGS");
    const EditorMaterialInspection homInspection =
        InspectEditorMaterials("hom", nullptr, &homGeometry, &gameData, &textures);
    failures += Check(homInspection.homOccluder && homInspection.slots.size() == 3 &&
        std::all_of(homInspection.slots.begin(), homInspection.slots.end(), [](const auto& slot)
        {
            return slot.material.homOccluder && slot.warnings.size() == (slot.faces ? 0u : 1u) &&
                slot.textureStatus.find("HOM occluder") != std::string::npos && slot.texturePath.empty();
        }), "a HOM object's slots report editor\\wire without texture warnings");
    EditorObjectLibraryEntry homEntry = entry;
    homEntry.flags = EditorObjectHomFlag;
    failures += Check(InspectEditorMaterials("hom", &homEntry, nullptr, &gameData, &textures).homOccluder,
        "the Object Library flag marks an undecoded HOM object");
    failures += Check(textures.Statistics().records == records,
        "HOM inspection requests no textures");
    return failures;
}
}

int RunEditorMaterialTests()
{
    int failures = 0;
    const auto unique = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    const auto root = std::filesystem::temp_directory_path() /
        ("xr-wx-materials-" + std::to_string(unique));
    failures += SurfaceTests();
    failures += ShaderLibraryTests();
    failures += ReferenceTests();
    failures += DdsTests();
    failures += MipTests();
    failures += CatalogTests(root / "catalog");
    failures += UvTests(root / "objects");
    failures += GameDataRootTests(root / "roots");
    failures += TextureWorkingSetTests(root / "workingset");
    failures += DescriptionTests();
    failures += SequenceTests(root / "sequences");
    failures += InspectionTests(root / "inspection");
    std::error_code error;
    std::filesystem::remove_all(root, error);
    return failures;
}

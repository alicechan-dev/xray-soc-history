#include "editor_render/EditorMaterialInspection.h"

#include "editor_assets/EditorGameDataRoot.h"
#include "editor_assets/EditorObjectLibrary.h"
#include "editor_render/EditorStaticMeshGeometry.h"
#include "editor_render/EditorTextureWorkingSet.h"

#include <sstream>

namespace
{
const char* YesNo(bool value) { return value ? "yes" : "no"; }

std::string Scale(float u, float v)
{
    std::ostringstream out;
    out << u << " x " << v;
    return out.str();
}

// Fills the texture fields from the working set when the viewport requested
// the texture, otherwise from the catalog alone (no file is opened).
void DescribeTexture(EditorMaterialSlotInspection& slot, const EditorGameDataRoot* gameData,
    const EditorTextureWorkingSet* textures)
{
    const EditorHistoricalMaterial& material = slot.material;
    if (material.homOccluder)
    {
        slot.textureStatus = "not drawn: HOM occluder (editor\\wire has no texture stage)";
        return;
    }
    if (material.whiteBase)
    {
        slot.textureStatus = "none: the blender's base stage is \"$null\" (diffuse only)";
        return;
    }
    if (material.textureReference.empty())
    {
        slot.textureStatus = "no texture reference";
        slot.warnings.push_back("surface has no texture reference");
        return;
    }
    if (material.textureId.empty())
    {
        slot.textureStatus = "invalid reference";
        slot.warnings.push_back("texture reference is not a valid relative path");
        return;
    }
    if (!gameData || !gameData->IsUsable())
    {
        slot.textureStatus = "unresolved: no game-data root configured";
        return;
    }
    const EditorTextureRecord* record = textures ? textures->Find(material.textureId) : nullptr;
    if (record)
    {
        slot.textureStatus = ToString(record->state);
        slot.texturePath = record->relativePath.generic_string();
        slot.width = record->width;
        slot.height = record->height;
        slot.mipLevels = record->mipLevels;
        slot.sourceMipLevels = record->sourceMipLevels;
        slot.generatedMips = record->generatedMips;
        slot.decompressedFromBlocks = record->decompressedFromBlocks;
        slot.textureFormat = record->sourceFormat;
        slot.mipNote = record->mipNote;
        slot.textureSequence = DescribeEditorTextureSequenceFrame(record->sequence);
        if (IsEditorTextureFailure(record->state))
            slot.warnings.push_back(std::string("texture ") + ToString(record->state) +
                (record->reason.empty() ? "" : ": " + record->reason));
        return;
    }
    const EditorTextureResolution resolved = gameData->Textures().Resolve(material.textureReference);
    if (resolved.status == EditorTextureResolutionStatus::Resolved)
    {
        slot.textureStatus = "resolved, not loaded (the asset is not drawn in the viewport)";
        slot.texturePath = resolved.relativePath.generic_string();
        slot.textureSequence = DescribeEditorTextureSequenceFrame(resolved.sequence);
        return;
    }
    slot.textureStatus = ToString(resolved.status);
    slot.warnings.push_back(std::string("texture ") + ToString(resolved.status) +
        (resolved.reason.empty() ? "" : ": " + resolved.reason));
}

void DescribeDetail(EditorMaterialSlotInspection& slot, const EditorGameDataRoot* gameData,
    const EditorTextureWorkingSet* textures)
{
    const EditorHistoricalMaterial& material = slot.material;
    if (material.detailReference.empty()) return;
    const EditorTextureRecord* record =
        textures && !material.detailTextureId.empty() ? textures->Find(material.detailTextureId) : nullptr;
    if (record) slot.detailStatus = ToString(record->state);
    else if (gameData && gameData->IsUsable())
        slot.detailStatus = ToString(gameData->Textures().Resolve(material.detailReference).status);
    else slot.detailStatus = "unresolved";
    if ((record && IsEditorTextureFailure(record->state)) ||
        (!record && slot.detailStatus != ToString(EditorTextureResolutionStatus::Resolved) &&
            gameData && gameData->IsUsable()))
        slot.warnings.push_back("detail texture " + material.detailReference + ": " +
            slot.detailStatus + " (drawn without the detail stage)");
}
} // namespace

std::string DescribeEditorMaterialAlphaPolicy(const EditorHistoricalMaterial& material)
{
    std::ostringstream out;
    switch (material.alphaMode)
    {
    case EditorMaterialAlphaMode::Opaque:
        out << "opaque";
        break;
    case EditorMaterialAlphaMode::AlphaTest:
        out << "alpha test (alpha > " << material.alphaReferenceValue << "/255), depth write";
        break;
    case EditorMaterialAlphaMode::AlphaTestBlend:
        out << "cutout: alpha test " << material.alphaReferenceValue
            << "/255 with " << ToString(material.blendOp) << " blending, drawn as alpha test";
        break;
    case EditorMaterialAlphaMode::Blend:
        out << ToString(material.blendOp) << " blending, sorted late pass, depth write "
            << (material.depthWrite ? "on" : "off");
        if (material.alphaTest) out << ", alpha test " << material.alphaReferenceValue << "/255";
        break;
    case EditorMaterialAlphaMode::Unsupported:
        out << "unsupported blender: drawn as the cyan fallback checker";
        break;
    }
    return out.str();
}

EditorMaterialInspection InspectEditorMaterials(const std::string& assetId,
    const EditorObjectLibraryEntry* entry, const EditorStaticAssetGeometry* geometry,
    const EditorGameDataRoot* gameData, const EditorTextureWorkingSet* textures)
{
    EditorMaterialInspection result;
    result.assetId = assetId;
    result.libraryEntry = entry != nullptr;
    if (entry) result.sourceFile = entry->sourceRelativeFile;
    else if (geometry) result.sourceFile = geometry->sourceRelativeFile;
    result.gameData = gameData && gameData->IsUsable() ? gameData->Report().Summary() :
        std::string("not configured: textures and shaders.xr cannot be resolved");
    if (!entry && !geometry)
    {
        result.geometryStatus = "unavailable";
        result.warnings.push_back("asset is not in the Object Library");
        return result;
    }

    const bool decoded = geometry && geometry->status == EditorStaticGeometryDecodeStatus::Decoded;
    result.homOccluder = (entry && (entry->flags & EditorObjectHomFlag)) ||
        (decoded && (geometry->objectFlags & EditorObjectHomFlag));
    const std::vector<EditorHistoricalSurface>& surfaces =
        decoded ? geometry->surfaces : (entry ? entry->surfaces : geometry->surfaces);
    result.slots.resize(surfaces.size());
    if (decoded)
    {
        result.geometryStatus = "decoded";
        result.meshes = geometry->meshes.size();
        result.triangles = geometry->totalTriangles;
        std::size_t available = 0, missing = 0, invalid = 0;
        for (const EditorStaticMeshGeometry& mesh : geometry->meshes)
        {
            result.unassignedFaces += mesh.unassignedFaces;
            available += mesh.uvStatus == EditorMeshUvStatus::Available ? 1u : 0u;
            missing += mesh.uvStatus == EditorMeshUvStatus::Missing ? 1u : 0u;
            invalid += mesh.uvStatus == EditorMeshUvStatus::Invalid ? 1u : 0u;
            std::vector<std::size_t> counts(surfaces.size(), 0);
            for (const std::uint32_t surface : mesh.faceSurfaces)
                if (surface < counts.size()) ++counts[surface];
            for (std::size_t i = 0; i < counts.size(); ++i)
            {
                if (!counts[i]) continue;
                result.slots[i].faces += counts[i];
                ++result.slots[i].meshes;
                if (mesh.uvStatus != EditorMeshUvStatus::Available) ++result.slots[i].meshesWithoutUv;
            }
        }
        std::ostringstream uv;
        uv << available << " of " << geometry->meshes.size() << " meshes have valid UVs";
        if (missing) uv << ", " << missing << " missing";
        if (invalid) uv << ", " << invalid << " invalid";
        result.uvStatus = uv.str();
        if (result.unassignedFaces)
            result.warnings.push_back(std::to_string(result.unassignedFaces) +
                " faces have no surface (drawn as the unassigned fallback)");
    }
    else
    {
        result.geometryStatus = geometry ? std::string("decode ") + ToString(geometry->status) :
            "not decoded (place the asset in the scene to count faces)";
        result.meshes = entry ? entry->meshCount : 0;
        if (entry)
        {
            std::size_t uvMeshes = 0;
            for (const auto& mesh : entry->meshes) uvMeshes += mesh.uvMapCount != 0 ? 1u : 0u;
            result.uvStatus = std::to_string(uvMeshes) + " of " + std::to_string(entry->meshes.size()) +
                " meshes have a UV vertex map (header only)";
        }
    }
    if (surfaces.empty()) result.warnings.push_back("no surface records");

    for (std::size_t i = 0; i < surfaces.size(); ++i)
    {
        EditorMaterialSlotInspection& slot = result.slots[i];
        slot.index = i;
        slot.surface = surfaces[i];
        slot.facesKnown = decoded;
        slot.material = gameData ? gameData->ResolveMaterial(slot.surface) :
            ResolveEditorHistoricalMaterial(slot.surface, nullptr);
        if (result.homOccluder) slot.material = EditorHomOccluderMaterial(std::move(slot.material));
        const EditorHistoricalMaterial& material = slot.material;
        if (material.status != EditorMaterialStatus::Resolved)
            slot.warnings.push_back(std::string("material ") + ToString(material.status) +
                (material.diagnostic.empty() ? "" : ": " + material.diagnostic));
        if (material.fidelity != EditorMaterialFidelity::Exact)
            slot.warnings.push_back(std::string(ToString(material.fidelity)) + " fidelity" +
                (material.fidelityNote.empty() ? "" : ": " + material.fidelityNote));
        DescribeTexture(slot, gameData, textures);
        DescribeDetail(slot, gameData, textures);
        if (gameData && !material.textureId.empty())
        {
            const EditorTextureDescriptions& ltx = gameData->Descriptions();
            if (const EditorTextureAssociation* association = ltx.FindAssociation(material.textureId))
            {
                std::ostringstream out;
                out << "detail " << association->detail << " x" << association->scale << " usage["
                    << association->usage << "] (game level passes only; not drawn by the editor path)";
                slot.ltxAssociation = out.str();
            }
            if (const EditorTextureSpecification* specification = ltx.FindSpecification(material.textureId))
            {
                std::ostringstream out;
                out << "bump_mode[" << specification->bumpMode << "] material[" << specification->material << "]";
                slot.ltxSpecification = out.str();
            }
        }
        if (decoded && slot.faces == 0)
            slot.warnings.push_back("no faces use this surface");
        if (slot.meshesWithoutUv)
            slot.warnings.push_back(std::to_string(slot.meshesWithoutUv) +
                " mesh(es) using this surface lack valid UVs (drawn as the no-UV fallback)");
    }
    return result;
}

std::vector<std::pair<std::string, std::string>> DescribeEditorMaterialSlot(
    const EditorMaterialSlotInspection& slot)
{
    const EditorHistoricalSurface& s = slot.surface;
    const EditorHistoricalMaterial& m = slot.material;
    std::vector<std::pair<std::string, std::string>> rows;
    const auto add = [&rows](const char* key, std::string value) { rows.emplace_back(key, std::move(value)); };
    add("Surface", "[" + std::to_string(slot.index) + "] " + s.name);
    add("Engine Shader", s.shader.empty() ? "(none)" : s.shader);
    add("Blender Class", m.blenderClass.empty() ? std::string("(") + ToString(m.status) + ")" : m.blenderClass);
    add("Material Status", ToString(m.status));
    add("Fidelity", std::string(ToString(m.fidelity)) + (m.fidelityNote.empty() ? "" : ": " + m.fidelityNote));
    if (!s.compilerShader.empty())
        add("Compiler Shader (xrLC)", s.compilerShader + (m.compilerShaderKnown ?
            " [" + DescribeEditorCompilerShaderFlags(m.compilerShaderFlags) + "]" : ""));
    if (m.gameInvisible && !m.homOccluder)
        add("In Game", "not drawn: the compiler shader has no Rendering flag (collision or "
            "shadow only); View > Show Game-Invisible Geometry hides it");
    if (!s.gameMaterial.empty()) add("Game Material", s.gameMaterial);
    add("Surface Texture", s.texture.empty() ? "(none)" : s.texture);
    if (m.textureFromBlender) add("Base Texture (blender)", m.textureReference);
    add("Texture Status", slot.textureStatus);
    if (!slot.texturePath.empty()) add("Texture File", slot.texturePath);
    if (!slot.textureSequence.empty())
        add("Texture Sequence", slot.textureSequence + "; shown at time 0, not animated");
    if (slot.width)
    {
        add("Dimensions", std::to_string(slot.width) + " x " + std::to_string(slot.height));
        add("Format", slot.textureFormat + (slot.decompressedFromBlocks ? " (decoded to BGRA8 for mips)" : ""));
        add("Mip Levels", std::to_string(slot.mipLevels) + (slot.generatedMips ?
            " (generated; source has " + std::to_string(slot.sourceMipLevels) + ")" : " (from file)"));
    }
    if (!slot.mipNote.empty()) add("Mip Note", slot.mipNote);
    if (!slot.ltxAssociation.empty()) add("textures.ltx Association", slot.ltxAssociation);
    if (!slot.ltxSpecification.empty()) add("textures.ltx Specification", slot.ltxSpecification);
    add("Alpha Policy", DescribeEditorMaterialAlphaPolicy(m));
    add("Blending", ToString(m.blendOp));
    add("Depth Test / Write", std::string(YesNo(m.depthTest)) + " / " + YesNo(m.depthWrite));
    add("Sidedness", s.TwoSided() ? "two-sided (sf2Sided)" : "one-sided");
    add("Lighting", m.lit ? "lit (D3DRS_LIGHTING)" : "unlit (Lighting = 0)");
    if (m.colorScale != 1.0f) add("Color Scale", "x" + std::to_string(static_cast<int>(m.colorScale)));
    add("Casts Shadow", YesNo(m.castsShadow));
    if (m.clampAddress) add("Texture Address", "clamp");
    if (m.baseScaleU != 1.0f || m.baseScaleV != 1.0f) add("Base UV Scale", Scale(m.baseScaleU, m.baseScaleV));
    if (!m.detailReference.empty())
    {
        add("Detail Texture", m.detailReference);
        add("Detail Status", slot.detailStatus);
        add("Detail UV Scale", Scale(m.detailScaleU, m.detailScaleV));
    }
    add("UV Map", s.vmap.empty() ? "(unnamed)" : s.vmap);
    add("Faces", slot.facesKnown ? std::to_string(slot.faces) + " in " + std::to_string(slot.meshes) + " mesh(es)" :
        "unknown until decoded");
    for (const std::string& warning : slot.warnings) add("Warning", warning);
    return rows;
}

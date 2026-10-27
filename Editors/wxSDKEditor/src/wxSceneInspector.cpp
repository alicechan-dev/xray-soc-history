#include "wxSceneInspector.h"

#include <iomanip>
#include <sstream>
#include <vector>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/treectrl.h>

namespace
{
enum class InspectorItemKind { Root, Chunk, Object, Diagnostics, CompiledLevel, CompiledPart };

class InspectorItemData final : public wxTreeItemData
{
public:
    InspectorItemData(InspectorItemKind kind, std::size_t index = 0) :
        kind(kind), index(index)
    {
    }
    InspectorItemKind kind;
    std::size_t index;
};

std::string Hex(std::uint32_t value)
{
    std::ostringstream output;
    output << "0x" << std::uppercase << std::hex << std::setw(8)
        << std::setfill('0') << value;
    return output.str();
}
}

wxSceneInspector::wxSceneInspector(wxWindow* parent) : wxPanel(parent)
{
    auto* sizer = new wxBoxSizer(wxVERTICAL);
    summary_ = new wxStaticText(this, wxID_ANY,
        "No historical scene inspected.");
    tree_ = new wxTreeCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxTR_HAS_BUTTONS | wxTR_LINES_AT_ROOT | wxTR_SINGLE);
    details_ = new wxTextCtrl(this, wxID_ANY,
        "Inspection is read-only and session-local.", wxDefaultPosition,
        wxDefaultSize, wxTE_MULTILINE | wxTE_READONLY);
    sizer->Add(summary_, 0, wxEXPAND | wxALL, 6);
    sizer->Add(tree_, 3, wxEXPAND | wxLEFT | wxRIGHT, 6);
    sizer->Add(details_, 2, wxEXPAND | wxALL, 6);
    SetSizer(sizer);
    tree_->Bind(wxEVT_TREE_SEL_CHANGED,
        &wxSceneInspector::OnSelectionChanged, this);
}

void wxSceneInspector::ClearManifest()
{
    manifest_ = {};
    hasManifest_ = false;
    Rebuild();
    details_->SetValue("Inspection is read-only and session-local.");
}

void wxSceneInspector::SetManifest(const EditorSceneManifest& manifest)
{
    manifest_ = manifest;
    hasManifest_ = true;
    Rebuild();
}

void wxSceneInspector::SetCompiledParts(std::string levelFile, std::vector<CompiledPart> parts)
{
    compiledFile_ = std::move(levelFile);
    compiledParts_ = std::move(parts);
    Rebuild();
}

void wxSceneInspector::SelectCompiledPart(const std::string& assetId)
{
    const auto found = compiledItems_.find(assetId);
    if (found == compiledItems_.end()) return;
    tree_->EnsureVisible(found->second);
    tree_->SelectItem(found->second);
}

void wxSceneInspector::Rebuild()
{
    tree_->DeleteAllItems();
    compiledItems_.clear();
    if (hasManifest_)
        summary_->SetLabel(wxString::Format(
            "%s | %zu bytes | %zu chunks | %zu objects | compressed %zu/%zu",
            wxString::FromUTF8(manifest_.format), manifest_.totalSize,
            manifest_.chunks.size(), manifest_.objects.size(),
            manifest_.decompressedChunkCount, manifest_.compressedChunkCount));
    else
        summary_->SetLabel(compiledParts_.empty() ? wxString("No historical scene inspected.") :
            wxString::Format("No historical scene inspected | compiled game level: %zu parts",
                compiledParts_.size()));
    if (!hasManifest_ && compiledParts_.empty()) return;
    const wxTreeItemId root = tree_->AddRoot(hasManifest_ ?
        wxString::FromUTF8(manifest_.sourceFile) : wxString("Read-only inspection"), -1, -1,
        new InspectorItemData(InspectorItemKind::Root));
    if (!compiledParts_.empty())
    {
        std::size_t triangles = 0;
        for (const CompiledPart& part : compiledParts_) triangles += part.triangles;
        const wxTreeItemId compiled = tree_->AppendItem(root, wxString::Format(
            "Compiled Game Level (%zu parts, %zu triangles)", compiledParts_.size(), triangles), -1, -1,
            new InspectorItemData(InspectorItemKind::CompiledLevel));
        for (std::size_t index = 0; index < compiledParts_.size(); ++index)
            compiledItems_[compiledParts_[index].assetId] = tree_->AppendItem(compiled,
                wxString::Format("%s (%zu triangles)", wxString::FromUTF8(compiledParts_[index].label),
                    compiledParts_[index].triangles), -1, -1,
                new InspectorItemData(InspectorItemKind::CompiledPart, index));
    }
    if (!hasManifest_)
    {
        tree_->Expand(root);
        return;
    }
    std::vector<wxTreeItemId> parents{root};
    for (std::size_t index = 0; index < manifest_.chunks.size(); ++index)
    {
        const EditorSceneChunkRecord& chunk = manifest_.chunks[index];
        while (parents.size() > chunk.depth + 1)
            parents.pop_back();
        const wxTreeItemId parent = parents.empty() ? root : parents.back();
        std::string label = Hex(chunk.id) + " " + chunk.label + " (" +
            std::to_string(chunk.size) + " bytes)";
        if (chunk.compressed)
            label += chunk.decompressionSucceeded ? " [decoded]" : " [compressed]";
        const wxTreeItemId item = tree_->AppendItem(parent,
            wxString::FromUTF8(label), -1, -1,
            new InspectorItemData(InspectorItemKind::Chunk, index));
        if (parents.size() == chunk.depth + 1)
            parents.push_back(item);
        else
            parents[chunk.depth + 1] = item;
    }

    const wxTreeItemId objects = tree_->AppendItem(root, "Confirmed Objects",
        -1, -1, new InspectorItemData(InspectorItemKind::Root));
    for (std::size_t index = 0; index < manifest_.objects.size(); ++index)
    {
        const EditorSceneObjectRecord& object = manifest_.objects[index];
        std::string label = "#" + std::to_string(object.recordIndex) +
            " class " + std::to_string(object.classId) + " " +
            object.bodyDecode.typeName + " [" +
            ToString(object.bodyDecode.status) + "]";
        if (object.hasName)
            label += " " + object.name;
        tree_->AppendItem(objects, wxString::FromUTF8(label), -1, -1,
            new InspectorItemData(InspectorItemKind::Object, index));
    }
    tree_->AppendItem(root, wxString::Format("Diagnostics (%zu)",
        manifest_.diagnostics.size()), -1, -1,
        new InspectorItemData(InspectorItemKind::Diagnostics));
    tree_->Expand(root);
    tree_->Expand(objects);
    tree_->SelectItem(root);
}

void wxSceneInspector::OnSelectionChanged(wxTreeEvent& event)
{
    const auto* data = dynamic_cast<InspectorItemData*>(
        tree_->GetItemData(event.GetItem()));
    if (!data)
        return;
    std::ostringstream output;
    if (data->kind == InspectorItemKind::CompiledLevel)
    {
        output << "Compiled level: " << compiledFile_ << "\nParts: " << compiledParts_.size()
            << "\nGeometry of the compiled game level that no source object of the open scene"
               " describes. Read-only; View > Show Compiled Game Level shows or hides it.";
        details_->SetValue(wxString::FromUTF8(output.str()));
        return;
    }
    if (data->kind == InspectorItemKind::CompiledPart)
    {
        if (data->index < compiledParts_.size())
            for (const EditorProperty& property : compiledParts_[data->index].properties.Properties())
                output << property.label << ": " << property.value << '\n';
        details_->SetValue(wxString::FromUTF8(output.str()));
        return;
    }
    if (!hasManifest_)
        return;
    if (data->kind == InspectorItemKind::Root)
    {
        output << "Source: " << manifest_.sourceFile << '\n'
            << "Format: " << manifest_.format << '\n'
            << "Version: " << manifest_.version << '\n'
            << "Declared objects: ";
        if (manifest_.hasDeclaredObjectCount)
            output << manifest_.declaredObjectCount;
        else
            output << "not present";
        output << "\nConfirmed objects: " << manifest_.objects.size()
            << "\nUnknown chunks: " << manifest_.unknownChunkCount
            << "\nCompressed chunks: " << manifest_.compressedChunkCount
            << "\nDecompressed successfully: "
            << manifest_.decompressedChunkCount
            << "\nDecompression failures: "
            << manifest_.decompressionFailureCount
            << "\nCompressed bytes: " << manifest_.totalCompressedBytes
            << "\nDecompressed bytes: " << manifest_.totalDecompressedBytes
            << "\nCompression algorithm: "
            << (manifest_.compressionAlgorithm.empty()
                ? "not encountered" : manifest_.compressionAlgorithm);
    }
    else if (data->kind == InspectorItemKind::Chunk &&
        data->index < manifest_.chunks.size())
    {
        const EditorSceneChunkRecord& chunk = manifest_.chunks[data->index];
        output << "Path: " << chunk.path << '\n'
            << "Label: " << chunk.label << '\n'
            << "Header offset: " << chunk.headerOffset << '\n'
            << "Data offset: " << chunk.dataOffset << '\n'
            << "Payload size: " << chunk.size << '\n'
            << "Compressed flag: " << (chunk.compressed ? "yes" : "no");
        if (chunk.compressed)
        {
            output << "\nCompression algorithm: "
                << chunk.compressionAlgorithm
                << "\nCompressed bytes: " << chunk.compressedSize
                << "\nDecompressed bytes: " << chunk.decompressedSize
                << "\nDecompression supported: "
                << (chunk.decompressionSupported ? "yes" : "no")
                << "\nDecompression succeeded: "
                << (chunk.decompressionSucceeded ? "yes" : "no")
                << "\nDiagnostic: "
                << (chunk.compressionDiagnostic.empty()
                    ? "none" : chunk.compressionDiagnostic);
        }
        if (chunk.fromDecompressedPayload)
            output << "\nCompressed source offset: "
                << chunk.compressedSourceOffset
                << "\nDecoded stream offset: " << chunk.decompressedOffset;
    }
    else if (data->kind == InspectorItemKind::Object &&
        data->index < manifest_.objects.size())
    {
        const EditorSceneObjectRecord& object = manifest_.objects[data->index];
        output << "Record index: " << object.recordIndex << '\n'
            << "Class ID: " << object.classId << '\n'
            << "Historical type: " << object.bodyDecode.typeName << '\n'
            << "Decode status: " << ToString(object.bodyDecode.status) << '\n'
            << "Name: " << (object.hasName ? object.name : "not present")
            << "\nSource offset: " << object.sourceOffset << '\n'
            << "Chunk path: " << object.chunkPath;
        if (object.fromDecompressedPayload)
            output << "\nCompressed source offset: "
                << object.compressedSourceOffset
                << "\nDecoded stream offset: " << object.decompressedOffset;
        if (object.hasTransform)
        {
            output << "\nPosition: " << object.position[0] << ", "
                << object.position[1] << ", " << object.position[2]
                << "\nRotation: " << object.rotation[0] << ", "
                << object.rotation[1] << ", " << object.rotation[2]
                << "\nScale: " << object.scale[0] << ", "
                << object.scale[1] << ", " << object.scale[2];
        }
        else
            output << "\nTransform: not present";
        if (object.bodyDecode.hasBodyVersion)
            output << "\nBody version: " << object.bodyDecode.bodyVersion;
        if (object.bodyDecode.hasSceneObject)
        {
            const EditorHistoricalSceneObjectBodyRecord& sceneObject =
                object.bodyDecode.sceneObject;
            output << "\nReference: " << sceneObject.referenceName
                << "\nReference version: " << sceneObject.referenceVersion
                << "\nReference reserved: " << sceneObject.referenceReserved
                << "\nScene-object flags: ";
            if (sceneObject.hasFlags)
                output << Hex(sceneObject.flags);
            else
                output << "not present";
            output << "\nUnknown body chunks: "
                << object.bodyDecode.unknownChunks.size()
                << "\nRetained unsupported chunks: "
                << object.bodyDecode.unsupportedChunks.size();
        }
        if (object.bodyDecode.hasGlow)
        {
            const EditorHistoricalGlowRecord& glow = object.bodyDecode.glow;
            output << "\nGlow shader: "
                << (glow.hasShader ? glow.shaderName : "not present")
                << "\nGlow texture: " << glow.textureName
                << "\nGlow radius: " << glow.radius
                << "\nGlow flags: ";
            if (glow.hasFlags)
                output << Hex(glow.flags);
            else
                output << "not present";
            output << "\nRadius source offset: "
                << glow.radiusProvenance.sourceOffset
                << "\nTexture source offset: "
                << glow.textureProvenance.sourceOffset
                << "\nUnknown body chunks: "
                << object.bodyDecode.unknownChunks.size()
                << "\nRetained unsupported chunks: "
                << object.bodyDecode.unsupportedChunks.size();
        }
        if (object.bodyDecode.hasLight)
        {
            const EditorHistoricalLightRecord& light = object.bodyDecode.light;
            output << "\nLight type: "
                << EditorHistoricalLightTypeName(light.type)
                << "\nLight color RGBA: " << light.color[0] << ", "
                << light.color[1] << ", " << light.color[2] << ", "
                << light.color[3]
                << "\nBrightness: " << light.brightness
                << "\nRange: " << light.range
                << "\nAttenuation: " << light.attenuation[0] << ", "
                << light.attenuation[1] << ", " << light.attenuation[2]
                << "\nCone: " << light.cone
                << "\nVirtual size: " << light.virtualSize
                << "\nUse in D3D: " << (light.useInD3D ? "true" : "false")
                << "\nLight flags: ";
            if (light.hasFlags)
                output << Hex(light.flags);
            else
                output << "not present";
            output << "\nLight control: ";
            if (light.hasLightControl)
                output << light.lightControl;
            else
                output << "not present";
            output << "\nFuzzy placement: ";
            if (light.hasFuzzyData)
                output << (light.fuzzyShape == 0 ? "sphere" : "box")
                    << ", " << light.fuzzyPointCount << " points";
            else
                output << "not present";
            output << "\nParams source offset: "
                << light.paramsProvenance.sourceOffset
                << "\nUnknown body chunks: "
                << object.bodyDecode.unknownChunks.size()
                << "\nRetained unsupported chunks: "
                << object.bodyDecode.unsupportedChunks.size();
        }
        if (object.bodyDecode.hasSpawnPoint)
        {
            const EditorHistoricalSpawnPointRecord& spawn =
                object.bodyDecode.spawnPoint;
            output << "\nSpawn point type: "
                << EditorHistoricalSpawnPointTypeName(spawn.type)
                << "\nEntity reference: "
                << (spawn.hasEntityReference ? spawn.entityReference :
                    "not present")
                << "\nRuntime packet: ";
            if (spawn.hasRuntimePacket)
                output << "opaque, " << spawn.runtimePacketSize << " bytes";
            else
                output << "not present";
            output << "\nAttached object: ";
            if (spawn.hasAttachedObject)
                output << "opaque, " << spawn.attachedObjectSize << " bytes";
            else
                output << "not present";
            output << "\nSpawn flags: ";
            if (spawn.hasFlags)
                output << Hex(spawn.flags);
            else
                output << "not present";
            if (spawn.hasRespawnPoint)
                output << "\nRespawn team/type: "
                    << static_cast<unsigned int>(spawn.respawnTeam) << "/"
                    << static_cast<unsigned int>(spawn.respawnType);
            if (spawn.hasEnvironmentModifier)
                output << "\nEnvironment radius: "
                    << spawn.environmentRadius
                    << "\nEnvironment power: " << spawn.environmentPower
                    << "\nEnvironment view distance: "
                    << spawn.environmentViewDistance
                    << "\nEnvironment fog density: "
                    << spawn.environmentFogDensity
                    << "\nEnvironment fog/ambient/light-map colors: "
                    << Hex(spawn.environmentFogColor) << ", "
                    << Hex(spawn.environmentAmbientColor) << ", "
                    << Hex(spawn.environmentLightMapColor);
            output << "\nUnknown body chunks: "
                << object.bodyDecode.unknownChunks.size()
                << "\nRetained opaque/unsupported chunks: "
                << object.bodyDecode.unsupportedChunks.size();
        }
        for (const std::string& diagnostic : object.bodyDecode.diagnostics)
            output << "\nDecoder diagnostic: " << diagnostic;
    }
    else if (data->kind == InspectorItemKind::Diagnostics)
    {
        for (const EditorSceneDiagnostic& diagnostic : manifest_.diagnostics)
            output << "offset " << diagnostic.offset << ": "
                << diagnostic.message << '\n';
        if (manifest_.diagnostics.empty())
            output << "No retained diagnostics.";
    }
    details_->SetValue(wxString::FromUTF8(output.str()));
}

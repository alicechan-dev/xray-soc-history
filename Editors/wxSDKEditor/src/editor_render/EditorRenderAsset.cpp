#include "editor_render/EditorRenderAsset.h"

const char* ToString(EditorRenderAssetReadiness value)
{
    switch (value) {
    case EditorRenderAssetReadiness::BoundsOnly: return "Bounds Only";
    case EditorRenderAssetReadiness::StaticGeometryMetadataReady: return "Static Geometry Metadata Ready";
    case EditorRenderAssetReadiness::StaticGeometryDecodeCandidate: return "Static Geometry Decode Candidate";
    case EditorRenderAssetReadiness::StaticGeometryDecoded: return "Static Geometry Decoded";
    case EditorRenderAssetReadiness::SkeletalDeferred: return "Skeletal Deferred";
    case EditorRenderAssetReadiness::Malformed: return "Malformed";
    default: return "Unsupported";
    }
}

std::string EditorGameModelAssetId(std::string_view visualName)
{
    std::string id = "ogf:";
    for (char character : visualName)
        id.push_back(character == '/' ? '\\' : static_cast<char>(
            character >= 'A' && character <= 'Z' ? character - 'A' + 'a' : character));
    return id;
}

std::string EditorCompiledLevelAssetId(std::string_view sceneName, std::string_view partLabel)
{
    std::string id = "compiled:";
    for (char character : sceneName)
        id.push_back(character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') :
            character);
    id += '/';
    id += partLabel;
    return id;
}

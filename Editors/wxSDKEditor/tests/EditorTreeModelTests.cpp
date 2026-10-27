#include "editor_model/EditorTreeModel.h"
#include "editor_model/EditorPropertySet.h"
#include "editor_assets/EditorAssetDescriptor.h"
#include "editor_model/EditorItemType.h"
#include "editor_model/EditorSelectionModel.h"
#include "editor_model/EditorTreePathListImport.h"
#include "editor_model/EditorTreeQuery.h"
#include "editor_model/EditorTreeSnapshot.h"
#include "editor_scene/EditorHistoricalSceneProbe.h"
#include "editor_scene/EditorHistoricalSceneConverter.h"
#include "editor_scene/EditorHistoricalConversionReport.h"
#include "editor_scene/EditorHistoricalSceneDocument.h"
#include "editor_scene/EditorHistoricalOriginVerifier.h"
#include "editor_app/EditorDocument.h"

#include <iostream>
#include <limits>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace
{
int failures = 0;

void Check(bool condition, const char* message)
{
    if (condition)
        return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

bool RejectsSnapshot(EditorTreeModel& model, const std::string& snapshot)
{
    std::string reason;
    return !DeserializeEditorTreeSnapshot(model, snapshot, &reason) && !reason.empty();
}

const char* Header = "# wxSDKEditor tree snapshot v1\n";

struct SceneClassAudit
{
    struct BodyChunkAudit
    {
        std::size_t occurrences = 0;
        std::size_t minimumSize = static_cast<std::size_t>(-1);
        std::size_t maximumSize = 0;
    };

    struct GlowAudit
    {
        std::size_t parsed = 0;
        std::size_t malformed = 0;
        std::size_t shaders = 0;
        std::size_t emptyShaders = 0;
        std::size_t textures = 0;
        std::size_t emptyTextures = 0;
        std::size_t radii = 0;
        std::size_t nonFiniteRadii = 0;
        float minimumRadius = 0.0f;
        float maximumRadius = 0.0f;
        std::size_t flags = 0;
        std::uint16_t minimumFlags = 0;
        std::uint16_t maximumFlags = 0;
        std::map<std::uint16_t, std::size_t> versions;
        std::map<std::uint16_t, std::set<std::string>> versionScenes;
        std::map<std::string, std::size_t> layouts;
    };

    struct FloatAudit
    {
        std::size_t values = 0;
        std::size_t nonFinite = 0;
        float minimum = 0.0f;
        float maximum = 0.0f;
    };

    struct LightAudit
    {
        std::size_t parsed = 0;
        std::size_t malformed = 0;
        std::size_t params = 0;
        std::size_t animationReferences = 0;
        std::size_t falloffTextures = 0;
        std::size_t fuzzyPayloads = 0;
        std::int16_t minimumFuzzyPoints = 0;
        std::int16_t maximumFuzzyPoints = 0;
        std::map<std::uint16_t, std::size_t> versions;
        std::map<std::uint16_t, std::set<std::string>> versionScenes;
        std::map<std::uint32_t, std::size_t> types;
        std::map<std::uint32_t, std::size_t> flags;
        std::map<std::uint32_t, std::size_t> useInD3D;
        std::map<std::uint32_t, std::size_t> lightControls;
        std::map<std::uint8_t, std::size_t> fuzzyShapes;
        std::map<std::string, std::size_t> layouts;
        FloatAudit color[4];
        FloatAudit brightness;
        FloatAudit range;
        FloatAudit attenuation[3];
        FloatAudit cone;
        FloatAudit virtualSize;
        FloatAudit fuzzyRadius;
        FloatAudit fuzzyBox[3];
    };

    struct SpawnAudit
    {
        std::size_t parsed = 0;
        std::size_t malformed = 0;
        std::size_t entityReferences = 0;
        std::size_t emptyEntityReferences = 0;
        std::size_t minimumEntityReferenceLength =
            static_cast<std::size_t>(-1);
        std::size_t maximumEntityReferenceLength = 0;
        std::set<std::string> uniqueEntityReferences;
        std::size_t packets = 0;
        std::size_t minimumPacketSize = static_cast<std::size_t>(-1);
        std::size_t maximumPacketSize = 0;
        std::size_t attachedObjects = 0;
        std::size_t minimumAttachmentSize = static_cast<std::size_t>(-1);
        std::size_t maximumAttachmentSize = 0;
        std::size_t rpoints = 0;
        std::map<std::uint8_t, std::size_t> rpointTeams;
        std::map<std::uint8_t, std::size_t> rpointTypes;
        std::size_t envModifiers = 0;
        FloatAudit envRadius;
        FloatAudit envPower;
        FloatAudit envViewDistance;
        FloatAudit envFogDensity;
        std::map<std::uint16_t, std::size_t> versions;
        std::map<std::uint16_t, std::set<std::string>> versionScenes;
        std::map<std::uint32_t, std::size_t> types;
        std::map<std::uint32_t, std::size_t> flags;
        std::map<std::string, std::size_t> layouts;
    };

    std::size_t records = 0;
    std::size_t named = 0;
    std::size_t transformed = 0;
    std::size_t unsupportedBodies = 0;
    std::size_t supportedBodies = 0;
    std::size_t partialBodies = 0;
    std::size_t malformedBodies = 0;
    std::size_t minimumBodySize = static_cast<std::size_t>(-1);
    std::size_t maximumBodySize = 0;
    std::set<std::string> scenes;
    std::map<std::uint32_t, BodyChunkAudit> bodyChunks;
    GlowAudit glow;
    LightAudit light;
    SpawnAudit spawn;
};

std::uint16_t ReadAuditU16(const std::uint8_t* bytes)
{
    return static_cast<std::uint16_t>(bytes[0]) |
        (static_cast<std::uint16_t>(bytes[1]) << 8);
}

std::uint32_t ReadAuditU32(const std::uint8_t* bytes)
{
    return static_cast<std::uint32_t>(bytes[0]) |
        (static_cast<std::uint32_t>(bytes[1]) << 8) |
        (static_cast<std::uint32_t>(bytes[2]) << 16) |
        (static_cast<std::uint32_t>(bytes[3]) << 24);
}

std::int16_t ReadAuditS16(const std::uint8_t* bytes)
{
    return static_cast<std::int16_t>(ReadAuditU16(bytes));
}

float ReadAuditFloat(const std::uint8_t* bytes)
{
    const std::uint32_t bits = ReadAuditU32(bytes);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void AuditFloat(SceneClassAudit::FloatAudit& audit, float value)
{
    ++audit.values;
    if (!std::isfinite(value))
    {
        ++audit.nonFinite;
        return;
    }
    if (audit.values - audit.nonFinite == 1)
        audit.minimum = audit.maximum = value;
    else
    {
        audit.minimum = (std::min)(audit.minimum, value);
        audit.maximum = (std::max)(audit.maximum, value);
    }
}

bool AuditBodyChunks(const EditorSceneObjectRecord& object,
    SceneClassAudit& entry, const std::string& sceneName)
{
    std::size_t offset = 0;
    std::string layout;
    while (offset < object.bodyBytes.size())
    {
        if (object.bodyBytes.size() - offset < 8)
            return false;
        const std::uint32_t rawId = ReadAuditU32(
            object.bodyBytes.data() + offset);
        const std::size_t size = ReadAuditU32(
            object.bodyBytes.data() + offset + 4);
        offset += 8;
        if (size > object.bodyBytes.size() - offset)
            return false;
        SceneClassAudit::BodyChunkAudit& chunk =
            entry.bodyChunks[rawId & 0x7fffffffu];
        ++chunk.occurrences;
        chunk.minimumSize = (std::min)(chunk.minimumSize, size);
        chunk.maximumSize = (std::max)(chunk.maximumSize, size);

        const std::uint32_t id = rawId & 0x7fffffffu;
        if (!layout.empty())
            layout += ',';
        layout += std::to_string(id);
        if (object.classId == 1u)
        {
            const std::uint8_t* payload = object.bodyBytes.data() + offset;
            if (id == 0xc411u && size == 2)
            {
                const std::uint16_t version = ReadAuditU16(payload);
                ++entry.glow.versions[version];
                entry.glow.versionScenes[version].insert(sceneName);
            }
            else if ((id == 0xc414u || id == 0xc415u) && size != 0)
            {
                const bool terminated = payload[size - 1] == 0;
                const bool empty = size == 1 && terminated;
                if (!terminated)
                    ++entry.glow.malformed;
                else if (id == 0xc414u)
                {
                    ++entry.glow.shaders;
                    entry.glow.emptyShaders += empty ? 1u : 0u;
                }
                else
                {
                    ++entry.glow.textures;
                    entry.glow.emptyTextures += empty ? 1u : 0u;
                }
            }
            else if (id == 0xc413u && size >= sizeof(float))
            {
                float radius = 0.0f;
                std::memcpy(&radius, payload, sizeof(radius));
                ++entry.glow.radii;
                if (!std::isfinite(radius))
                    ++entry.glow.nonFiniteRadii;
                else if (entry.glow.radii - entry.glow.nonFiniteRadii == 1)
                    entry.glow.minimumRadius = entry.glow.maximumRadius = radius;
                else
                {
                    entry.glow.minimumRadius = (std::min)(
                        entry.glow.minimumRadius, radius);
                    entry.glow.maximumRadius = (std::max)(
                        entry.glow.maximumRadius, radius);
                }
            }
            else if (id == 0xc416u && size == 2)
            {
                const std::uint16_t flags = ReadAuditU16(payload);
                ++entry.glow.flags;
                if (entry.glow.flags == 1)
                    entry.glow.minimumFlags = entry.glow.maximumFlags = flags;
                else
                {
                    entry.glow.minimumFlags = (std::min)(
                        entry.glow.minimumFlags, flags);
                    entry.glow.maximumFlags = (std::max)(
                        entry.glow.maximumFlags, flags);
                }
            }
        }
        else if (object.classId == 3u)
        {
            const std::uint8_t* payload = object.bodyBytes.data() + offset;
            if (id == 0xb411u && size == 2)
            {
                const std::uint16_t version = ReadAuditU16(payload);
                ++entry.light.versions[version];
                entry.light.versionScenes[version].insert(sceneName);
            }
            else if (id == 0xb442u && size == 48)
            {
                ++entry.light.params;
                ++entry.light.types[ReadAuditU32(payload)];
                for (int index = 0; index != 4; ++index)
                    AuditFloat(entry.light.color[index],
                        ReadAuditFloat(payload + 4 + index * 4));
                AuditFloat(entry.light.brightness, ReadAuditFloat(payload + 20));
                AuditFloat(entry.light.range, ReadAuditFloat(payload + 24));
                for (int index = 0; index != 3; ++index)
                    AuditFloat(entry.light.attenuation[index],
                        ReadAuditFloat(payload + 28 + index * 4));
                AuditFloat(entry.light.cone, ReadAuditFloat(payload + 40));
                AuditFloat(entry.light.virtualSize, ReadAuditFloat(payload + 44));
            }
            else if (id == 0xb413u && size == 4)
                ++entry.light.flags[ReadAuditU32(payload)];
            else if (id == 0xb436u && size == 4)
                ++entry.light.useInD3D[ReadAuditU32(payload)];
            else if (id == 0xb441u && size == 4)
                ++entry.light.lightControls[ReadAuditU32(payload)];
            else if ((id == 0xb438u || id == 0xb439u) && size != 0)
            {
                if (payload[size - 1] != 0)
                    ++entry.light.malformed;
                else if (id == 0xb438u)
                    ++entry.light.animationReferences;
                else
                    ++entry.light.falloffTextures;
            }
            else if (id == 0xb440u)
            {
                ++entry.light.fuzzyPayloads;
                if (size < 19)
                    ++entry.light.malformed;
                else
                {
                    ++entry.light.fuzzyShapes[payload[0]];
                    AuditFloat(entry.light.fuzzyRadius,
                        ReadAuditFloat(payload + 1));
                    for (int index = 0; index != 3; ++index)
                        AuditFloat(entry.light.fuzzyBox[index],
                            ReadAuditFloat(payload + 5 + index * 4));
                    const std::int16_t points = ReadAuditS16(payload + 17);
                    if (points < 0 || static_cast<std::size_t>(points) >
                        (size - 19) / 12 ||
                        size != 19 + static_cast<std::size_t>(points) * 12)
                        ++entry.light.malformed;
                    else if (entry.light.fuzzyPayloads == 1)
                        entry.light.minimumFuzzyPoints =
                            entry.light.maximumFuzzyPoints = points;
                    else
                    {
                        entry.light.minimumFuzzyPoints = (std::min)(
                            entry.light.minimumFuzzyPoints, points);
                        entry.light.maximumFuzzyPoints = (std::max)(
                            entry.light.maximumFuzzyPoints, points);
                    }
                }
            }
        }
        else if (object.classId == 6u)
        {
            const std::uint8_t* payload = object.bodyBytes.data() + offset;
            SceneClassAudit::SpawnAudit& spawn = entry.spawn;
            if (id == 0xe411u && size == 2)
            {
                const std::uint16_t version = ReadAuditU16(payload);
                ++spawn.versions[version];
                spawn.versionScenes[version].insert(sceneName);
            }
            else if (id == 0xe417u && size == 4)
                ++spawn.types[ReadAuditU32(payload)];
            else if (id == 0xe418u && size == 4)
                ++spawn.flags[ReadAuditU32(payload)];
            else if (id == 0xe419u)
            {
                ++spawn.entityReferences;
                if (size == 0 || payload[size - 1] != 0)
                    ++spawn.malformed;
                else
                {
                    const std::size_t length = size - 1;
                    spawn.emptyEntityReferences += length == 0 ? 1u : 0u;
                    spawn.minimumEntityReferenceLength = (std::min)(
                        spawn.minimumEntityReferenceLength, length);
                    spawn.maximumEntityReferenceLength = (std::max)(
                        spawn.maximumEntityReferenceLength, length);
                    spawn.uniqueEntityReferences.insert(std::string(
                        reinterpret_cast<const char*>(payload), length));
                }
            }
            else if (id == 0xe420u)
            {
                ++spawn.packets;
                if (size < 4)
                    ++spawn.malformed;
                else
                {
                    const std::size_t packetSize = ReadAuditU32(payload);
                    if (packetSize != size - 4)
                        ++spawn.malformed;
                    spawn.minimumPacketSize = (std::min)(
                        spawn.minimumPacketSize, packetSize);
                    spawn.maximumPacketSize = (std::max)(
                        spawn.maximumPacketSize, packetSize);
                }
            }
            else if (id == 0xe421u)
            {
                ++spawn.attachedObjects;
                spawn.minimumAttachmentSize = (std::min)(
                    spawn.minimumAttachmentSize, size);
                spawn.maximumAttachmentSize = (std::max)(
                    spawn.maximumAttachmentSize, size);
            }
            else if (id == 0xe413u)
            {
                ++spawn.rpoints;
                if (size != 4)
                    ++spawn.malformed;
                else
                {
                    ++spawn.rpointTeams[payload[0]];
                    ++spawn.rpointTypes[payload[1]];
                }
            }
            else if (id == 0xe422u)
            {
                ++spawn.envModifiers;
                if (size != 28)
                    ++spawn.malformed;
                else
                {
                    AuditFloat(spawn.envRadius, ReadAuditFloat(payload));
                    AuditFloat(spawn.envPower, ReadAuditFloat(payload + 4));
                    AuditFloat(spawn.envViewDistance,
                        ReadAuditFloat(payload + 8));
                    AuditFloat(spawn.envFogDensity,
                        ReadAuditFloat(payload + 16));
                }
            }
        }
        offset += size;
    }
    if (object.classId == 1u)
    {
        ++entry.glow.parsed;
        ++entry.glow.layouts[layout];
    }
    else if (object.classId == 3u)
    {
        ++entry.light.parsed;
        ++entry.light.layouts[layout];
    }
    else if (object.classId == 6u)
    {
        ++entry.spawn.parsed;
        ++entry.spawn.layouts[layout];
    }
    return true;
}

int AuditScenes(const std::filesystem::path& root)
{
    std::error_code error;
    std::vector<std::filesystem::path> scenes;
    for (std::filesystem::recursive_directory_iterator it(root, error), end;
        !error && it != end; it.increment(error))
    {
        if (it->is_regular_file(error) &&
            it->path().extension() == ".level")
            scenes.push_back(it->path());
    }
    if (error)
    {
        std::cerr << "Scene audit failed while enumerating input.\n";
        return 2;
    }
    std::sort(scenes.begin(), scenes.end());

    std::map<std::uint32_t, SceneClassAudit> classes;
    std::size_t totalObjects = 0;
    std::size_t totalDiagnostics = 0;
    std::size_t convertibleScenes = 0;
    std::size_t conversionFailures = 0;
    std::size_t conversionFull = 0;
    std::size_t conversionPartial = 0;
    std::size_t conversionPlaceholders = 0;
    std::size_t conversionSkipped = 0;
    std::size_t conversionWithoutTransforms = 0;
    std::size_t conversionSnapshotBytes = 0;
    std::size_t conversionMaximumSnapshotBytes = 0;
    std::size_t conversionMinimumSnapshotBytes =
        std::numeric_limits<std::size_t>::max();
    std::size_t reloadFailures = 0;
    std::size_t originIntegrityFailures = 0;
    std::size_t semanticEquivalenceFailures = 0;
    std::map<std::uint32_t, EditorHistoricalConversionClassCount>
        conversionClasses;
    for (const std::filesystem::path& scene : scenes)
    {
        EditorSceneManifest manifest;
        std::string reason;
        if (!EditorHistoricalSceneProbe().ProbeSceneFile(
            scene, manifest, &reason))
        {
            std::cerr << "Scene audit failed for " << scene.filename().string()
                << ": " << reason << '\n';
            return 2;
        }
        totalObjects += manifest.objects.size();
        totalDiagnostics += manifest.diagnostics.size();
        for (const EditorSceneObjectRecord& object : manifest.objects)
        {
            SceneClassAudit& entry = classes[object.classId];
            ++entry.records;
            entry.named += object.hasName ? 1u : 0u;
            entry.transformed += object.hasTransform ? 1u : 0u;
            switch (object.bodyDecode.status)
            {
            case EditorHistoricalObjectDecodeStatus::Supported:
                ++entry.supportedBodies;
                break;
            case EditorHistoricalObjectDecodeStatus::Partial:
                ++entry.partialBodies;
                break;
            case EditorHistoricalObjectDecodeStatus::Malformed:
                ++entry.malformedBodies;
                break;
            case EditorHistoricalObjectDecodeStatus::Unsupported:
                ++entry.unsupportedBodies;
                break;
            }
            entry.minimumBodySize = (std::min)(
                entry.minimumBodySize, object.bodyBytes.size());
            entry.maximumBodySize = (std::max)(
                entry.maximumBodySize, object.bodyBytes.size());
            entry.scenes.insert(scene.filename().string());
            if (!AuditBodyChunks(object, entry, scene.filename().string()))
            {
                std::cerr << "Scene audit found malformed retained body for class "
                    << object.classId << " in " << scene.filename().string()
                    << '\n';
                return 2;
            }
        }
        EditorHistoricalSceneDocument historical;
        EditorHistoricalConversionReport conversion;
        EditorHistoricalConversionOptions options;
        if (!historical.BuildFromManifest(std::move(manifest), &reason))
        {
            ++conversionFailures;
            std::cerr << "Conversion source build failed for "
                << scene.filename().string() << ": " << reason << '\n';
            continue;
        }
        EditorDocument editable;
        if (!ConvertHistoricalSceneToEditableDocument(
            historical, options, editable, conversion, &reason))
        {
            ++conversionFailures;
            std::cerr << "Conversion failed for " << scene.filename().string()
                << ": " << reason << '\n';
            continue;
        }
        EditorHistoricalOriginIntegrityResult beforeIntegrity;
        if (!VerifyEditorHistoricalOrigins(
            editable.Model(), beforeIntegrity, &reason))
        {
            ++originIntegrityFailures;
            std::cerr << "Origin verification failed for "
                << scene.filename().string() << ": " << reason << '\n';
            continue;
        }
        std::string snapshotA;
        EditorTreeModel reloaded;
        std::string snapshotB;
        if (!SerializeEditorTreeSnapshot(
                editable.Model(), snapshotA, &reason) ||
            !DeserializeEditorTreeSnapshot(reloaded, snapshotA, &reason))
        {
            ++reloadFailures;
            std::cerr << "Snapshot reload failed for "
                << scene.filename().string() << ": " << reason << '\n';
            continue;
        }
        EditorHistoricalOriginIntegrityResult afterIntegrity;
        if (!VerifyEditorHistoricalOrigins(reloaded, afterIntegrity, &reason))
        {
            ++originIntegrityFailures;
            std::cerr << "Reloaded origin verification failed for "
                << scene.filename().string() << ": " << reason << '\n';
            continue;
        }
        if (!SerializeEditorTreeSnapshot(reloaded, snapshotB, &reason) ||
            snapshotA != snapshotB ||
            beforeIntegrity.nodeCount != afterIntegrity.nodeCount ||
            beforeIntegrity.originNodeCount != afterIntegrity.originNodeCount)
        {
            ++semanticEquivalenceFailures;
            std::cerr << "Snapshot equivalence failed for "
                << scene.filename().string() << '\n';
            continue;
        }
        ++convertibleScenes;
        conversionFull += conversion.fullyConverted;
        conversionPartial += conversion.partiallyConverted;
        conversionPlaceholders += conversion.placeholderConverted;
        conversionSkipped += conversion.skipped;
        conversionWithoutTransforms += conversion.recordsWithoutTransforms;
        conversionSnapshotBytes += snapshotA.size();
        conversionMinimumSnapshotBytes = (std::min)(
            conversionMinimumSnapshotBytes, snapshotA.size());
        conversionMaximumSnapshotBytes = (std::max)(
            conversionMaximumSnapshotBytes,
            snapshotA.size());
        for (const EditorHistoricalConversionClassCount& sourceCount :
            conversion.perClass)
        {
            auto& destination = conversionClasses[sourceCount.classId];
            destination.classId = sourceCount.classId;
            destination.total += sourceCount.total;
            destination.fullyConverted += sourceCount.fullyConverted;
            destination.partiallyConverted += sourceCount.partiallyConverted;
            destination.placeholderConverted +=
                sourceCount.placeholderConverted;
            destination.skipped += sourceCount.skipped;
        }
    }

    std::cout << "scene_files=" << scenes.size() << '\n'
        << "objects=" << totalObjects << '\n'
        << "diagnostics=" << totalDiagnostics << '\n'
        << "conversion_round_trip scenes_passed=" << convertibleScenes
        << " validation_failures=" << conversionFailures
        << " reload_failures=" << reloadFailures
        << " origin_integrity_failures=" << originIntegrityFailures
        << " semantic_equivalence_failures=" << semanticEquivalenceFailures
        << " full=" << conversionFull
        << " partial=" << conversionPartial
        << " placeholders=" << conversionPlaceholders
        << " skipped=" << conversionSkipped
        << " without_transform=" << conversionWithoutTransforms
        << " estimated_nodes=" <<
            (conversionFull + conversionPartial + conversionPlaceholders)
        << " snapshot_bytes=" << conversionSnapshotBytes
        << " min_scene_snapshot_bytes=" <<
            (convertibleScenes ? conversionMinimumSnapshotBytes : 0)
        << " max_scene_snapshot_bytes=" << conversionMaximumSnapshotBytes
        << '\n';
    for (const auto& item : conversionClasses)
    {
        const auto& count = item.second;
        std::cout << "conversion_class=" << item.first
            << " total=" << count.total
            << " full=" << count.fullyConverted
            << " partial=" << count.partiallyConverted
            << " placeholders=" << count.placeholderConverted
            << " skipped=" << count.skipped << '\n';
    }
    for (const auto& item : classes)
    {
        const SceneClassAudit& entry = item.second;
        std::cout << "class=" << item.first
            << " records=" << entry.records
            << " named=" << entry.named
            << " transformed=" << entry.transformed
            << " supported_bodies=" << entry.supportedBodies
            << " partial_bodies=" << entry.partialBodies
            << " unsupported_bodies=" << entry.unsupportedBodies
            << " malformed_bodies=" << entry.malformedBodies
            << " body_min=" << (entry.records ? entry.minimumBodySize : 0)
            << " body_max=" << entry.maximumBodySize
            << " scenes=" << entry.scenes.size() << '\n';
        std::cout << "  scene_names=";
        bool firstScene = true;
        for (const std::string& scene : entry.scenes)
        {
            std::cout << (firstScene ? "" : ",") << scene;
            firstScene = false;
        }
        std::cout << '\n';
        for (const auto& chunkItem : entry.bodyChunks)
        {
            const SceneClassAudit::BodyChunkAudit& chunk = chunkItem.second;
            std::cout << "  chunk=" << chunkItem.first
                << " occurrences=" << chunk.occurrences
                << " size_min=" << chunk.minimumSize
                << " size_max=" << chunk.maximumSize << '\n';
        }
        if (item.first == 1u)
        {
            const SceneClassAudit::GlowAudit& glow = entry.glow;
            std::cout << "  glow parsed=" << glow.parsed
                << " malformed_fields=" << glow.malformed
                << " shaders=" << glow.shaders
                << " empty_shaders=" << glow.emptyShaders
                << " textures=" << glow.textures
                << " empty_textures=" << glow.emptyTextures
                << " radii=" << glow.radii
                << " nonfinite_radii=" << glow.nonFiniteRadii
                << " radius_min=" << glow.minimumRadius
                << " radius_max=" << glow.maximumRadius
                << " flags=" << glow.flags
                << " flags_min=" << glow.minimumFlags
                << " flags_max=" << glow.maximumFlags << '\n';
            for (const auto& version : glow.versions)
                std::cout << "  glow_version=" << version.first
                    << " occurrences=" << version.second
                    << " scenes=" << glow.versionScenes.at(version.first).size()
                    << '\n';
            for (const auto& layoutItem : glow.layouts)
                std::cout << "  glow_layout=" << layoutItem.first
                    << " occurrences=" << layoutItem.second << '\n';
        }
        else if (item.first == 3u)
        {
            const SceneClassAudit::LightAudit& light = entry.light;
            const auto printFloat = [](const char* name,
                const SceneClassAudit::FloatAudit& value) {
                std::cout << "  light_" << name
                    << " values=" << value.values
                    << " nonfinite=" << value.nonFinite
                    << " min=" << value.minimum
                    << " max=" << value.maximum << '\n';
            };
            std::cout << "  light parsed=" << light.parsed
                << " malformed_fields=" << light.malformed
                << " params=" << light.params
                << " animation_refs=" << light.animationReferences
                << " falloff_textures=" << light.falloffTextures
                << " fuzzy_payloads=" << light.fuzzyPayloads
                << " fuzzy_points_min=" << light.minimumFuzzyPoints
                << " fuzzy_points_max=" << light.maximumFuzzyPoints << '\n';
            for (const auto& version : light.versions)
                std::cout << "  light_version=" << version.first
                    << " occurrences=" << version.second
                    << " scenes=" << light.versionScenes.at(version.first).size()
                    << '\n';
            for (const auto& type : light.types)
                std::cout << "  light_type=" << type.first
                    << " occurrences=" << type.second << '\n';
            for (const auto& flags : light.flags)
                std::cout << "  light_flags=" << flags.first
                    << " occurrences=" << flags.second << '\n';
            for (const auto& use : light.useInD3D)
                std::cout << "  light_use_in_d3d=" << use.first
                    << " occurrences=" << use.second << '\n';
            for (const auto& control : light.lightControls)
                std::cout << "  light_control=" << control.first
                    << " occurrences=" << control.second << '\n';
            for (const auto& shape : light.fuzzyShapes)
                std::cout << "  light_fuzzy_shape="
                    << static_cast<unsigned int>(shape.first)
                    << " occurrences=" << shape.second << '\n';
            for (int index = 0; index != 4; ++index)
            {
                const std::string name = "color" + std::to_string(index);
                printFloat(name.c_str(), light.color[index]);
            }
            printFloat("brightness", light.brightness);
            printFloat("range", light.range);
            for (int index = 0; index != 3; ++index)
            {
                const std::string name = "attenuation" +
                    std::to_string(index);
                printFloat(name.c_str(), light.attenuation[index]);
            }
            printFloat("cone", light.cone);
            printFloat("virtual_size", light.virtualSize);
            printFloat("fuzzy_radius", light.fuzzyRadius);
            for (int index = 0; index != 3; ++index)
            {
                const std::string name = "fuzzy_box" +
                    std::to_string(index);
                printFloat(name.c_str(), light.fuzzyBox[index]);
            }
            for (const auto& layoutItem : light.layouts)
                std::cout << "  light_layout=" << layoutItem.first
                    << " occurrences=" << layoutItem.second << '\n';
        }
        else if (item.first == 6u)
        {
            const SceneClassAudit::SpawnAudit& spawn = entry.spawn;
            const auto printFloat = [](const char* name,
                const SceneClassAudit::FloatAudit& value) {
                std::cout << "  spawn_" << name
                    << " values=" << value.values
                    << " nonfinite=" << value.nonFinite
                    << " min=" << value.minimum
                    << " max=" << value.maximum << '\n';
            };
            std::cout << "  spawn parsed=" << spawn.parsed
                << " malformed_fields=" << spawn.malformed
                << " entity_refs=" << spawn.entityReferences
                << " unique_entity_refs="
                << spawn.uniqueEntityReferences.size()
                << " empty_entity_refs=" << spawn.emptyEntityReferences
                << " entity_ref_length_min="
                << (spawn.entityReferences ?
                    spawn.minimumEntityReferenceLength : 0)
                << " entity_ref_length_max="
                << spawn.maximumEntityReferenceLength
                << " packets=" << spawn.packets
                << " packet_size_min="
                << (spawn.packets ? spawn.minimumPacketSize : 0)
                << " packet_size_max=" << spawn.maximumPacketSize
                << " attachments=" << spawn.attachedObjects
                << " attachment_size_min="
                << (spawn.attachedObjects ? spawn.minimumAttachmentSize : 0)
                << " attachment_size_max=" << spawn.maximumAttachmentSize
                << " rpoints=" << spawn.rpoints
                << " env_modifiers=" << spawn.envModifiers << '\n';
            for (const auto& version : spawn.versions)
                std::cout << "  spawn_version=" << version.first
                    << " occurrences=" << version.second
                    << " scenes=" << spawn.versionScenes.at(version.first).size()
                    << '\n';
            for (const auto& type : spawn.types)
                std::cout << "  spawn_type=" << type.first
                    << " occurrences=" << type.second << '\n';
            for (const auto& flags : spawn.flags)
                std::cout << "  spawn_flags=" << flags.first
                    << " occurrences=" << flags.second << '\n';
            for (const auto& team : spawn.rpointTeams)
                std::cout << "  spawn_rpoint_team="
                    << static_cast<unsigned int>(team.first)
                    << " occurrences=" << team.second << '\n';
            for (const auto& type : spawn.rpointTypes)
                std::cout << "  spawn_rpoint_type="
                    << static_cast<unsigned int>(type.first)
                    << " occurrences=" << type.second << '\n';
            printFloat("env_radius", spawn.envRadius);
            printFloat("env_power", spawn.envPower);
            printFloat("env_view_distance", spawn.envViewDistance);
            printFloat("env_fog_density", spawn.envFogDensity);
            for (const auto& layoutItem : spawn.layouts)
                std::cout << "  spawn_layout=" << layoutItem.first
                    << " occurrences=" << layoutItem.second << '\n';
        }
    }
    return 0;
}
}

int RunEditorTreePresenterTests();
int RunEditorDocumentTests();
int RunEditorViewportControllerTests();
int RunEditorPreviewSceneTests();
int RunEditorToolControllerTests();
int RunEditorMetadataTests();
int RunEditorSceneProbeTests();
int RunEditorSceneCompressionTests();
int RunEditorHistoricalSceneDocumentTests();
int RunEditorHistoricalObjectBodyDecoderTests();
int RunEditorHistoricalSceneConversionTests();
int RunEditorHistoricalOriginIntegrityTests();
int RunEditorObjectLibraryTests();
int RunEditorStaticMeshTests();
int RunEditorRenderBatchTests();
int RunEditorMaterialTests();
int AuditEditorObjectLibrary(const std::filesystem::path& libraryRoot,
    const std::filesystem::path& sceneRoot);
int DiagnoseFramedObject(const std::filesystem::path& libraryRoot,
    const std::filesystem::path& sceneFile, const std::string& objectName);

int TraceEditorSceneRays(const std::filesystem::path& libraryRoot,
    const std::filesystem::path& sceneFile, const std::filesystem::path& gameDataRoot,
    float x, float y, float z, float pitchMinimum, float pitchMaximum);

int main(int argc, char** argv)
{
    if (argc == 10 && std::string(argv[1]) == "--trace-rays")
        return TraceEditorSceneRays(argv[2], argv[3], argv[4], std::stof(argv[5]),
            std::stof(argv[6]), std::stof(argv[7]), std::stof(argv[8]), std::stof(argv[9]));
    if (argc == 5 && std::string(argv[1]) == "--diagnose-framed-object")
        return DiagnoseFramedObject(argv[2], argv[3], argv[4]);
    if (argc == 4 && std::string(argv[1]) == "--audit-object-library")
        return AuditEditorObjectLibrary(argv[2], argv[3]);
    if (argc == 3 && std::string(argv[1]) == "--audit-scenes")
        return AuditScenes(argv[2]);

    if (argc == 3 && std::string(argv[1]) == "--probe-scene")
    {
        EditorSceneManifest manifest;
        std::string probeReason;
        if (!EditorHistoricalSceneProbe().ProbeSceneFile(argv[2], manifest,
            &probeReason))
        {
            std::cerr << "Scene probe failed: " << probeReason << '\n';
            return 2;
        }
        std::cout << "source=" << manifest.sourceFile << '\n'
            << "version=" << manifest.version << '\n'
            << "chunks=" << manifest.chunks.size() << '\n'
            << "objects=" << manifest.objects.size() << '\n'
            << "compressed_chunks=" << manifest.compressedChunkCount << '\n'
            << "decompressed_chunks=" << manifest.decompressedChunkCount << '\n'
            << "decompression_failures="
            << manifest.decompressionFailureCount << '\n'
            << "compressed_bytes=" << manifest.totalCompressedBytes << '\n'
            << "decompressed_bytes=" << manifest.totalDecompressedBytes << '\n'
            << "algorithm=" << (manifest.compressionAlgorithm.empty()
                ? "none" : manifest.compressionAlgorithm) << '\n';
        return 0;
    }

    EditorItemKind parsedKind = EditorItemKind::Unknown;
    Check(ToString(EditorItemKind::Folder) == "folder",
        "folder kind string conversion");
    Check(ParseEditorItemKind("OBJECT", parsedKind) &&
        parsedKind == EditorItemKind::Object,
        "known item kind parsed case-insensitively");
    Check(!ParseEditorItemKind("light", parsedKind),
        "unknown item kind text rejected");
    Check(IsGroupKind(EditorItemKind::Root) &&
        IsGroupKind(EditorItemKind::Folder),
        "root and folder classified as groups");
    Check(IsLeafKind(EditorItemKind::Object) &&
        !IsLeafKind(EditorItemKind::Unknown),
        "object classified as leaf without guessing unknown");

    EditorTreeModel model = EditorTreeModel::CreateDemoScene();
    Check(model.Root() != nullptr, "demo root exists");
    Check(model.FindByPath("Scene (demo data)/Objects/actor") != nullptr,
        "known demo path exists");
    Check(model.Root()->Kind() == EditorItemKind::Root,
        "demo root kind");

    Check(ToString(EditorPropertyType::String) == "string" &&
        ToString(EditorPropertyType::Integer) == "integer" &&
        ToString(EditorPropertyType::Float) == "float" &&
        ToString(EditorPropertyType::Boolean) == "boolean" &&
        ToString(EditorPropertyType::Choice) == "choice" &&
        ToString(EditorPropertyType::ReadOnlyText) == "read-only text",
        "property type names");

    EditorTreeNode* objects = model.FindByPath("Scene (demo data)/Objects");
    Check(objects != nullptr, "objects group exists");
    Check(objects && objects->Kind() == EditorItemKind::Folder,
        "demo group kind");
    EditorTreeNode* demoActor =
        model.FindByPath("Scene (demo data)/Objects/actor");
    Check(demoActor && demoActor->Kind() == EditorItemKind::Object,
        "demo scene object kind");
    EditorTreeNode* demoLight =
        model.FindByPath("Scene (demo data)/Lights/sun");
    Check(demoLight && demoLight->Kind() == EditorItemKind::Object,
        "demo light remains generic object kind");
    EditorTreeNode* demoSound =
        model.FindByPath("Scene (demo data)/Sounds/ambient");
    Check(demoSound && demoSound->Kind() == EditorItemKind::Object,
        "demo sound remains generic object kind");
    EditorTreeNode* demoSpawn =
        model.FindByPath("Scene (demo data)/Spawn Elements");
    Check(demoSpawn && demoSpawn->Kind() == EditorItemKind::Folder,
        "demo spawn collection remains folder kind");
    if (objects)
    {
        const std::string name0 = model.MakeUniqueChildName(*objects, "new_object");
        EditorTreeNode& object0 = model.AddChild(*objects, name0, "demo scene object");
        const std::string name1 = model.MakeUniqueChildName(*objects, "new_object");
        EditorTreeNode& object1 = model.AddChild(*objects, name1, "demo scene object");
        const std::string name2 = model.MakeUniqueChildName(*objects, "new_object");
        Check(name0 == "new_object", "first unique child name");
        Check(name1 == "new_object_1", "second unique child name");
        Check(name2 == "new_object_2", "third unique child name");
        Check(model.FindChildCaseInsensitive(*objects, "NEW_OBJECT_1") == &object1,
            "case-insensitive child lookup");

        std::string reason;
        Check(model.RenameNode(object0, "renamed_object", &reason),
            "unique rename accepted");
        Check(object0.Path() == "Scene (demo data)/Objects/renamed_object",
            "renamed node path refreshed");
        Check(!model.RenameNode(object0, "", &reason), "empty rename rejected");
        Check(!model.RenameNode(object0, "NEW_OBJECT_1", &reason),
            "case-insensitive duplicate rename rejected");

        EditorTreeNode& parent = model.AddChild(*objects, "parent", "demo group");
        EditorTreeNode& descendant = model.AddChild(parent, "child", "demo scene object");
        Check(model.RenameNode(parent, "renamed_parent", &reason),
            "parent rename accepted");
        Check(descendant.Path() ==
            "Scene (demo data)/Objects/renamed_parent/child",
            "descendant path refreshed after parent rename");
        const std::string descendantPath = descendant.Path();
        Check(model.DeleteNode(parent, &reason), "child subtree deletion accepted");
        Check(model.FindByPath(descendantPath) == nullptr,
            "deleted descendant removed from lookup");
    }

    EditorTreeModel propertyModel = EditorTreeModel::CreateDemoScene();
    EditorTreeNode* propertyActor =
        propertyModel.FindByPath("Scene (demo data)/Objects/actor");
    EditorTreeNode* propertyObjects =
        propertyModel.FindByPath("Scene (demo data)/Objects");
    Check(propertyActor && propertyObjects, "property test fixtures exist");
    if (propertyActor && propertyObjects)
    {
        EditorTreeNode& propertyChild = propertyModel.AddChild(
            *propertyActor, "child", "demo scene object", EditorItemKind::Object);
        EditorPropertySet propertySet = BuildEditorNodePropertySet(*propertyActor);
        Check(propertySet.Properties().size() == 8 &&
            propertySet.Find("LABEL") && propertySet.Find("category") &&
            propertySet.Find("kind") && propertySet.Find("path") &&
            propertySet.Find("asset_id") &&
            propertySet.Find("position.x") && propertySet.Find("position.y") &&
            propertySet.Find("position.z"),
            "node property set contains stable keys");
        Check(!propertySet.Find("label")->readOnly &&
            !propertySet.Find("category")->readOnly &&
            propertySet.Find("kind")->readOnly &&
            propertySet.Find("path")->readOnly &&
            propertySet.Find("asset_id")->readOnly,
            "node property editability");

        propertyModel.SetNodeAssetId(
            *propertyActor, "imported.section.wpn_ak74");
        EditorAssetDescriptor importedDescriptor;
        importedDescriptor.id = "imported.section.wpn_ak74";
        importedDescriptor.sourceKind =
            EditorAssetSourceKind::ImportedSpawnMetadata;
        importedDescriptor.sourceSection = "wpn_ak74";
        importedDescriptor.sourceFile = "weapons.ltx";
        propertySet = BuildEditorNodePropertySet(
            *propertyActor, &importedDescriptor);
        Check(propertySet.Find("prototype_section") &&
            propertySet.Find("prototype_section")->value == "wpn_ak74" &&
            propertySet.Find("metadata_resolution")->value == "resolved" &&
            propertySet.Find("metadata_source")->value == "weapons.ltx" &&
            propertySet.Find("prototype_section")->readOnly,
            "resolved imported prototype exposes read-only provenance");
        propertySet = BuildEditorNodePropertySet(*propertyActor);
        Check(propertySet.Find("metadata_resolution") &&
            propertySet.Find("metadata_resolution")->value == "unresolved" &&
            !propertySet.Find("metadata_source"),
            "missing session catalog preserves imported identity as unresolved");
        propertyModel.SetNodeAssetId(*propertyActor, "");

        EditorPropertyApplyResult apply = ApplyEditorNodeProperty(
            propertyModel, *propertyActor, "label", "stalker");
        Check(apply.success && apply.requiresTreeRebuild &&
            apply.requiresPropertyRefresh,
            "label property apply result flags");
        Check(propertyActor->Path() == "Scene (demo data)/Objects/stalker" &&
            propertyChild.Path() == "Scene (demo data)/Objects/stalker/child",
            "label property refreshes node and descendant paths");
        const std::string acceptedPath = propertyActor->Path();
        apply = ApplyEditorNodeProperty(propertyModel, *propertyActor, "label", "");
        Check(!apply.success && propertyActor->Path() == acceptedPath,
            "empty label property rejected without mutation");
        apply = ApplyEditorNodeProperty(
            propertyModel, *propertyActor, "label", "PHYSIC_OBJECT");
        Check(!apply.success && propertyActor->Label() == "stalker",
            "case-insensitive duplicate label property rejected");
        apply = ApplyEditorNodeProperty(
            propertyModel, *propertyActor, "category", "custom display");
        Check(apply.success && !apply.requiresTreeRebuild &&
            apply.requiresPropertyRefresh &&
            propertyActor->Category() == "custom display",
            "category property applies without tree rebuild");
        apply = ApplyEditorNodeProperty(propertyModel, *propertyActor, "kind", "folder");
        Check(!apply.success && propertyActor->Kind() == EditorItemKind::Object,
            "read-only kind property rejected");
        apply = ApplyEditorNodeProperty(propertyModel, *propertyActor, "path", "other");
        Check(!apply.success && propertyActor->Path() == acceptedPath,
            "read-only path property rejected");
        apply = ApplyEditorNodeProperty(
            propertyModel, *propertyActor, "asset_id", "demo.actor");
        Check(!apply.success && propertyActor->AssetId().empty(),
            "read-only asset id property rejected");
        apply=ApplyEditorNodeProperty(propertyModel,*propertyActor,"position.x","12.5");
        Check(apply.success && propertyActor->Transform().x==12.5f,"position property applies");
        apply=ApplyEditorNodeProperty(propertyModel,*propertyActor,"position.x","nan");
        Check(!apply.success && propertyActor->Transform().x==12.5f,"non-finite position rejected atomically");
    }

    std::string reason;
    Check(!model.DeleteNode(*model.Root(), &reason), "root deletion rejected");

    EditorTreeNode& escaped = model.AddChild(*model.Root(),
        "quoted\"\\line\nitem", "category\tvalue");
    model.SetNodeAssetId(escaped, "unknown.prototype");
    std::string snapshot;
    Check(SerializeEditorTreeSnapshot(model, snapshot, &reason),
        "snapshot serialization succeeds");
    Check(snapshot.find("# wxSDKEditor tree snapshot v5\n") == 0,
        "snapshot writer emits v5 header");

    EditorTreeModel loaded;
    Check(DeserializeEditorTreeSnapshot(loaded, snapshot, &reason),
        "snapshot deserialization succeeds");
    Check(loaded.FindByPath("Scene (demo data)/Objects/actor") != nullptr,
        "known path survives snapshot round trip");
    Check(loaded.FindByPath("Scene (demo data)/Objects/actor")->Kind() ==
        EditorItemKind::Object,
        "item kind survives v3 snapshot round trip");
    Check(loaded.FindByPath("Scene (demo data)/Objects/actor")->Transform().x==-4.0f,
        "transform survives v3 snapshot round trip");
    EditorTreeNode* loadedEscaped = loaded.FindByLabel(escaped.Label());
    Check(loadedEscaped != nullptr, "escaped label survives snapshot round trip");
    Check(loadedEscaped && loadedEscaped->Category() == "category\tvalue",
        "escaped category survives snapshot round trip");
    Check(loadedEscaped && loadedEscaped->AssetId() == "unknown.prototype",
        "unknown asset id survives v4 snapshot round trip");

    EditorTreeModel preserved = EditorTreeModel::CreateDemoScene();
    Check(RejectsSnapshot(preserved, "bad header\n"), "malformed header rejected");
    Check(preserved.FindByPath("Scene (demo data)/Objects/actor") != nullptr,
        "failed load preserves existing model");
    Check(RejectsSnapshot(preserved, std::string(Header) + "bad node\n"),
        "malformed node line rejected");
    Check(RejectsSnapshot(preserved, std::string(Header) +
        "node depth=0 label=\"Root\" category=\"root\" path=\"Root\"\n"
        "node depth=2 label=\"child\" category=\"item\" path=\"Root/child\"\n"),
        "invalid hierarchy depth rejected");
    Check(RejectsSnapshot(preserved, std::string(Header) +
        "node depth=0 label=\"\" category=\"root\" path=\"\"\n"),
        "empty label rejected");
    Check(RejectsSnapshot(preserved, std::string(Header) +
        "node depth=0 label=\"Root\" category=\"root\" path=\"Root\"\n"
        "node depth=1 label=\"child\" category=\"item\" path=\"Root/child\"\n"
        "node depth=1 label=\"CHILD\" category=\"item\" path=\"Root/CHILD\"\n"),
        "case-insensitive duplicate sibling rejected");
    Check(RejectsSnapshot(preserved, std::string(Header) +
        "node depth=0 label=\"Root\" category=\"root\" path=\"Wrong\"\n"),
        "stored path mismatch rejected");
    Check(RejectsSnapshot(preserved,
        "# wxSDKEditor tree snapshot v3\n"
        "node depth=0 kind=\"root\" label=\"Root\" category=\"root\" "
        "path=\"Root\" transform=\"nan 0 0 0 0 0 1 1 1\"\n"),
        "non-finite v3 transform rejected atomically");
    Check(RejectsSnapshot(preserved,
        "# wxSDKEditor tree snapshot v4\n"
        "node depth=0 kind=\"root\" label=\"Root\" category=\"root\" "
        "path=\"Root\" asset=\"broken transform=\"0 0 0 0 0 0 1 1 1\"\n"),
        "malformed v4 asset id is rejected atomically");

    const std::string legacySnapshot = std::string(Header) +
        "node depth=0 label=\"Legacy\" category=\"custom root\" path=\"Legacy\"\n"
        "node depth=1 label=\"Folder\" category=\"demo group\" path=\"Legacy/Folder\"\n"
        "node depth=2 label=\"Item\" category=\"custom category\" path=\"Legacy/Folder/Item\"\n";
    EditorTreeModel legacyLoaded;
    Check(DeserializeEditorTreeSnapshot(legacyLoaded, legacySnapshot, &reason),
        "v1 snapshot remains readable");
    Check(legacyLoaded.Root()->Kind() == EditorItemKind::Root,
        "v1 structural root inferred as root kind");
    Check(legacyLoaded.FindByPath("Legacy/Folder")->Kind() ==
        EditorItemKind::Folder,
        "v1 known group category inferred as folder kind");
    Check(legacyLoaded.FindByPath("Legacy/Folder/Item")->Kind() ==
        EditorItemKind::Unknown,
        "v1 custom category remains unknown kind");
    Check(legacyLoaded.FindByPath("Legacy/Folder/Item")->Transform()
        .NearlyEquals(EditorTransform{}),
        "v1 nodes receive default transforms");
    Check(legacyLoaded.FindByPath("Legacy/Folder/Item")->AssetId().empty(),
        "v1 nodes receive empty asset ids");

    const std::string v2Snapshot =
        "# wxSDKEditor tree snapshot v2\n"
        "node depth=0 kind=\"root\" label=\"V2\" category=\"root\" path=\"V2\"\n"
        "node depth=1 kind=\"object\" label=\"Item\" category=\"object\" path=\"V2/Item\"\n";
    EditorTreeModel v2Loaded;
    Check(DeserializeEditorTreeSnapshot(v2Loaded, v2Snapshot, &reason) &&
        v2Loaded.FindByPath("V2/Item")->Transform()
            .NearlyEquals(EditorTransform{}),
        "v2 nodes remain readable with default transforms");
    Check(v2Loaded.FindByPath("V2/Item")->AssetId().empty(),
        "v2 nodes receive empty asset ids");

    const std::string v3Snapshot =
        "# wxSDKEditor tree snapshot v3\n"
        "node depth=0 kind=\"root\" label=\"V3\" category=\"root\" "
        "path=\"V3\" transform=\"0 0 0 0 0 0 1 1 1\"\n";
    EditorTreeModel v3Loaded;
    Check(DeserializeEditorTreeSnapshot(v3Loaded, v3Snapshot, &reason) &&
        v3Loaded.Root()->AssetId().empty(),
        "v3 snapshot remains readable with empty asset id");

    const std::string pathList =
        "# wxSDKEditor path list v1\n"
        "\n"
        "/Scene/Objects/actor | demo scene object\n"
        "/Scene/Objects/level_changer\n"
        "/Scene/Lights/sun | demo light\n";
    EditorTreeModel imported;
    Check(ImportEditorTreePathList(imported, pathList, &reason),
        "path-list import succeeds");
    Check(imported.Root() && imported.Root()->Label() == "Scene",
        "path-list root created from first component");
    EditorTreeNode* importedObjects = imported.FindByPath("Scene/Objects");
    Check(importedObjects && importedObjects->Category() == "imported group",
        "implicit group uses imported group category");
    Check(importedObjects && importedObjects->Kind() == EditorItemKind::Folder,
        "implicit group maps to folder kind");
    EditorTreeNode* defaultCategory =
        imported.FindByPath("Scene/Objects/level_changer");
    Check(defaultCategory && defaultCategory->Category() == "imported item",
        "missing category uses imported item default");
    Check(defaultCategory && defaultCategory->Kind() == EditorItemKind::Object,
        "default imported item maps to object kind");
    Check(imported.FindByPath("Scene/Lights/sun") != nullptr,
        "comments and blank lines are ignored");

    EditorTreeModel customImported;
    Check(ImportEditorTreePathList(customImported,
        "/Custom/Items/value | custom category\n", &reason),
        "custom category import succeeds");
    Check(customImported.FindByPath("Custom/Items/value")->Kind() ==
        EditorItemKind::Unknown,
        "custom category falls back to unknown kind");

    EditorTreeModel queryModel = EditorTreeModel::CreateDemoScene();
    queryModel.AddChild(*queryModel.Root(), "custom", "custom category");
    EditorTreeQueryOptions query;
    query.text = "ACT";
    EditorTreeQueryResult queryResults = QueryEditorTree(queryModel, query);
    Check(queryResults.size() == 1 && queryResults.front()->Label() == "actor",
        "default query is case-insensitive label substring");

    query.exactMatch = true;
    query.text = "ACT";
    Check(QueryEditorTree(queryModel, query).empty(),
        "exact query compares the complete label");
    query.text = "actor";
    Check(QueryEditorTree(queryModel, query).size() == 1,
        "exact label query succeeds");

    query.matchLabel = false;
    query.matchPath = true;
    query.exactMatch = false;
    query.text = "objects/actor";
    Check(QueryEditorTree(queryModel, query).size() == 1,
        "query can match model-generated path");
    query.caseSensitive = true;
    query.text = "Objects/Actor";
    Check(QueryEditorTree(queryModel, query).empty(),
        "case-sensitive query preserves case");

    query = {};
    query.kind = EditorItemKind::Folder;
    queryResults = QueryEditorTree(queryModel, query);
    Check(queryResults.size() == 5 && queryResults.front()->Label() == "Objects",
        "empty folder query returns folders in traversal order");
    query.kind = EditorItemKind::Object;
    Check(QueryEditorTree(queryModel, query).size() == 6,
        "object kind filter");
    query.kind = EditorItemKind::Root;
    Check(QueryEditorTree(queryModel, query).size() == 1,
        "root kind filter");
    query.kind = EditorItemKind::Unknown;
    queryResults = QueryEditorTree(queryModel, query);
    Check(queryResults.size() == 1 && queryResults.front()->Label() == "custom",
        "unknown kind filter");

    query = {};
    queryResults = QueryEditorTree(queryModel, query);
    Check(queryResults.size() == 13 &&
        queryResults[0]->Label() == "Scene (demo data)" &&
        queryResults[1]->Label() == "Objects" &&
        queryResults[2]->Label() == "actor",
        "empty query returns all nodes in stable pre-order");
    query.text = "does-not-exist";
    Check(QueryEditorTree(queryModel, query).empty(), "query no-result behavior");
    Check(queryModel.FindByPath("Scene (demo data)/Objects/actor") != nullptr,
        "query does not mutate model");

    EditorTreeModel moveModel;
    EditorTreeNode& moveRoot = moveModel.CreateRoot(
        "Root", "test root", EditorItemKind::Root);
    EditorTreeNode& folderA = moveModel.AddChild(
        moveRoot, "FolderA", "test folder", EditorItemKind::Folder);
    EditorTreeNode& folderB = moveModel.AddChild(
        moveRoot, "FolderB", "test folder", EditorItemKind::Folder);
    EditorTreeNode& movingObject = moveModel.AddChild(
        folderA, "actor", "test object", EditorItemKind::Object);
    EditorTreeNode& nestedFolder = moveModel.AddChild(
        folderA, "Nested", "test folder", EditorItemKind::Folder);
    EditorTreeNode& nestedObject = moveModel.AddChild(
        nestedFolder, "child", "test object", EditorItemKind::Object);
    EditorTreeNode& duplicate = moveModel.AddChild(
        folderB, "ACTOR", "test object", EditorItemKind::Object);
    std::string moveReason;
    Check(!moveModel.MoveNode(movingObject, folderB, &moveReason),
        "case-insensitive destination duplicate rejects move");
    Check(movingObject.Parent() == &folderA &&
        movingObject.Path() == "Root/FolderA/actor",
        "failed duplicate move leaves hierarchy unchanged");
    Check(moveModel.DeleteNode(duplicate, &moveReason),
        "duplicate fixture removed");
    EditorTreeNode* movingAddress = &movingObject;
    Check(moveModel.MoveNode(movingObject, folderB, &moveReason),
        "object moves between folders");
    Check(&movingObject == movingAddress && movingObject.Parent() == &folderB,
        "move preserves node address and updates parent");
    Check(moveModel.FindByPath("Root/FolderA/actor") == nullptr &&
        moveModel.FindByPath("Root/FolderB/actor") == &movingObject,
        "object old path stops resolving and new path resolves");
    Check(movingObject.Label() == "actor" &&
        movingObject.Category() == "test object" &&
        movingObject.Kind() == EditorItemKind::Object,
        "move preserves node metadata");
    Check(!moveModel.MoveNode(moveRoot, folderA, &moveReason),
        "root move rejected");
    Check(!moveModel.MoveNode(folderA, folderA, &moveReason),
        "self move rejected");
    Check(!moveModel.MoveNode(folderA, nestedFolder, &moveReason),
        "descendant-cycle move rejected");
    Check(!moveModel.MoveNode(nestedFolder, movingObject, &moveReason),
        "move into object rejected");

    EditorSelectionModel movedSelection;
    movedSelection.Select(&folderA);
    movedSelection.Select(&nestedObject);
    const std::string oldFolderPath = folderA.Path();
    Check(moveModel.MoveNode(folderA, folderB, &moveReason),
        "folder with descendants moves");
    movedSelection.RemapPathPrefix(oldFolderPath, folderA.Path());
    Check(folderA.Path() == "Root/FolderB/FolderA" &&
        nestedObject.Path() == "Root/FolderB/FolderA/Nested/child",
        "folder move refreshes descendant paths");
    Check(moveModel.FindByPath("Root/FolderA/Nested/child") == nullptr &&
        moveModel.FindByPath("Root/FolderB/FolderA/Nested/child") == &nestedObject,
        "folder old descendant path stops resolving and new path resolves");
    const std::vector<std::string> remappedPaths =
        movedSelection.GetSelectedPaths(moveModel);
    Check(remappedPaths.size() == 2 &&
        remappedPaths[0] == "Root/FolderB/FolderA" &&
        remappedPaths[1] == "Root/FolderB/FolderA/Nested/child",
        "selected node and descendant paths remap after folder move");
    Check(movedSelection.IsSelected(&folderA) &&
        movedSelection.IsSelected(&nestedObject),
        "remapped selection resolves deterministically");

    std::string movedSnapshot;
    EditorTreeModel movedRoundTrip;
    Check(SerializeEditorTreeSnapshot(moveModel, movedSnapshot, &moveReason) &&
        DeserializeEditorTreeSnapshot(movedRoundTrip, movedSnapshot, &moveReason),
        "moved model survives snapshot round trip");
    Check(movedRoundTrip.FindByPath(
        "Root/FolderB/FolderA/Nested/child") != nullptr,
        "moved descendant path survives snapshot round trip");

    EditorSelectionModel selection;
    EditorTreeNode* selectedActor =
        queryModel.FindByPath("Scene (demo data)/Objects/actor");
    EditorTreeNode* selectedLights =
        queryModel.FindByPath("Scene (demo data)/Lights");
    EditorTreeNode* selectedSun =
        queryModel.FindByPath("Scene (demo data)/Lights/sun");
    selection.Select(nullptr);
    selection.Select(selectedSun);
    selection.Select(selectedActor);
    selection.Select(selectedActor);
    selection.Select(selectedLights);
    Check(selection.SelectedCount() == 3,
        "selection ignores null and duplicate nodes");
    Check(selection.IsSelected(selectedActor), "selected node lookup");
    std::vector<std::string> selectedPaths =
        selection.GetSelectedPaths(queryModel);
    Check(selectedPaths.size() == 3 &&
        selectedPaths[0] == "Scene (demo data)/Objects/actor" &&
        selectedPaths[1] == "Scene (demo data)/Lights" &&
        selectedPaths[2] == "Scene (demo data)/Lights/sun",
        "selected paths follow deterministic model traversal order");
    const std::vector<std::string> selectedLabels =
        selection.GetSelectedLabels(queryModel);
    Check(selectedLabels.size() == 3 && selectedLabels[0] == "actor",
        "selected labels are distinct from full paths");
    selectedPaths = selection.GetSelectedPaths(
        queryModel, "Scene (demo data)/Lights");
    Check(selectedPaths.size() == 2,
        "selected path prefix filter uses raw path prefix");
    selectedPaths = selection.GetSelectedPaths(
        queryModel, {}, EditorItemKind::Folder);
    Check(selectedPaths.size() == 1 && selectedPaths[0] ==
        "Scene (demo data)/Lights",
        "selected kind filter");
    selection.Toggle(selectedActor);
    Check(!selection.IsSelected(selectedActor), "toggle deselects selected node");
    selection.Toggle(selectedActor);
    selection.Deselect(selectedSun);
    Check(!selection.IsSelected(selectedSun), "explicit deselect");
    selection.Select(selectedSun);
    std::string deleteReason;
    Check(queryModel.DeleteNode(*selectedSun, &deleteReason),
        "selection stale-path test deletes node");
    selection.Prune(queryModel);
    Check(selection.SelectedCount() == 2,
        "prune removes stale path after delete");
    EditorTreeModel replacement = EditorTreeModel::CreateDemoScene();
    selection.Prune(replacement);
    Check(selection.SelectedCount() == 2,
        "path selection resolves across matching model replacement");
    selection.Clear();
    Check(selection.SelectedCount() == 0, "selection clear");

    std::string importedSnapshot;
    EditorTreeModel importedRoundTrip;
    Check(SerializeEditorTreeSnapshot(imported, importedSnapshot, &reason) &&
        DeserializeEditorTreeSnapshot(importedRoundTrip, importedSnapshot, &reason),
        "imported model survives snapshot round trip");
    Check(importedRoundTrip.FindByPath("Scene/Lights/sun") != nullptr,
        "imported path survives snapshot round trip");

    EditorTreeModel importPreserved = EditorTreeModel::CreateDemoScene();
    Check(!ImportEditorTreePathList(importPreserved,
        "/Scene/Objects/actor\n/scene/objects/ACTOR\n", &reason),
        "case-insensitive duplicate full path rejected");
    Check(importPreserved.FindByPath("Scene (demo data)/Objects/actor") != nullptr,
        "failed path-list import preserves existing model");
    Check(!ImportEditorTreePathList(importPreserved,
        "Scene/Objects/actor\n", &reason),
        "relative path rejected");
    Check(!ImportEditorTreePathList(importPreserved,
        "/Scene//actor\n", &reason),
        "empty path component rejected");

    failures += RunEditorTreePresenterTests();
    failures += RunEditorDocumentTests();
    failures += RunEditorViewportControllerTests();
    failures += RunEditorPreviewSceneTests();
    failures += RunEditorToolControllerTests();
    failures += RunEditorMetadataTests();
    failures += RunEditorSceneProbeTests();
    failures += RunEditorSceneCompressionTests();
    failures += RunEditorHistoricalSceneDocumentTests();
    failures += RunEditorHistoricalObjectBodyDecoderTests();
    failures += RunEditorHistoricalSceneConversionTests();
    failures += RunEditorHistoricalOriginIntegrityTests();
    failures += RunEditorObjectLibraryTests();
    failures += RunEditorStaticMeshTests();
    failures += RunEditorRenderBatchTests();
    failures += RunEditorMaterialTests();

    if (failures)
    {
        std::cerr << failures << " editor model test(s) failed.\n";
        return 1;
    }

    std::cout << "PASS: wxSDKEditor model, document, viewport, preview, snapshot, and presenter tests\n";
    return 0;
}

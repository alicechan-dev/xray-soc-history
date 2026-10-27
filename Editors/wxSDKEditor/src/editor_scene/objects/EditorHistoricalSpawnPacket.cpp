#include "editor_scene/objects/EditorHistoricalSpawnPacket.h"

#include "editor_scene/EditorBinaryReader.h"

#include <cmath>

namespace
{
constexpr std::uint16_t SpawnMessage = 1;         // M_SPAWN (xrMessages.h)
constexpr std::uint16_t SpawnVersionFlag = 1u << 5;  // M_SPAWN_VERSION
constexpr std::size_t MaximumString = 4096;

bool Fail(const char* message, std::string* reason)
{
    if (reason) *reason = message;
    return false;
}

bool ReadU8(EditorBinaryReader& reader, std::uint8_t& value)
{
    return reader.ReadBytes(&value, 1);
}

bool ReadVector(EditorBinaryReader& reader, float (&value)[3])
{
    for (float& component : value)
        if (!reader.ReadFloat(component) || !std::isfinite(component)) return false;
    return true;
}
}

bool ReadEditorHistoricalSpawnPacket(const std::uint8_t* data, std::size_t size,
    EditorHistoricalSpawnPacket& packet, std::string* reason)
{
    packet = {};
    EditorBinaryReader reader(data, size);
    std::uint16_t message = 0, flags = 0, ignored16 = 0;
    std::uint8_t ignored8 = 0;
    // CSE_Abstract::Spawn_Read.
    if (!reader.ReadU16(message) || message != SpawnMessage)
        return Fail("Spawn packet does not start with M_SPAWN.", reason);
    if (!reader.ReadCString(packet.section, MaximumString) ||
        !reader.ReadCString(packet.name, MaximumString) ||
        !ReadU8(reader, ignored8) || !ReadU8(reader, ignored8) ||  // s_gameid, s_RP
        !ReadVector(reader, packet.position) || !ReadVector(reader, packet.angle))
        return Fail("Spawn packet header is truncated.", reason);
    for (int i = 0; i < 4; ++i)  // RespawnTime, ID, ID_Parent, ID_Phantom
        if (!reader.ReadU16(ignored16)) return Fail("Spawn packet header is truncated.", reason);
    if (!reader.ReadU16(flags)) return Fail("Spawn packet header is truncated.", reason);
    if (!(flags & SpawnVersionFlag) || !reader.ReadU16(packet.version) || packet.version == 0)
        return Fail("Spawn packet has no version.", reason);
    const std::uint16_t version = packet.version;
    if (version > 69 && !reader.ReadU16(ignored16))  // m_script_version
        return Fail("Spawn packet header is truncated.", reason);
    if (version > 70)
    {
        std::uint8_t clientData = 0;
        if (!ReadU8(reader, clientData) || !reader.Skip(clientData))
            return Fail("Spawn packet client data is truncated.", reason);
    }
    if (version > 79 && !reader.ReadU16(ignored16))  // m_tSpawnID
        return Fail("Spawn packet header is truncated.", reason);
    float probability = 0.0f;
    if (version > 82 && !reader.ReadFloat(probability))
        return Fail("Spawn packet header is truncated.", reason);
    // Spawn_Write measures the state size from the start of this u16, so it
    // counts its own two bytes.
    std::uint16_t stateSize = 0;
    EditorBinaryReader state(nullptr, 0);
    if (!reader.ReadU16(stateSize) || stateSize < 2 || !reader.Slice(stateSize - 2u, state))
        return Fail("Spawn packet state block is truncated.", reason);

    // CSE_ALifeObject::STATE_Read.
    std::uint32_t ignored32 = 0;
    bool ok = true;
    if (version >= 1)
    {
        if (version > 24) { if (version < 83) ok = ok && state.ReadFloat(probability); }
        else ok = ok && ReadU8(state, ignored8);
        if (version < 83) ok = ok && state.ReadU32(ignored32);
        if (version < 4) ok = ok && state.ReadU16(ignored16);
        float distance = 0.0f;
        ok = ok && state.ReadU16(ignored16) && state.ReadFloat(distance);  // _GRAPH_ID (u16), m_fDistance
    }
    if (version >= 4) ok = ok && state.ReadU32(ignored32);  // m_bDirectControl
    if (version >= 8) ok = ok && state.ReadU32(ignored32);  // m_tNodeID
    if (version > 22 && version <= 79) ok = ok && state.ReadU16(ignored16);  // _SPAWN_ID
    if (version > 23) ok = ok && state.ReadCString(packet.groupControl, MaximumString);
    if (version > 49) ok = ok && state.ReadU32(ignored32);  // m_flags
    if (version > 57) ok = ok && state.ReadCString(packet.customData, MaximumString);
    if (version > 61) ok = ok && state.ReadU32(ignored32);  // _STORY_ID (u32)
    if (!ok) return Fail("Spawn packet object state is truncated.", reason);

    // The next string; CSE_Visual::visual_read for visual entities.
    std::string candidate;
    if (version >= 14 && state.ReadCString(candidate, MaximumString) && !candidate.empty())
    {
        packet.hasVisualCandidate = true;
        packet.visualCandidate = std::move(candidate);
    }
    if (reason) reason->clear();
    return true;
}

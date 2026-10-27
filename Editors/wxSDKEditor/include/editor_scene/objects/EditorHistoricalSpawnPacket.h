#ifndef XR_WX_SDK_EDITOR_HISTORICAL_SPAWN_PACKET_H
#define XR_WX_SDK_EDITOR_HISTORICAL_SPAWN_PACKET_H

#include <cstddef>
#include <cstdint>
#include <string>

// Leading fields of a CSpawnPoint runtime packet, read exactly as build-1935
// xrSE_Factory reads them: CSE_Abstract::Spawn_Read (xrServer_Object_Base.cpp),
// then CSE_ALifeObject::STATE_Read (xrServer_Objects_ALife.cpp), then the
// string that follows.  For entities whose STATE_Read begins with
// CSE_ALifeDynamicObjectVisual (version > 31) or CSE_ALifeObjectPhysic
// (version >= 14) that string is CSE_Visual::visual_name, the model the level
// editor draws for the spawn (CSpawnPoint::CLE_Visual).  Other entity classes
// continue with unrelated data, so the candidate means nothing until it names
// an existing game model.
struct EditorHistoricalSpawnPacket
{
    std::string section;
    std::string name;
    float position[3]{};
    float angle[3]{};
    std::uint16_t version = 0;
    std::string groupControl;   // m_caGroupControl (version > 23)
    std::string customData;     // m_ini_string (version > 57)
    bool hasVisualCandidate = false;
    std::string visualCandidate;
};

// False (with a reason) for a packet that is not an M_SPAWN with a version, or
// whose fields run past the packet or the state block.  A missing candidate
// is not an error.
bool ReadEditorHistoricalSpawnPacket(const std::uint8_t* data, std::size_t size,
    EditorHistoricalSpawnPacket& packet, std::string* reason = nullptr);

#endif

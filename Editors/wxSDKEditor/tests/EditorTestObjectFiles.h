#ifndef XR_WX_SDK_EDITOR_TEST_OBJECT_FILES_H
#define XR_WX_SDK_EDITOR_TEST_OBJECT_FILES_H

// Writes minimal synthetic build-1935 style .object files for tests.  Only
// test fixtures in a temporary directory are produced; no historical asset is
// read or modified.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace editor_test_objects
{
using Bytes = std::vector<unsigned char>;
struct Position { float x, y, z; };
struct Triangle { std::uint32_t a, b, c; };
struct MeshSpec
{
    std::vector<Position> positions;
    std::vector<Triangle> triangles;
};

inline void U16(Bytes& out, std::uint16_t value)
{ out.push_back(value & 255); out.push_back(value >> 8); }
inline void U32(Bytes& out, std::uint32_t value)
{ for (int i = 0; i < 4; ++i) out.push_back((value >> (i * 8)) & 255); }
inline void F32(Bytes& out, float value)
{ std::uint32_t bits = 0; std::memcpy(&bits, &value, 4); U32(out, bits); }
inline void Z(Bytes& out, const char* value)
{ while (*value) out.push_back(*value++); out.push_back(0); }
inline void Chunk(Bytes& out, std::uint32_t id, const Bytes& payload)
{ U32(out, id); U32(out, static_cast<std::uint32_t>(payload.size())); out.insert(out.end(), payload.begin(), payload.end()); }

inline Bytes BuildObject(const std::vector<MeshSpec>& specs, bool skeletal = false,
    std::uint16_t meshVersion = 0x0011)
{
    Bytes body, payload;
    U16(payload, 0x0010); Chunk(body, 0x0900, payload); payload.clear();
    U32(payload, skeletal ? 1u : 0u); Chunk(body, 0x0903, payload); payload.clear();
    U32(payload, 1); U32(payload, 0); Chunk(body, 0x0911, payload); payload.clear();
    U32(payload, 1); Z(payload, "surface"); Z(payload, "default");
    Z(payload, "default"); Z(payload, "materials\\default");
    Z(payload, "textures\\default"); Z(payload, "Texture");
    U32(payload, 0); U32(payload, 0); U32(payload, 1);
    Chunk(body, 0x0907, payload); payload.clear();

    Bytes meshContainer;
    for (std::size_t meshIndex = 0; meshIndex < specs.size(); ++meshIndex)
    {
        const auto& spec = specs[meshIndex];
        Bytes mesh, value;
        U16(value, meshVersion); Chunk(mesh, 0x1000, value); value.clear();
        Z(value, ("mesh" + std::to_string(meshIndex)).c_str());
        Chunk(mesh, 0x1001, value); value.clear();
        Position minimum{}, maximum{};
        if (!spec.positions.empty()) minimum = maximum = spec.positions.front();
        for (const auto& p : spec.positions)
        {
            minimum.x = (std::min)(minimum.x, p.x); minimum.y = (std::min)(minimum.y, p.y); minimum.z = (std::min)(minimum.z, p.z);
            maximum.x = (std::max)(maximum.x, p.x); maximum.y = (std::max)(maximum.y, p.y); maximum.z = (std::max)(maximum.z, p.z);
        }
        F32(value, minimum.x); F32(value, minimum.y); F32(value, minimum.z);
        F32(value, maximum.x); F32(value, maximum.y); F32(value, maximum.z);
        Chunk(mesh, 0x1004, value); value.clear();
        U32(value, static_cast<std::uint32_t>(spec.positions.size()));
        for (const auto& p : spec.positions) { F32(value, p.x); F32(value, p.y); F32(value, p.z); }
        for (std::size_t i = 0; i < spec.positions.size(); ++i) value.push_back(0);
        Chunk(mesh, 0x1005, value); value.clear();
        U32(value, static_cast<std::uint32_t>(spec.triangles.size()));
        for (const auto& face : spec.triangles)
        {
            U32(value, face.a); U32(value, 0); U32(value, face.b);
            U32(value, 0); U32(value, face.c); U32(value, 0);
        }
        Chunk(mesh, 0x1006, value); value.clear();
        U32(value, static_cast<std::uint32_t>(spec.positions.size()));
        for (std::size_t i = 0; i < spec.positions.size(); ++i) value.push_back(0);
        Chunk(mesh, 0x1008, value); value.clear();
        U16(value, 1); Z(value, "surface");
        U32(value, static_cast<std::uint32_t>(spec.triangles.size()));
        for (std::uint32_t i = 0; i < spec.triangles.size(); ++i) U32(value, i);
        Chunk(mesh, 0x1009, value); value.clear();
        U32(value, 1); Z(value, "Texture"); value.push_back(2);
        value.push_back(0); value.push_back(0);
        U32(value, static_cast<std::uint32_t>(spec.positions.size()));
        for (std::size_t i = 0; i < spec.positions.size() * 2; ++i) F32(value, 0.0f);
        for (std::uint32_t i = 0; i < spec.positions.size(); ++i) U32(value, i);
        Chunk(mesh, 0x1012, value);
        Bytes wrapper; Chunk(wrapper, static_cast<std::uint32_t>(meshIndex), mesh);
        meshContainer.insert(meshContainer.end(), wrapper.begin(), wrapper.end());
    }
    Chunk(body, 0x0910, meshContainer);
    if (skeletal) { Bytes bone; Chunk(body, 0x0921, bone); }
    Bytes file; Chunk(file, 0x7777, body); return file;
}

inline bool Write(const std::filesystem::path& path, const Bytes& bytes)
{
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(stream);
}
}

#endif

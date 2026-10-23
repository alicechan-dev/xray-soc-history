#ifndef XR_WX_SDK_EDITOR_EDITOR_SOLID_SHADING_H
#define XR_WX_SDK_EDITOR_EDITOR_SOLID_SHADING_H

#include "editor_model/EditorTransform.h"
#include "editor_render/EditorGeometryBuffer.h"

#include <array>
#include <cstdint>

enum class EditorSolidShadingMode
{
    Unlit,
    Flat,
    SmoothSolid,
    SmoothSolidShadows
};

enum class EditorShadingDebugMode
{
    Off,
    NormalRgb,
    FlatNormals,
    SmoothNormals,
    LightOnly,
    AmbientOnly,
    ShadowFactor
};

// Lighting rigs for lit preview modes.  Unlit is a shading mode, not a rig:
// it shows the texel unchanged, which is what the build-1935 LevelEditor
// showed by default (psDeviceFlags without rsLighting: D3DRS_AMBIENT white,
// default material (1,1,1), Editors/ECore/Editor/Device.cpp, UI_Main.cpp).
enum class EditorLightingRig : std::uint8_t
{
    // Neutral editor rig: hemisphere ambient plus a wrapped key light,
    // normalized so that a surface facing the key at full exposure shows
    // the unlit texel and no surface is brighter than unlit.
    Studio,
    // The two directional lights TfrmEditLibrary sets for object preview
    // (Editors/LevelEditor/EditLibrary.cpp): (1,-1,1) at 1.0 and (1,-1,-1)
    // at 0.5, no ambient, clamped like fixed-function D3D9 lighting.
    LibraryPreview
};

struct EditorStudioLightingSettings
{
    EditorLightingRig rig = EditorLightingRig::Studio;
    // Direction the key light travels.  The default is the build-1935
    // library preview key (1,-1,1).
    EditorGeometryNormal keyDirection{0.57735f, -0.57735f, 0.57735f};
    // Studio: share of the exposure supplied by ambient light (sky value);
    // the key light supplies the rest.
    float ambientStrength = 0.45f;
    float groundAmbientRatio = 0.6f;
    float wrappedDiffuse = 0.08f;
    bool specularEnabled = true;
    float specularStrength = 0.10f;
    float specularPower = 24.0f;
};

// Library preview lights in travel directions and intensities.
constexpr EditorGeometryNormal EditorLibraryKeyDirection{0.57735f, -0.57735f, 0.57735f};
constexpr float EditorLibraryKeyIntensity = 1.0f;
constexpr EditorGeometryNormal EditorLibraryFillDirection{0.57735f, -0.57735f, -0.57735f};
constexpr float EditorLibraryFillIntensity = 0.5f;

// Light-travel direction from compass azimuth (degrees, 0 = +Z, 90 = +X)
// and elevation (degrees above the horizon) of the light source.
EditorGeometryNormal EditorLightDirectionFromAngles(float azimuthDegrees,
    float elevationDegrees);
void EditorLightAnglesFromDirection(const EditorGeometryNormal& direction,
    float& azimuthDegrees, float& elevationDegrees);

struct EditorStudioLightSample
{
    float ambient = 0.0f;
    float diffuse = 0.0f;
    float specular = 0.0f;
    float red = 0.0f;
    float green = 0.0f;
    float blue = 0.0f;
};

bool ComputeEditorNormalMatrix(const EditorTransform& transform,
    std::array<float, 9>& matrix);
bool TransformEditorNormal(const std::array<float, 9>& matrix,
    const EditorGeometryNormal& source, EditorGeometryNormal& result);
EditorStudioLightSample EvaluateEditorStudioLight(
    const EditorGeometryNormal& normal, const EditorGeometryNormal& viewDirection,
    bool selected, float shadowFactor,
    const EditorStudioLightingSettings& settings = {});

#endif

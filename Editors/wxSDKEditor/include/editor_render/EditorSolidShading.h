#ifndef XR_WX_SDK_EDITOR_EDITOR_SOLID_SHADING_H
#define XR_WX_SDK_EDITOR_EDITOR_SOLID_SHADING_H

#include "editor_model/EditorTransform.h"
#include "editor_render/EditorGeometryBuffer.h"

#include <array>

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

struct EditorStudioLightingSettings
{
    EditorGeometryNormal keyDirection{0.35f, -1.0f, 0.25f};
    float keyIntensity = 0.75f;
    float hemisphereSky = 0.28f;
    float hemisphereGround = 0.09f;
    float wrappedDiffuse = 0.08f;
    float cameraFill = 0.14f;
    bool specularEnabled = true;
    float specularStrength = 0.10f;
    float specularPower = 24.0f;
};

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

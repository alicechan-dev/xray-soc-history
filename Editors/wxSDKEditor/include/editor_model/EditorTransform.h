#ifndef XR_WX_SDK_EDITOR_EDITOR_TRANSFORM_H
#define XR_WX_SDK_EDITOR_EDITOR_TRANSFORM_H

#include <array>
#include <cmath>

struct EditorTransform
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
    float roll = 0.0f;
    float sx = 1.0f;
    float sy = 1.0f;
    float sz = 1.0f;

    bool IsFinite() const;
    bool NearlyEquals(const EditorTransform& other,
        float epsilon = 0.0001f) const;
    void Translate(float dx, float dy, float dz);
};

// The transformed X, Y and Z axes (three rows, scale applied) of an object
// transform, as the build-1935 LevelEditor builds an object's matrix:
// mRotate.setHPB(rotation.y, rotation.x, rotation.z), i.e. Fmatrix::setHPB
// (yaw, pitch, roll), applied after a per-axis scale
// (Editor\LevelEditor\Edit\CustomObject.cpp; setHPB in the SDK's
// Engine\_matrix.h).  Roll turns first, then pitch, then yaw.  A point p maps
// to p.x * row0 + p.y * row1 + p.z * row2 + (x, y, z); every renderer, the
// picker and the overlays use this one basis.
std::array<float, 9> ComputeEditorTransformBasis(const EditorTransform& transform);

#endif

#include "editor_model/EditorTransform.h"

bool EditorTransform::IsFinite() const
{
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
        std::isfinite(yaw) && std::isfinite(pitch) && std::isfinite(roll) &&
        std::isfinite(sx) && std::isfinite(sy) && std::isfinite(sz);
}

bool EditorTransform::NearlyEquals(
    const EditorTransform& other, float epsilon) const
{
    return std::fabs(x - other.x) < epsilon &&
        std::fabs(y - other.y) < epsilon &&
        std::fabs(z - other.z) < epsilon &&
        std::fabs(yaw - other.yaw) < epsilon &&
        std::fabs(pitch - other.pitch) < epsilon &&
        std::fabs(roll - other.roll) < epsilon &&
        std::fabs(sx - other.sx) < epsilon &&
        std::fabs(sy - other.sy) < epsilon &&
        std::fabs(sz - other.sz) < epsilon;
}

void EditorTransform::Translate(float dx, float dy, float dz)
{
    x += dx;
    y += dy;
    z += dz;
}

std::array<float, 9> ComputeEditorTransformBasis(const EditorTransform& transform)
{
    // Fmatrix::setHPB(h, p, b) rows i, j, k.
    const float sh = std::sin(transform.yaw), ch = std::cos(transform.yaw);
    const float sp = std::sin(transform.pitch), cp = std::cos(transform.pitch);
    const float sb = std::sin(transform.roll), cb = std::cos(transform.roll);
    const float cc = ch * cb, cs = ch * sb, sc = sh * cb, ss = sh * sb;
    return {transform.sx * (cc - sp * ss), transform.sx * (-cp * sb), transform.sx * (sp * cs + sc),
        transform.sy * (sp * sc + cs), transform.sy * (cp * cb), transform.sy * (ss - sp * cc),
        transform.sz * (-cp * sh), transform.sz * sp, transform.sz * (cp * ch)};
}

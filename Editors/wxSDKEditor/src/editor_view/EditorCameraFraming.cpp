#include "editor_view/EditorCameraFraming.h"

#include "editor_render/EditorSoftwareWireframeRenderer.h"
#include "editor_render/EditorStaticMeshPicking.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace
{
constexpr float DegreesToRadians = 0.01745329251994329577f;
constexpr float HalfVerticalFovRadians = 0.52359877559829887308f;
constexpr float CandidatePitches[] = {-25.0f, -45.0f, -70.0f};
constexpr float HeadingOffsets[] =
    {45.0f, -45.0f, 90.0f, -90.0f, 135.0f, -135.0f, 180.0f};

float NormalizeYaw(float yaw)
{
    if (!std::isfinite(yaw))
        return 0.0f;
    yaw = std::remainder(yaw, 360.0f);
    return yaw >= 180.0f ? yaw - 360.0f : yaw;
}

EditorCameraFramingPose LookAt(const EditorCameraFramingTarget& target,
    float distance, float yaw, float pitch)
{
    // Inverse of the viewport forward vector (sin yaw cos pitch, sin pitch,
    // cos yaw cos pitch), so the target lands at the view center.
    const float yawRadians = yaw * DegreesToRadians;
    const float pitchRadians = pitch * DegreesToRadians;
    const float forwardX = std::sin(yawRadians) * std::cos(pitchRadians);
    const float forwardY = std::sin(pitchRadians);
    const float forwardZ = std::cos(yawRadians) * std::cos(pitchRadians);
    return {target.x - forwardX * distance, target.y - forwardY * distance,
        target.z - forwardZ * distance, yaw, pitch};
}

bool HasValidBox(const EditorCameraFramingTarget& target)
{
    return target.hasBox && target.minimumX <= target.maximumX &&
        target.minimumY <= target.maximumY && target.minimumZ <= target.maximumZ;
}

// Distance at which a ray aimed at the box center enters the box.
float BoxEntryDistance(const EditorCameraFramingPose& camera,
    const float (&direction)[3], const EditorCameraFramingTarget& target)
{
    const float origins[3]{camera.x, camera.y, camera.z};
    const float minimums[3]{target.minimumX, target.minimumY, target.minimumZ};
    const float maximums[3]{target.maximumX, target.maximumY, target.maximumZ};
    float entry = 0.0f;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (std::fabs(direction[axis]) < 1.0e-8f)
            continue;
        const float first = (minimums[axis] - origins[axis]) / direction[axis];
        const float second = (maximums[axis] - origins[axis]) / direction[axis];
        entry = (std::max)(entry, (std::min)(first, second));
    }
    return entry;
}
}

float EditorCameraFramingDistance(float radius)
{
    const float safeRadius = std::isfinite(radius) && radius > 0.0f
        ? radius : 1.0f;
    return (std::max)(2.0f,
        safeRadius / std::tan(HalfVerticalFovRadians) + safeRadius);
}

std::vector<EditorCameraFramingPose> EditorCameraFramingCandidates(
    const EditorCameraFramingTarget& target, float currentYaw)
{
    const float distance = EditorCameraFramingDistance(target.radius);
    const float heading = NormalizeYaw(currentYaw);
    std::vector<EditorCameraFramingPose> candidates;
    candidates.reserve(std::size(CandidatePitches) *
        (1 + std::size(HeadingOffsets)));
    // Raising the camera keeps the user's heading, so it is tried before
    // turning to another side of the object.
    for (const float pitch : CandidatePitches)
        candidates.push_back(LookAt(target, distance, heading, pitch));
    for (const float pitch : CandidatePitches)
        for (const float offset : HeadingOffsets)
            candidates.push_back(LookAt(target, distance,
                NormalizeYaw(heading + offset), pitch));
    return candidates;
}

EditorCameraFramingResult ChooseEditorCameraFraming(
    const EditorCameraFramingTarget& target, float currentYaw,
    const EditorCameraFramingOcclusion& occluded)
{
    const std::vector<EditorCameraFramingPose> candidates =
        EditorCameraFramingCandidates(target, currentYaw);
    EditorCameraFramingResult result;
    result.pose = candidates.front();
    if (!occluded)
        return result;
    for (std::size_t index = 0; index < candidates.size(); ++index)
    {
        ++result.candidatesTested;
        if (!occluded(candidates[index], target))
        {
            result.pose = candidates[index];
            result.candidate = index;
            return result;
        }
    }
    result.unobstructed = false;
    return result;
}

EditorCameraFramingTarget MakeEditorCameraFramingTarget(
    const EditorWireframeWorldBounds& bounds)
{
    EditorCameraFramingTarget target;
    target.x = bounds.center.x;
    target.y = bounds.center.y;
    target.z = bounds.center.z;
    target.radius = bounds.radius;
    target.hasBox = bounds.valid;
    target.minimumX = bounds.minimum.x;
    target.minimumY = bounds.minimum.y;
    target.minimumZ = bounds.minimum.z;
    target.maximumX = bounds.maximum.x;
    target.maximumY = bounds.maximum.y;
    target.maximumZ = bounds.maximum.z;
    return target;
}

EditorCameraFramingOcclusion MakeEditorStaticMeshFramingOcclusion(
    const EditorRenderScene& scene, const EditorRenderGeometryCache& cache,
    std::string ignoredLogicalPath)
{
    return [&scene, &cache, ignored = std::move(ignoredLogicalPath)](
        const EditorCameraFramingPose& camera,
        const EditorCameraFramingTarget& target)
    {
        const float dx = target.x - camera.x;
        const float dy = target.y - camera.y;
        const float dz = target.z - camera.z;
        const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!std::isfinite(length) || length <= 0.0f)
            return false;
        const float direction[3]{dx / length, dy / length, dz / length};
        // Only geometry between the camera and the object hides it.
        const float clear = HasValidBox(target)
            ? BoxEntryDistance(camera, direction, target)
            : length - target.radius;
        if (!(clear > 0.0f))
            return false;
        EditorStaticMeshRay ray;
        ray.originX = camera.x;
        ray.originY = camera.y;
        ray.originZ = camera.z;
        ray.directionX = direction[0];
        ray.directionY = direction[1];
        ray.directionZ = direction[2];
        ray.maximumDistance = clear;
        ray.anyHit = true;
        return CastEditorStaticMeshRay(scene, cache, ray, ignored).hit;
    };
}

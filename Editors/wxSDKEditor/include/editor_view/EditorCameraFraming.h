#ifndef XR_WX_SDK_EDITOR_EDITOR_CAMERA_FRAMING_H
#define XR_WX_SDK_EDITOR_EDITOR_CAMERA_FRAMING_H

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

class EditorRenderGeometryCache;
class EditorRenderScene;
struct EditorWireframeWorldBounds;

// What Frame Selected looks at: a bounding sphere, plus the world-space box
// when the object has real bounds (placeholders only have the sphere).
struct EditorCameraFramingTarget
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float radius = 1.0f;
    bool hasBox = false;
    float minimumX = 0.0f, minimumY = 0.0f, minimumZ = 0.0f;
    float maximumX = 0.0f, maximumY = 0.0f, maximumZ = 0.0f;
};

// Camera placement in the viewport convention: degrees, yaw 0 looks along
// +Z, positive pitch looks up.
struct EditorCameraFramingPose
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
};

// Returns true when something blocks the line of sight from the candidate
// camera to the target.
using EditorCameraFramingOcclusion = std::function<bool(
    const EditorCameraFramingPose& camera, const EditorCameraFramingTarget& target)>;

struct EditorCameraFramingResult
{
    EditorCameraFramingPose pose;
    // Index into EditorCameraFramingCandidates(); 0 is the preferred view.
    std::size_t candidate = 0;
    std::size_t candidatesTested = 0;
    // False only when every candidate was blocked; the preferred view is
    // used then.
    bool unobstructed = true;
};

// Distance that fits the bounding sphere in the 60 degree vertical field.
float EditorCameraFramingDistance(float radius);

// Every candidate looks straight at the target center.  Order: the current
// heading at 25, 45 and 70 degrees down, then headings +/-45, +/-90, +/-135
// and 180 degrees from it at each of those elevations.  25 degrees down at
// the fitting distance already puts the camera above the bounding sphere.
std::vector<EditorCameraFramingPose> EditorCameraFramingCandidates(
    const EditorCameraFramingTarget& target, float currentYaw);

// First candidate the occlusion test reports clear; deterministic for equal
// inputs.  Without a test the preferred candidate is used.
EditorCameraFramingResult ChooseEditorCameraFraming(
    const EditorCameraFramingTarget& target, float currentYaw,
    const EditorCameraFramingOcclusion& occluded = {});

EditorCameraFramingTarget MakeEditorCameraFramingTarget(
    const EditorWireframeWorldBounds& bounds);

// Line of sight against decoded static meshes, ignoring the framed object
// itself and anything inside its bounds (terrain under a bush, for example).
// The returned test references scene and cache; use it while both live.
EditorCameraFramingOcclusion MakeEditorStaticMeshFramingOcclusion(
    const EditorRenderScene& scene, const EditorRenderGeometryCache& cache,
    std::string ignoredLogicalPath);

#endif

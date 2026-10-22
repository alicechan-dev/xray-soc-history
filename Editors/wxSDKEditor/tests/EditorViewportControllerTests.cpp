#include "editor_view/EditorViewportController.h"
#include "editor_view/IEditorViewportRenderer.h"
#include "editor_view/EditorMoveGizmo.h"

#include <cmath>
#include <iostream>

namespace
{
class FakeViewportRenderer final : public IEditorViewportRenderer
{
public:
    void Resize(int width, int height) override
    {
        ++resizeCount;
        lastWidth = width;
        lastHeight = height;
    }
    void Render(const EditorViewportState& state) override
    {
        ++renderCount;
        lastFrame = state.frameCount;
    }

    int resizeCount = 0;
    int renderCount = 0;
    int lastWidth = 0;
    int lastHeight = 0;
    std::uint64_t lastFrame = 0;
};

bool Near(float left, float right)
{
    return std::fabs(left - right) < 0.001f;
}

// True when the camera's forward vector points at the given world point.
bool LooksAt(const EditorViewportCamera& camera, float x, float y, float z)
{
    constexpr float degreesToRadians = 0.01745329251994329577f;
    const float yaw = camera.yaw * degreesToRadians;
    const float pitch = camera.pitch * degreesToRadians;
    const float dx = x - camera.x, dy = y - camera.y, dz = z - camera.z;
    const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
    return length > 0.0f &&
        Near(dx / length, std::sin(yaw) * std::cos(pitch)) &&
        Near(dy / length, std::sin(pitch)) &&
        Near(dz / length, std::cos(yaw) * std::cos(pitch));
}
}

int RunEditorViewportControllerTests()
{
    int failures = 0;
    const auto check = [&failures](bool condition, const char* message) {
        if (condition)
            return;
        ++failures;
        std::cerr << "FAIL: viewport " << message << '\n';
    };

    FakeViewportRenderer renderer;
    EditorViewportController controller(&renderer);
    controller.OnResize(1280, 720);
    check(controller.State().width == 1280 &&
        controller.State().height == 720 && renderer.resizeCount == 1 &&
        renderer.lastWidth == 1280 && renderer.lastHeight == 720,
        "resize records dimensions and notifies renderer");
    controller.OnResize(-1, -10);
    check(controller.State().width == 0 && controller.State().height == 0,
        "resize clamps negative dimensions");

    controller.OnMouseEnter();
    controller.OnFocusChanged(true);
    controller.OnMouseMove(10, 20);
    check(controller.State().mouseInside && controller.State().mouseX == 10 &&
        controller.State().mouseY == 20,
        "mouse enter and movement update state");
    controller.OnMouseButton(EditorViewportMouseButton::Right, true);
    controller.OnMouseMove(10, 20);
    controller.OnMouseMove(30, 12);
    controller.Tick(1.0);
    check(Near(controller.State().camera.yaw, 5.0f) &&
        Near(controller.State().camera.pitch, 2.0f),
        "right drag looks right and up conventionally");
    const float anchoredYaw = controller.State().camera.yaw;
    controller.OnMouseButton(EditorViewportMouseButton::Right, false);
    controller.OnMouseMove(900, 700);
    controller.OnMouseButton(EditorViewportMouseButton::Right, true);
    controller.OnMouseMove(900, 700);
    check(Near(controller.State().camera.yaw, anchoredYaw),
        "first captured motion anchors without a jump");
    EditorMouseLookSettings look;
    look.invertHorizontal = true;
    look.invertVertical = true;
    look.sensitivity = 0.5f;
    controller.SetMouseLookSettings(look);
    controller.OnMouseMove(910, 710);
    controller.Tick(1.0);
    check(Near(controller.State().camera.yaw, anchoredYaw - 5.0f) &&
        Near(controller.State().camera.pitch, 7.0f),
        "mouse inversion and sensitivity apply independently");
    controller.OnMouseLeave();
    check(!controller.State().mouseInside && !controller.State().rightButton,
        "mouse leave clears pointer button state");

    const float defaultSpeed = controller.State().camera.movementSpeed;
    controller.OnMouseWheel(120);
    check(controller.State().camera.movementSpeed > defaultSpeed,
        "mouse wheel adjusts placeholder movement speed");
    controller.SetMovementSpeed(18.0f);
    check(Near(controller.MovementSpeed(),18.0f),
        "explicit camera movement speed is configurable");

    controller.OnFocusChanged(false);
    const float initialZ = controller.State().camera.z;
    controller.OnKeyDown(EditorViewportKey::Forward);
    controller.Tick(1.0);
    check(Near(controller.State().camera.z, initialZ),
        "unfocused key input does not move camera");
    controller.OnFocusChanged(true);
    controller.OnKeyDown(EditorViewportKey::Forward);
    controller.OnKeyDown(EditorViewportKey::Right);
    controller.Tick(0.5);
    check(controller.State().camera.z > initialZ &&
        controller.State().camera.x > 0.0f,
        "focused keys move placeholder camera deterministically");
    EditorViewportController rotated;
    rotated.OnFocusChanged(true);
    rotated.OnMouseButton(EditorViewportMouseButton::Right, true);
    rotated.OnMouseMove(0, 0);
    rotated.OnMouseMove(360, 0);
    rotated.Tick(1.0);
    rotated.OnMouseButton(EditorViewportMouseButton::Right, false);
    rotated.OnKeyDown(EditorViewportKey::Forward);
    rotated.Tick(1.0);
    check(rotated.State().camera.x > 4.9f &&
        Near(rotated.State().camera.z, -5.0f),
        "forward movement follows camera yaw");
    EditorViewportController pitchedMovement;
    pitchedMovement.OnFocusChanged(true);
    pitchedMovement.OnMouseButton(EditorViewportMouseButton::Right,true);
    pitchedMovement.OnMouseMove(0,0);
    pitchedMovement.OnMouseMove(0,-120);
    pitchedMovement.Tick(1.0);
    pitchedMovement.OnMouseButton(EditorViewportMouseButton::Right,false);
    const float pitchedStartY=pitchedMovement.State().camera.y;
    pitchedMovement.OnKeyDown(EditorViewportKey::Forward);
    pitchedMovement.Tick(1.0);
    check(pitchedMovement.State().camera.y>pitchedStartY,
        "forward movement follows camera pitch");

    EditorViewportController animated;
    check(!animated.IsAnimating(), "an unfocused idle camera is not animating");
    animated.OnFocusChanged(true);
    check(!animated.IsAnimating(), "a focused idle camera is not animating");
    animated.OnKeyDown(EditorViewportKey::Forward);
    check(animated.IsAnimating(), "a held movement key animates the camera");
    animated.Tick(0.016);
    animated.OnKeyUp(EditorViewportKey::Forward);
    check(animated.IsAnimating(), "released movement keeps animating while velocity decays");
    for (int frame = 0; frame < 120 && animated.IsAnimating(); ++frame) animated.Tick(0.016);
    check(!animated.IsAnimating(), "decaying movement settles exactly");
    animated.OnMouseButton(EditorViewportMouseButton::Right, true);
    animated.OnMouseMove(0, 0);
    animated.OnMouseMove(40, 10);
    check(animated.IsAnimating(), "mouse look animates until the smoothed rotation arrives");
    for (int frame = 0; frame < 120 && animated.IsAnimating(); ++frame) animated.Tick(0.016);
    check(!animated.IsAnimating(), "smoothed rotation settles exactly");
    animated.SetCameraOrientation(725.0f, 120.0f);
    check(Near(animated.State().camera.yaw, 5.0f) &&
        Near(animated.State().camera.pitch, 89.0f) && !animated.IsAnimating(),
        "explicit orientation wraps yaw, clamps pitch and does not animate");
    const std::uint64_t frameAfterMove = controller.State().frameCount;
    controller.OnFocusChanged(false);
    const float stoppedZ = controller.State().camera.z;
    controller.Tick(0.5);
    check(Near(controller.State().camera.z, stoppedZ) &&
        controller.State().frameCount == frameAfterMove + 1,
        "focus loss clears movement while tick remains deterministic");

    check(controller.State().gridVisible, "grid defaults visible");
    controller.ToggleGrid();
    check(!controller.State().gridVisible, "grid toggle updates state");
    controller.ResetCamera();
    check(Near(controller.State().camera.x, 0.0f) &&
        Near(controller.State().camera.y, 1.0f) &&
        Near(controller.State().camera.z, -5.0f) &&
        Near(controller.State().camera.yaw, 0.0f) &&
        Near(controller.State().camera.pitch, 0.0f) &&
        Near(controller.State().camera.movementSpeed, 5.0f),
        "camera reset restores documented defaults");
    controller.FrameCameraOn(7.0f, 3.0f, 11.0f, 2.0f);
    check(Near(controller.State().camera.x, 7.0f) &&
        controller.State().camera.y > 3.0f + 2.0f &&
        controller.State().camera.z < 9.0f &&
        Near(controller.State().camera.yaw, 0.0f) &&
        Near(controller.State().camera.pitch, -25.0f) &&
        LooksAt(controller.State().camera, 7.0f, 3.0f, 11.0f),
        "frame-selected keeps yaw zero, looks down at the target from above its bounds");

    {
        EditorCameraFramingTarget target;
        target.x = -4.0f; target.y = 12.0f; target.z = 30.0f; target.radius = 1.5f;
        EditorViewportController framing;
        framing.SetCameraOrientation(30.0f, 10.0f);
        const EditorCameraFramingResult clear = framing.FrameCameraOn(target,
            [](const EditorCameraFramingPose&, const EditorCameraFramingTarget&)
            { return false; });
        const EditorViewportCamera& camera = framing.State().camera;
        const float distance = EditorCameraFramingDistance(target.radius);
        const float dx = target.x - camera.x, dy = target.y - camera.y,
            dz = target.z - camera.z;
        check(clear.unobstructed && clear.candidate == 0 &&
            clear.candidatesTested == 1 && Near(camera.yaw, 30.0f) &&
            Near(camera.pitch, -25.0f) && camera.y > target.y + target.radius &&
            Near(std::sqrt(dx * dx + dy * dy + dz * dz), distance) &&
            LooksAt(camera, target.x, target.y, target.z),
            "unobstructed framing keeps the current yaw and centers the target");

        const auto candidates = EditorCameraFramingCandidates(target, 30.0f);
        bool allCentered = candidates.size() == 24;
        for (const EditorCameraFramingPose& pose : candidates)
        {
            EditorViewportCamera poseCamera;
            poseCamera.x = pose.x; poseCamera.y = pose.y; poseCamera.z = pose.z;
            poseCamera.yaw = pose.yaw; poseCamera.pitch = pose.pitch;
            allCentered = allCentered && pose.pitch < 0.0f &&
                LooksAt(poseCamera, target.x, target.y, target.z);
        }
        const auto again = EditorCameraFramingCandidates(target, 30.0f);
        bool deterministic = again.size() == candidates.size();
        for (std::size_t index = 0; deterministic && index < again.size(); ++index)
            deterministic = again[index].x == candidates[index].x &&
                again[index].y == candidates[index].y &&
                again[index].z == candidates[index].z &&
                again[index].yaw == candidates[index].yaw &&
                again[index].pitch == candidates[index].pitch;
        check(allCentered && deterministic &&
            Near(candidates[1].yaw, 30.0f) && Near(candidates[1].pitch, -45.0f) &&
            Near(candidates[2].pitch, -70.0f) && Near(candidates[3].yaw, 75.0f) &&
            Near(candidates[4].yaw, -15.0f) && Near(candidates[9].yaw, -150.0f) &&
            Near(candidates[23].yaw, -150.0f) && Near(candidates[23].pitch, -70.0f),
            "framing candidates are deterministic, look down and center the target");

        const EditorCameraFramingResult higher = framing.FrameCameraOn(target,
            [](const EditorCameraFramingPose& pose, const EditorCameraFramingTarget&)
            { return pose.pitch > -30.0f; });
        check(higher.unobstructed && higher.candidate == 1 &&
            Near(framing.State().camera.yaw, 30.0f) &&
            Near(framing.State().camera.pitch, -45.0f),
            "a blocked low view raises the camera before changing heading");

        const EditorCameraFramingResult turned = framing.FrameCameraOn(target,
            [](const EditorCameraFramingPose& pose, const EditorCameraFramingTarget&)
            { return std::fabs(std::remainder(pose.yaw - 30.0f, 360.0f)) <= 50.0f; });
        check(turned.unobstructed && turned.candidate == 5 &&
            turned.candidatesTested == 6 &&
            Near(framing.State().camera.yaw, 120.0f) &&
            Near(framing.State().camera.pitch, -25.0f),
            "a heading blocked at every elevation turns to the nearest clear side");

        framing.SetCameraOrientation(30.0f, 10.0f);
        const EditorCameraFramingResult blocked = framing.FrameCameraOn(target,
            [](const EditorCameraFramingPose&, const EditorCameraFramingTarget&)
            { return true; });
        check(!blocked.unobstructed && blocked.candidatesTested == 24 &&
            blocked.candidate == 0 && Near(framing.State().camera.yaw, 30.0f) &&
            Near(framing.State().camera.pitch, -25.0f),
            "fully blocked framing falls back to the preferred view");
    }

    controller.Render();
    check(renderer.renderCount == 1 &&
        renderer.lastFrame == controller.State().frameCount,
        "render boundary receives current state");
    controller.SetPickHandler([](int x, int y) {
        return x == 25 && y == 30 ? std::string("Root/object") : std::string();
    });
    controller.OnResize(640, 480);
    check(controller.OnPrimaryClick(25, 30) == "Root/object" &&
        controller.OnPrimaryClick(1, 1).empty(),
        "primary click reports hit and empty result");
    controller.OnMouseButton(EditorViewportMouseButton::Right, true);
    check(controller.OnPrimaryClick(25, 30).empty(),
        "right-button camera state suppresses picking");
    controller.OnMouseButton(EditorViewportMouseButton::Right, false);
    controller.OnResize(0, 0);
    check(controller.OnPrimaryClick(25, 30).empty(),
        "invalid dimensions suppress picking");
    EditorMoveGizmo gizmo; EditorTransform gt; gt.x=2; gt.z=3;
    check(gizmo.Hit(100,100,130,100)==EditorGizmoAxis::X && gizmo.Hit(100,100,100,70)==EditorGizmoAxis::Z && gizmo.Hit(100,100,50,50)==EditorGizmoAxis::None,"gizmo axis hit testing");
    gizmo.Begin(EditorGizmoAxis::X,100,100,gt); check(gizmo.Update(180,100,false).x==4,"gizmo X drag delta");
    gizmo.Begin(EditorGizmoAxis::Z,100,100,gt); check(gizmo.Update(100,160,true).z==5,"gizmo Z snapped delta"); gizmo.Cancel(); check(!gizmo.Active(),"gizmo cancel");
    return failures;
}

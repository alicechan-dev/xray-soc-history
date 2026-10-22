#include "editor_view/EditorViewportController.h"

#include "editor_view/IEditorViewportRenderer.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr float RotationSettleDegrees = 0.001f;
constexpr float VelocitySettle = 0.0005f;
}

EditorViewportController::EditorViewportController(
    IEditorViewportRenderer* renderer) : renderer_(renderer)
{
}

void EditorViewportController::OnResize(int width, int height)
{
    state_.width = (std::max)(0, width);
    state_.height = (std::max)(0, height);
    if (renderer_)
        renderer_->Resize(state_.width, state_.height);
}

void EditorViewportController::OnFocusChanged(bool focused)
{
    state_.focused = focused;
    if (!focused)
    {
        ClearInput();
        state_.leftButton = state_.rightButton = state_.middleButton = false;
        haveMousePosition_ = false;
    }
}

void EditorViewportController::OnMouseEnter()
{
    state_.mouseInside = true;
}

void EditorViewportController::OnMouseLeave()
{
    state_.mouseInside = false;
    state_.leftButton = false;
    state_.rightButton = false;
    state_.middleButton = false;
    haveMousePosition_ = false;
}

void EditorViewportController::OnMouseMove(int x, int y)
{
    if (haveMousePosition_ && state_.rightButton)
    {
        const float horizontalSign = mouseLookSettings_.invertHorizontal
            ? -1.0f : 1.0f;
        const float verticalSign = mouseLookSettings_.invertVertical
            ? 1.0f : -1.0f;
        targetYaw_ += static_cast<float>(x - state_.mouseX) *
            mouseLookSettings_.sensitivity * horizontalSign;
        targetPitch_ = (std::clamp)(targetPitch_ +
            static_cast<float>(y - state_.mouseY) *
                mouseLookSettings_.sensitivity * verticalSign,
            -89.0f, 89.0f);
        if (targetYaw_ >= 180.0f || targetYaw_ < -180.0f)
            targetYaw_ = std::remainder(targetYaw_, 360.0f);
    }
    state_.mouseX = x;
    state_.mouseY = y;
    haveMousePosition_ = true;
}

void EditorViewportController::OnMouseButton(
    EditorViewportMouseButton button, bool pressed)
{
    switch (button)
    {
    case EditorViewportMouseButton::Left: state_.leftButton = pressed; break;
    case EditorViewportMouseButton::Right:
        state_.rightButton = pressed;
        haveMousePosition_ = false;
        break;
    case EditorViewportMouseButton::Middle: state_.middleButton = pressed; break;
    }
}

void EditorViewportController::OnMouseWheel(int delta)
{
    SetMovementSpeed(state_.camera.movementSpeed+
        static_cast<float>(delta)/240.0f);
}

void EditorViewportController::OnKeyDown(EditorViewportKey key)
{
    if (state_.focused)
        SetKey(key, true);
}

void EditorViewportController::OnKeyUp(EditorViewportKey key)
{
    SetKey(key, false);
}

void EditorViewportController::Tick(double deltaSeconds)
{
    const double delta = (std::max)(0.0, deltaSeconds);
    state_.elapsedSeconds += delta;
    ++state_.frameCount;
    if (!state_.focused)
        return;

    const float seconds=static_cast<float>(delta);
    // Filter one-frame mouse spikes without adding a long camera chase.
    const float rotationBlend=1.0f-std::exp(-55.0f*seconds);
    const float yawDifference=std::remainder(targetYaw_-state_.camera.yaw,360.0f);
    state_.camera.yaw+=yawDifference*rotationBlend;
    if(state_.camera.yaw>=180.0f||state_.camera.yaw<-180.0f)
        state_.camera.yaw=std::remainder(state_.camera.yaw,360.0f);
    state_.camera.pitch+=(targetPitch_-state_.camera.pitch)*rotationBlend;

    constexpr float degreesToRadians = 0.01745329251994329577f;
    const float yaw = state_.camera.yaw * degreesToRadians;
    const float pitch=state_.camera.pitch*degreesToRadians;
    const float forwardX = std::sin(yaw)*std::cos(pitch);
    const float forwardY = std::sin(pitch);
    const float forwardZ = std::cos(yaw)*std::cos(pitch);
    const float rightX = std::cos(yaw);
    const float rightZ = -std::sin(yaw);
    float forwardAmount=(forward_?1.0f:0.0f)-(backward_?1.0f:0.0f);
    float rightAmount=(right_?1.0f:0.0f)-(left_?1.0f:0.0f);
    float verticalAmount=(up_?1.0f:0.0f)-(down_?1.0f:0.0f);
    const float inputLength=std::sqrt(forwardAmount*forwardAmount+
        rightAmount*rightAmount+verticalAmount*verticalAmount);
    if(inputLength>1.0f)
    { forwardAmount/=inputLength;rightAmount/=inputLength;verticalAmount/=inputLength; }
    const float speed=state_.camera.movementSpeed;
    const float desiredX=(forwardX*forwardAmount+rightX*rightAmount)*speed;
    const float desiredY=(forwardY*forwardAmount+verticalAmount)*speed;
    const float desiredZ=(forwardZ*forwardAmount+rightZ*rightAmount)*speed;
    const float movementBlend=1.0f-std::exp(-35.0f*seconds);
    velocityX_+=(desiredX-velocityX_)*movementBlend;
    velocityY_+=(desiredY-velocityY_)*movementBlend;
    velocityZ_+=(desiredZ-velocityZ_)*movementBlend;
    state_.camera.x+=velocityX_*seconds;
    state_.camera.y+=velocityY_*seconds;
    state_.camera.z+=velocityZ_*seconds;
    // Settle exactly so smoothing ends and continuous rendering can stop.
    if(std::fabs(std::remainder(targetYaw_-state_.camera.yaw,360.0f))<RotationSettleDegrees)
        state_.camera.yaw=targetYaw_;
    if(std::fabs(targetPitch_-state_.camera.pitch)<RotationSettleDegrees)
        state_.camera.pitch=targetPitch_;
    if(desiredX==0.0f&&desiredY==0.0f&&desiredZ==0.0f&&
        std::fabs(velocityX_)+std::fabs(velocityY_)+std::fabs(velocityZ_)<VelocitySettle)
        velocityX_=velocityY_=velocityZ_=0.0f;
}

bool EditorViewportController::IsAnimating() const
{
    if(!state_.focused) return false;
    if(forward_||backward_||left_||right_||up_||down_) return true;
    if(velocityX_!=0.0f||velocityY_!=0.0f||velocityZ_!=0.0f) return true;
    return std::remainder(targetYaw_-state_.camera.yaw,360.0f)!=0.0f||
        targetPitch_!=state_.camera.pitch;
}

void EditorViewportController::SetMovementSpeed(float speed)
{
    if(!std::isfinite(speed)) speed=5.0f;
    state_.camera.movementSpeed=(std::clamp)(speed,0.5f,50.0f);
}

void EditorViewportController::SetCameraOrientation(float yaw, float pitch)
{
    if(!std::isfinite(yaw)||!std::isfinite(pitch)) return;
    yaw=std::remainder(yaw,360.0f);
    if(yaw>=180.0f) yaw-=360.0f;
    state_.camera.yaw=targetYaw_=yaw;
    state_.camera.pitch=targetPitch_=(std::clamp)(pitch,-89.0f,89.0f);
}

void EditorViewportController::SetMouseLookSettings(
    EditorMouseLookSettings settings)
{
    if (!std::isfinite(settings.sensitivity))
        settings.sensitivity = 0.25f;
    settings.sensitivity = (std::clamp)(settings.sensitivity, 0.01f, 5.0f);
    mouseLookSettings_ = settings;
}

void EditorViewportController::Render()
{
    if (renderer_)
        renderer_->Render(state_);
}

void EditorViewportController::ToggleGrid()
{
    state_.gridVisible = !state_.gridVisible;
}

void EditorViewportController::ResetCamera()
{
    state_.camera = {};
    targetYaw_=state_.camera.yaw;targetPitch_=state_.camera.pitch;
    velocityX_=velocityY_=velocityZ_=0.0f;
    ClearInput();
}

void EditorViewportController::FrameCameraOn(
    float x, float y, float z, float radius)
{
    EditorCameraFramingTarget target;
    target.x = x;
    target.y = y;
    target.z = z;
    target.radius = radius;
    FrameCameraOn(target);
}

EditorCameraFramingResult EditorViewportController::FrameCameraOn(
    const EditorCameraFramingTarget& target,
    const EditorCameraFramingOcclusion& occluded)
{
    const EditorCameraFramingResult result =
        ChooseEditorCameraFraming(target, state_.camera.yaw, occluded);
    state_.camera.x = result.pose.x;
    state_.camera.y = result.pose.y;
    state_.camera.z = result.pose.z;
    state_.camera.yaw = result.pose.yaw;
    state_.camera.pitch = result.pose.pitch;
    targetYaw_=state_.camera.yaw;targetPitch_=state_.camera.pitch;
    velocityX_=velocityY_=velocityZ_=0.0f;
    ClearInput();
    return result;
}

std::string EditorViewportController::OnPrimaryClick(int x, int y) const
{
    if (!pickHandler_ || state_.width <= 0 || state_.height <= 0 ||
        state_.rightButton)
        return {};
    return pickHandler_(x, y);
}

void EditorViewportController::SetKey(EditorViewportKey key, bool pressed)
{
    switch (key)
    {
    case EditorViewportKey::Forward: forward_ = pressed; break;
    case EditorViewportKey::Backward: backward_ = pressed; break;
    case EditorViewportKey::Left: left_ = pressed; break;
    case EditorViewportKey::Right: right_ = pressed; break;
    case EditorViewportKey::Up: up_ = pressed; break;
    case EditorViewportKey::Down: down_ = pressed; break;
    }
}

void EditorViewportController::ClearInput()
{
    forward_ = backward_ = left_ = right_ = up_ = down_ = false;
    velocityX_=velocityY_=velocityZ_=0.0f;
}

#include "editor_render/EditorSolidShading.h"

#include <algorithm>
#include <cmath>

namespace
{
using Matrix3 = std::array<float, 9>;

Matrix3 Multiply(const Matrix3& a, const Matrix3& b)
{
    Matrix3 result{};
    for (int row=0;row<3;++row) for(int column=0;column<3;++column)
        for(int k=0;k<3;++k)
            result[row*3+column]+=a[row*3+k]*b[k*3+column];
    return result;
}

bool Normalize(EditorGeometryNormal& value)
{
    const double length=std::sqrt(static_cast<double>(value.x)*value.x+
        static_cast<double>(value.y)*value.y+
        static_cast<double>(value.z)*value.z);
    if(!std::isfinite(length)||length<=1.0e-10) return false;
    value.x=static_cast<float>(value.x/length);
    value.y=static_cast<float>(value.y/length);
    value.z=static_cast<float>(value.z/length);
    return true;
}
}

EditorGeometryNormal EditorLightDirectionFromAngles(float azimuthDegrees,
    float elevationDegrees)
{
    constexpr float Radians=3.14159265358979f/180.0f;
    const float azimuth=azimuthDegrees*Radians;
    const float elevation=(std::clamp)(elevationDegrees,-89.0f,89.0f)*Radians;
    // Toward the light source, negated: the direction light travels.
    return {-std::cos(elevation)*std::sin(azimuth),-std::sin(elevation),
        -std::cos(elevation)*std::cos(azimuth)};
}

void EditorLightAnglesFromDirection(const EditorGeometryNormal& direction,
    float& azimuthDegrees, float& elevationDegrees)
{
    constexpr float Degrees=180.0f/3.14159265358979f;
    EditorGeometryNormal toward{-direction.x,-direction.y,-direction.z};
    if(!Normalize(toward)) toward={0,1,0};
    elevationDegrees=std::asin((std::clamp)(toward.y,-1.0f,1.0f))*Degrees;
    azimuthDegrees=std::atan2(toward.x,toward.z)*Degrees;
    if(azimuthDegrees<0.0f) azimuthDegrees+=360.0f;
}

bool ComputeEditorNormalMatrix(const EditorTransform& transform,
    std::array<float, 9>& matrix)
{
    if(!transform.IsFinite()) return false;
    const float cz=std::cos(transform.roll),sz=std::sin(transform.roll);
    const float cx=std::cos(transform.pitch),sx=std::sin(transform.pitch);
    const float cy=std::cos(transform.yaw),sy=std::sin(transform.yaw);
    const Matrix3 scale{transform.sx,0,0,0,transform.sy,0,0,0,transform.sz};
    const Matrix3 rz{cz,sz,0,-sz,cz,0,0,0,1};
    const Matrix3 rx{1,0,0,0,cx,sx,0,-sx,cx};
    const Matrix3 ry{cy,0,-sy,0,1,0,sy,0,cy};
    const Matrix3 world=Multiply(Multiply(Multiply(scale,rz),rx),ry);
    const float determinant=world[0]*(world[4]*world[8]-world[5]*world[7])-
        world[1]*(world[3]*world[8]-world[5]*world[6])+
        world[2]*(world[3]*world[7]-world[4]*world[6]);
    if(!std::isfinite(determinant)||std::fabs(determinant)<=1.0e-8f) return false;
    const float inverseDeterminant=1.0f/determinant;
    const Matrix3 inverse{
        (world[4]*world[8]-world[5]*world[7])*inverseDeterminant,
        (world[2]*world[7]-world[1]*world[8])*inverseDeterminant,
        (world[1]*world[5]-world[2]*world[4])*inverseDeterminant,
        (world[5]*world[6]-world[3]*world[8])*inverseDeterminant,
        (world[0]*world[8]-world[2]*world[6])*inverseDeterminant,
        (world[2]*world[3]-world[0]*world[5])*inverseDeterminant,
        (world[3]*world[7]-world[4]*world[6])*inverseDeterminant,
        (world[1]*world[6]-world[0]*world[7])*inverseDeterminant,
        (world[0]*world[4]-world[1]*world[3])*inverseDeterminant};
    matrix={inverse[0],inverse[3],inverse[6],inverse[1],inverse[4],inverse[7],
        inverse[2],inverse[5],inverse[8]};
    return true;
}

bool TransformEditorNormal(const std::array<float, 9>& matrix,
    const EditorGeometryNormal& source, EditorGeometryNormal& result)
{
    if(!std::isfinite(source.x)||!std::isfinite(source.y)||!std::isfinite(source.z))
        return false;
    result={source.x*matrix[0]+source.y*matrix[3]+source.z*matrix[6],
        source.x*matrix[1]+source.y*matrix[4]+source.z*matrix[7],
        source.x*matrix[2]+source.y*matrix[5]+source.z*matrix[8]};
    return Normalize(result);
}

EditorStudioLightSample EvaluateEditorStudioLight(
    const EditorGeometryNormal& inputNormal,
    const EditorGeometryNormal& inputViewDirection, bool selected,
    float shadowFactor, const EditorStudioLightingSettings& settings)
{
    EditorGeometryNormal normal=inputNormal,view=inputViewDirection;
    EditorGeometryNormal light=settings.keyDirection;
    if(!Normalize(normal)) normal={0,1,0};
    if(!Normalize(view)) view={0,0,1};
    if(!Normalize(light)) light={0,-1,0};
    EditorStudioLightSample result;
    const float shadow=(std::clamp)(shadowFactor,0.0f,1.0f);
    const auto lambert=[&normal](const EditorGeometryNormal& travel)
    { return (std::max)(0.0f,-(normal.x*travel.x+normal.y*travel.y+normal.z*travel.z)); };
    if(settings.rig==EditorLightingRig::LibraryPreview)
    {
        // Fixed-function D3D9: no ambient, lights summed and clamped.
        result.diffuse=(std::min)(1.0f,
            lambert(EditorLibraryKeyDirection)*EditorLibraryKeyIntensity*shadow+
            lambert(EditorLibraryFillDirection)*EditorLibraryFillIntensity);
        const EditorGeometryNormal base=selected?EditorGeometryNormal{0.82f,0.38f,0.12f}:
            EditorGeometryNormal{0.52f,0.56f,0.58f};
        result.red=base.x*result.diffuse;
        result.green=base.y*result.diffuse;
        result.blue=base.z*result.diffuse;
        return result;
    }
    const float ambient=(std::clamp)(settings.ambientStrength,0.0f,1.0f);
    const float hemisphere=(std::clamp)(normal.y*0.5f+0.5f,0.0f,1.0f);
    result.ambient=ambient*(settings.groundAmbientRatio+
        (1.0f-settings.groundAmbientRatio)*hemisphere);
    const float ndl=normal.x*-light.x+normal.y*-light.y+normal.z*-light.z;
    const float wrapped=(ndl+settings.wrappedDiffuse)/(1.0f+settings.wrappedDiffuse);
    result.diffuse=(1.0f-ambient)*(std::clamp)(wrapped,0.0f,1.0f)*shadow;
    if(settings.specularEnabled)
    {
        EditorGeometryNormal halfVector{view.x-light.x,view.y-light.y,view.z-light.z};
        if(Normalize(halfVector))
            result.specular=settings.specularStrength*std::pow((std::max)(0.0f,
                normal.x*halfVector.x+normal.y*halfVector.y+normal.z*halfVector.z),
                (std::max)(1.0f,settings.specularPower));
    }
    const float lightValue=result.ambient+result.diffuse;
    const EditorGeometryNormal base=selected?EditorGeometryNormal{0.82f,0.38f,0.12f}:
        EditorGeometryNormal{0.52f,0.56f,0.58f};
    result.red=(std::clamp)(base.x*lightValue+result.specular,0.0f,1.0f);
    result.green=(std::clamp)(base.y*lightValue+result.specular,0.0f,1.0f);
    result.blue=(std::clamp)(base.z*lightValue+result.specular,0.0f,1.0f);
    return result;
}

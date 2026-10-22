#include "editor_render/EditorStaticMeshPicking.h"

#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_render/EditorSoftwareWireframeRenderer.h"
#include "editor_render/EditorStaticMeshGeometry.h"
#include "editor_view/EditorViewportState.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
constexpr float Pi = 3.14159265358979323846f;

struct Vector3
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

Vector3 Transform(const EditorGeometryPosition& source,
    const EditorTransform& transform)
{
    float x=source.x*transform.sx,y=source.y*transform.sy,
        z=source.z*transform.sz;
    const float cz=std::cos(transform.roll),sz=std::sin(transform.roll);
    const float rzX=x*cz-y*sz,rzY=x*sz+y*cz;x=rzX;y=rzY;
    const float cx=std::cos(transform.pitch),sx=std::sin(transform.pitch);
    const float rxY=y*cx-z*sx,rxZ=y*sx+z*cx;y=rxY;z=rxZ;
    const float cy=std::cos(transform.yaw),sy=std::sin(transform.yaw);
    const float ryX=x*cy+z*sy,ryZ=-x*sy+z*cy;x=ryX;z=ryZ;
    return {x+transform.x,y+transform.y,z+transform.z};
}

Vector3 Subtract(const Vector3& a,const Vector3& b)
{ return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Vector3 Cross(const Vector3& a,const Vector3& b)
{ return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
float Dot(const Vector3& a,const Vector3& b)
{ return a.x*b.x+a.y*b.y+a.z*b.z; }

bool RayBounds(const Vector3& origin,const Vector3& direction,
    const EditorWireframeWorldBounds& bounds,float maximumDistance)
{
    if(!bounds.valid) return false;
    float minimum=0.0f,maximum=maximumDistance;
    const float origins[3]{origin.x,origin.y,origin.z};
    const float directions[3]{direction.x,direction.y,direction.z};
    const float boundsMinimum[3]{bounds.minimum.x,bounds.minimum.y,bounds.minimum.z};
    const float boundsMaximum[3]{bounds.maximum.x,bounds.maximum.y,bounds.maximum.z};
    for(int axis=0;axis<3;++axis)
    {
        if(std::fabs(directions[axis])<1.0e-8f)
        {
            if(origins[axis]<boundsMinimum[axis]||origins[axis]>boundsMaximum[axis])
                return false;
            continue;
        }
        float first=(boundsMinimum[axis]-origins[axis])/directions[axis];
        float second=(boundsMaximum[axis]-origins[axis])/directions[axis];
        if(first>second) std::swap(first,second);
        minimum=(std::max)(minimum,first);
        maximum=(std::min)(maximum,second);
        if(minimum>maximum) return false;
    }
    return maximum>=0.0f;
}

bool RayTriangle(const Vector3& origin,const Vector3& direction,
    const Vector3& a,const Vector3& b,const Vector3& c,float& distance)
{
    const Vector3 ab=Subtract(b,a),ac=Subtract(c,a);
    const Vector3 p=Cross(direction,ac);
    const float determinant=Dot(ab,p);
    if(std::fabs(determinant)<1.0e-8f) return false;
    const float inverse=1.0f/determinant;
    const Vector3 offset=Subtract(origin,a);
    const float u=Dot(offset,p)*inverse;
    if(u<0.0f||u>1.0f) return false;
    const Vector3 q=Cross(offset,ab);
    const float v=Dot(direction,q)*inverse;
    if(v<0.0f||u+v>1.0f) return false;
    distance=Dot(ac,q)*inverse;
    return distance>0.0001f&&std::isfinite(distance);
}
}

EditorStaticMeshPickResult PickEditorStaticMesh(
    const EditorRenderScene& scene,const EditorRenderGeometryCache& cache,
    const EditorViewportState& state,float screenX,float screenY)
{
    EditorStaticMeshPickResult result;
    if(state.width<=0||state.height<=0||!std::isfinite(screenX)||
        !std::isfinite(screenY)) return result;
    const EditorWireframeCamera camera=MakeEditorWireframeCamera(state);
    if(!camera.IsValid()) return result;
    const EditorWireframeCameraBasis basis=ComputeEditorWireframeCameraBasis(camera);
    const float tangent=std::tan(camera.verticalFovDegrees*Pi/360.0f);
    const float aspect=static_cast<float>(state.width)/state.height;
    const float nx=2.0f*screenX/state.width-1.0f;
    const float ny=1.0f-2.0f*screenY/state.height;
    Vector3 direction{basis.forward.x+basis.right.x*nx*tangent*aspect+
            basis.up.x*ny*tangent,
        basis.forward.y+basis.right.y*nx*tangent*aspect+basis.up.y*ny*tangent,
        basis.forward.z+basis.right.z*nx*tangent*aspect+basis.up.z*ny*tangent};
    const float length=std::sqrt(Dot(direction,direction));
    if(!std::isfinite(length)||length<=1.0e-8f) return result;
    direction={direction.x/length,direction.y/length,direction.z/length};
    const Vector3 origin{camera.x,camera.y,camera.z};
    float nearest=camera.farPlane;
    for(const auto& instance:scene.Instances())
    {
        if(!instance.visible||instance.logicalPath.empty()) continue;
        if(!RayBounds(origin,direction,ComputeEditorWireframeWorldBounds(instance),nearest))
            continue;
        const auto* geometry=cache.Find(instance.assetId);
        if(!geometry) continue;
        for(const auto& mesh:geometry->meshes)
        {
            const bool rendered=!mesh.buffer.renderVertices.empty()&&
                !mesh.buffer.renderTriangles.empty();
            const auto& triangles=rendered?mesh.buffer.renderTriangles:
                mesh.buffer.triangles;
            const std::size_t vertexCount=rendered?mesh.buffer.renderVertices.size():
                mesh.buffer.positions.size();
            for(const auto& triangle:triangles)
            {
                if(triangle.a>=vertexCount||triangle.b>=vertexCount||
                    triangle.c>=vertexCount) continue;
                const auto position=[&](std::uint32_t index)->EditorGeometryPosition
                { return rendered?mesh.buffer.renderVertices[index].position:
                    mesh.buffer.positions[index]; };
                const Vector3 a=Transform(position(triangle.a),instance.transform);
                const Vector3 b=Transform(position(triangle.b),instance.transform);
                const Vector3 c=Transform(position(triangle.c),instance.transform);
                float distance=0.0f;
                if(RayTriangle(origin,direction,a,b,c,distance)&&distance<nearest)
                {
                    nearest=distance;result.hit=true;result.distance=distance;
                    result.logicalPath=instance.logicalPath;
                    result.assetId=instance.assetId;
                }
            }
        }
    }
    return result;
}

#include "editor_render/EditorStaticMeshPicking.h"

#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_render/EditorSoftwareWireframeRenderer.h"
#include "editor_render/EditorStaticMeshGeometry.h"
#include "editor_view/EditorViewportState.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <vector>

namespace
{
constexpr float Pi = 3.14159265358979323846f;

struct Vector3
{
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

// Same math as the renderers' instance transform, with the rotation terms
// evaluated once per instance instead of once per vertex.
class InstanceTransform
{
public:
    explicit InstanceTransform(const EditorTransform& transform) :
        transform_(transform),
        cosRoll_(std::cos(transform.roll)),sinRoll_(std::sin(transform.roll)),
        cosPitch_(std::cos(transform.pitch)),sinPitch_(std::sin(transform.pitch)),
        cosYaw_(std::cos(transform.yaw)),sinYaw_(std::sin(transform.yaw)) {}

    Vector3 Apply(const EditorGeometryPosition& source) const
    {
        float x=source.x*transform_.sx,y=source.y*transform_.sy,
            z=source.z*transform_.sz;
        const float rzX=x*cosRoll_-y*sinRoll_,rzY=x*sinRoll_+y*cosRoll_;x=rzX;y=rzY;
        const float rxY=y*cosPitch_-z*sinPitch_,rxZ=y*sinPitch_+z*cosPitch_;y=rxY;z=rxZ;
        const float ryX=x*cosYaw_+z*sinYaw_,ryZ=-x*sinYaw_+z*cosYaw_;x=ryX;z=ryZ;
        return {x+transform_.x,y+transform_.y,z+transform_.z};
    }

private:
    const EditorTransform& transform_;
    float cosRoll_,sinRoll_,cosPitch_,sinPitch_,cosYaw_,sinYaw_;
};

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

EditorStaticMeshPickResult CastEditorStaticMeshRay(
    const EditorRenderScene& scene,const EditorRenderGeometryCache& cache,
    const EditorStaticMeshRay& ray,const std::string& ignoredLogicalPath)
{
    EditorStaticMeshPickResult result;
    const Vector3 origin{ray.originX,ray.originY,ray.originZ};
    Vector3 direction{ray.directionX,ray.directionY,ray.directionZ};
    const float length=std::sqrt(Dot(direction,direction));
    if(!std::isfinite(origin.x)||!std::isfinite(origin.y)||
        !std::isfinite(origin.z)||!std::isfinite(length)||length<=1.0e-8f||
        !std::isfinite(ray.maximumDistance)||ray.maximumDistance<=0.0f)
        return result;
    direction={direction.x/length,direction.y/length,direction.z/length};
    float nearest=ray.maximumDistance;
    for(const auto& instance:scene.Instances())
    {
        if(!instance.visible||instance.logicalPath.empty()||
            instance.logicalPath==ignoredLogicalPath) continue;
        if(!RayBounds(origin,direction,ComputeEditorWireframeWorldBounds(instance),nearest))
            continue;
        const auto* geometry=cache.Find(instance.assetId);
        if(!geometry) continue;
        const InstanceTransform transform(instance.transform);
        // A mirroring scale flips winding but not facing; the renderer culls
        // such instances with the opposite winding (BackMirrored).
        const bool mirrored=instance.transform.sx*instance.transform.sy*instance.transform.sz<0.0f;
        std::vector<char> skipped;
        if(ray.skipSurface)
        {
            skipped.resize(geometry->surfaces.size());
            for(std::size_t surface=0;surface<skipped.size();++surface)
                skipped[surface]=ray.skipSurface(*geometry,static_cast<std::uint32_t>(surface))?1:0;
        }
        for(std::size_t meshIndex=0;meshIndex<geometry->meshes.size();++meshIndex)
        {
            const auto& mesh=geometry->meshes[meshIndex];
            const bool rendered=!mesh.buffer.renderVertices.empty()&&
                !mesh.buffer.renderTriangles.empty();
            const auto& triangles=rendered?mesh.buffer.renderTriangles:
                mesh.buffer.triangles;
            const std::size_t vertexCount=rendered?mesh.buffer.renderVertices.size():
                mesh.buffer.positions.size();
            for(std::size_t triangleIndex=0;triangleIndex<triangles.size();++triangleIndex)
            {
                const auto& triangle=triangles[triangleIndex];
                if(triangle.a>=vertexCount||triangle.b>=vertexCount||
                    triangle.c>=vertexCount) continue;
                const auto position=[&](std::uint32_t index)->EditorGeometryPosition
                { return rendered?mesh.buffer.renderVertices[index].position:
                    mesh.buffer.positions[index]; };
                const Vector3 a=transform.Apply(position(triangle.a));
                const Vector3 b=transform.Apply(position(triangle.b));
                const Vector3 c=transform.Apply(position(triangle.c));
                const std::uint32_t surface=triangleIndex<mesh.faceSurfaces.size()?
                    mesh.faceSurfaces[triangleIndex]:EditorUnassignedSurface;
                if(surface<skipped.size()&&skipped[surface]) continue;
                if(ray.cullBackFaces)
                {
                    // Front faces wind clockwise on screen (D3D default):
                    // their (b-a)x(c-a) points back along the ray.
                    const bool twoSided=surface<geometry->surfaces.size()&&
                        geometry->surfaces[surface].TwoSided();
                    const bool front=
                        (Dot(Cross(Subtract(b,a),Subtract(c,a)),direction)<0.0f)!=mirrored;
                    if(!twoSided&&!front) continue;
                }
                float distance=0.0f;
                if(RayTriangle(origin,direction,a,b,c,distance)&&distance<nearest)
                {
                    nearest=distance;result.hit=true;result.distance=distance;
                    result.logicalPath=instance.logicalPath;
                    result.assetId=instance.assetId;
                    result.meshIndex=meshIndex;result.triangleIndex=triangleIndex;
                    if(ray.anyHit) return result;
                }
            }
        }
    }
    return result;
}

EditorStaticMeshPickResult PickEditorStaticMesh(
    const EditorRenderScene& scene,const EditorRenderGeometryCache& cache,
    const EditorViewportState& state,float screenX,float screenY,bool cullBackFaces,
    EditorStaticMeshSurfaceFilter skipSurface)
{
    if(state.width<=0||state.height<=0||!std::isfinite(screenX)||
        !std::isfinite(screenY)) return {};
    const EditorWireframeCamera camera=MakeEditorWireframeCamera(state);
    if(!camera.IsValid()) return {};
    const EditorWireframeCameraBasis basis=ComputeEditorWireframeCameraBasis(camera);
    const float tangent=std::tan(camera.verticalFovDegrees*Pi/360.0f);
    const float aspect=static_cast<float>(state.width)/state.height;
    const float nx=2.0f*screenX/state.width-1.0f;
    const float ny=1.0f-2.0f*screenY/state.height;
    EditorStaticMeshRay ray;
    ray.originX=camera.x;ray.originY=camera.y;ray.originZ=camera.z;
    ray.directionX=basis.forward.x+basis.right.x*nx*tangent*aspect+
        basis.up.x*ny*tangent;
    ray.directionY=basis.forward.y+basis.right.y*nx*tangent*aspect+
        basis.up.y*ny*tangent;
    ray.directionZ=basis.forward.z+basis.right.z*nx*tangent*aspect+
        basis.up.z*ny*tangent;
    ray.maximumDistance=camera.farPlane;
    ray.cullBackFaces=cullBackFaces;
    ray.skipSurface=std::move(skipSurface);
    return CastEditorStaticMeshRay(scene,cache,ray);
}

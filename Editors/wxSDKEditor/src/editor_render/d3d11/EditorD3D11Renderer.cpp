#include "editor_render/d3d11/EditorD3D11Renderer.h"

#include "editor_assets/EditorGameDataRoot.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorTextureWorkingSet.h"
#include "editor_render/EditorRenderBatch.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_app/EditorStartupTimeline.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_render/EditorRenderOverlay.h"
#include "editor_render/EditorRenderProjection.h"
#include "editor_render/EditorSoftwareWireframeRenderer.h"
#include "editor_render/EditorStaticMeshGeometry.h"
#include "editor_view/EditorViewportState.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace
{
constexpr std::size_t MaximumGpuBytes = 512ull * 1024ull * 1024ull;
constexpr std::size_t MaximumAssetBytes = 128ull * 1024ull * 1024ull;
constexpr std::size_t MaximumUploadsPerFrame = 4;
constexpr double UploadMillisecondsBudget = 4.0;
constexpr std::size_t MaximumTextureBytes = 512ull * 1024ull * 1024ull;
constexpr std::size_t MaximumTextureUploadsPerFrame = 8;
constexpr double TextureUploadMillisecondsBudget = 4.0;
constexpr std::size_t MaximumSortedTransparentInstances = 4096;
// Runs searched backwards when a sorted late-pass instance joins an earlier
// run of its batch; bounds the per-frame cost of building runs.
constexpr std::size_t MaximumTransparentRunLookback = 64;
constexpr std::size_t MaximumDrawCalls = 8192;
constexpr std::size_t MaximumMainInstances = 8192;
constexpr std::size_t MaximumShadowCasterInstances = 4096;
constexpr std::size_t MaximumShadowBatches = 512;
constexpr std::size_t MaximumShadowTriangles = 12000000;
constexpr std::size_t MaximumInstanceCapacity =
    MaximumMainInstances + MaximumShadowCasterInstances;
constexpr std::size_t InitialInstanceCapacity = 256;
constexpr std::size_t FallbackChunkInstances = 256;
constexpr std::size_t MaximumOverlayVertices = 131072;
constexpr UINT ShadowMapSize = 2048;
constexpr float ShadowFocusDistance = 180.0f;
constexpr float ShadowCasterDistance = ShadowFocusDistance * 2.0f;
using Clock = std::chrono::steady_clock;

double Milliseconds(Clock::time_point start, Clock::time_point end)
{ return std::chrono::duration<double, std::milli>(end - start).count(); }

const char* ShaderSource = R"(
cbuffer FrameConstants : register(b0) {
    row_major float4x4 viewProjection;
    row_major float4x4 lightViewProjection;
    float4 lightDirectionKey;
    float4 hemisphereAndWrap;
    float4 specularAndMode;
    float4 cameraAndShadow;
    float4 shadowParameters;
    float4 fillLight;
};
cbuffer PassConstants : register(b1) {
    float4 passColorOverride;
};
// Per material slot.  materialTint.a selects the base color: 0 clay
// (instance color), 1 texture, 2 flat tint (fallback or "$null" base).
// materialParameters: x alpha threshold, y alpha test, z two-sided,
// w fallback checker.  materialStage: x lit (D3DRS_LIGHTING), y color scale
// (MODULATE2X/4X), z clamp addressing, w keep texture alpha (blending).
// materialUvScale: xy base stage, zw detail stage.  materialExtra: x detail
// stage enabled, y material debug id.
cbuffer MaterialConstants : register(b2) {
    float4 materialTint;
    float4 materialParameters;
    float4 materialStage;
    float4 materialUvScale;
    float4 materialExtra;
};
struct VSInput {
    float3 position : POSITION; float3 normal : NORMAL; float2 uv : TEXCOORD0;
    float4 world0 : INSTANCEWORLD0; float4 world1 : INSTANCEWORLD1;
    float4 world2 : INSTANCEWORLD2; float4 world3 : INSTANCEWORLD3;
    float4 normal0 : INSTANCENORMAL0; float4 normal1 : INSTANCENORMAL1;
    float4 normal2 : INSTANCENORMAL2; float4 normal3 : INSTANCENORMAL3;
    float4 instanceColor : INSTANCECOLOR; uint instanceFlags : INSTANCEFLAGS;
};
struct VSOutput { float4 position : SV_POSITION; float3 worldNormal : NORMAL; float3 worldPosition : TEXCOORD0; float4 shadowPosition : TEXCOORD1; float2 uv : TEXCOORD2; nointerpolation float4 instanceColor : COLOR0; nointerpolation float selected : COLOR1; };
struct ShadowOutput { float4 position : SV_POSITION; float2 uv : TEXCOORD0; };
struct OverlayInput { float3 position : POSITION; float4 color : COLOR; };
struct OverlayOutput { float4 position : SV_POSITION; float4 color : COLOR; };
struct ScreenInput { float2 position : POSITION; float2 uv : TEXCOORD; };
struct ScreenOutput { float4 position : SV_POSITION; float2 uv : TEXCOORD; };
VSOutput VSMain(VSInput value) {
    VSOutput output;
    float4x4 instanceWorld=float4x4(value.world0,value.world1,value.world2,value.world3);
    float4x4 instanceNormal=float4x4(value.normal0,value.normal1,value.normal2,value.normal3);
    float4 worldPosition = mul(float4(value.position, 1.0), instanceWorld);
    output.position = mul(worldPosition, viewProjection);
    output.worldNormal = normalize(mul(float4(value.normal, 0.0), instanceNormal).xyz);
    output.worldPosition = worldPosition.xyz;
    output.shadowPosition = mul(worldPosition, lightViewProjection);
    output.uv = value.uv;
    // The wireframe overlay recolors unselected instances only.
    bool overrideColor = passColorOverride.w > 0.5 && (value.instanceFlags & 1u) == 0u;
    output.instanceColor = overrideColor ? float4(passColorOverride.rgb, 1.0) : value.instanceColor;
    output.selected = (value.instanceFlags & 1u) != 0u ? 1.0 : 0.0;
    return output;
}
Texture2D baseTexture : register(t0);
SamplerState baseSampler : register(s0);
Texture2D shadowMap : register(t1);
SamplerComparisonState shadowSampler : register(s1);
Texture2D detailTexture : register(t2);
SamplerState clampSampler : register(s2);
float4 SampleBase(float2 uv) {
    float2 scaled = uv * materialUvScale.xy;
    return materialStage.z > 0.5 ? baseTexture.Sample(clampSampler, scaled) :
        baseTexture.Sample(baseSampler, scaled);
}
// Base color of a material slot.  Alpha test follows build-1935
// D3DCMP_GREATER: a texel survives when alpha * 255 > reference, encoded as
// alpha >= (reference + 0.5) / 255 in materialParameters.x.  `detail`
// receives the CBlender_BmmD detail stage factor (MODULATE2X), 1 otherwise.
float4 MaterialColor(VSOutput value, out float3 detail) {
    float4 albedo = value.instanceColor;
    detail = float3(1.0, 1.0, 1.0);
    if (materialTint.a > 1.5) albedo = float4(materialTint.rgb, 1.0);
    else if (materialTint.a > 0.5) {
        albedo = SampleBase(value.uv);
        if (materialExtra.x > 0.5)
            detail = detailTexture.Sample(baseSampler, value.uv * materialUvScale.zw).rgb * 2.0;
    }
    // The alpha-mask view shows the texels the test would remove.
    if (materialParameters.y > 0.5 && albedo.a < materialParameters.x &&
        (int)(shadowParameters.w + 0.5) != 3)
        discard;
    if (materialTint.a > 0.5) {
        if (materialStage.w < 0.5) albedo.a = 1.0;
        if (materialParameters.w > 0.5) {
            float2 cell = floor(value.uv * 8.0);
            albedo.rgb *= fmod(abs(cell.x + cell.y), 2.0) > 0.5 ? 1.0 : 0.55;
        }
        // Selection stays visible on textured surfaces.
        albedo.rgb = lerp(albedo.rgb, value.instanceColor.rgb, value.selected * 0.35);
    }
    return albedo;
}
float ShadowFactor(float4 position) {
    float3 projected = position.xyz / max(position.w, 0.00001);
    float2 uv = float2(projected.x * 0.5 + 0.5, -projected.y * 0.5 + 0.5);
    if (projected.z <= 0.0 || projected.z >= 1.0 || any(uv < 0.0) || any(uv > 1.0)) return 1.0;
    float result = 0.0;
    [unroll] for (int y=-1;y<=1;++y) [unroll] for (int x=-1;x<=1;++x)
        result += shadowMap.SampleCmpLevelZero(shadowSampler,
            uv + float2(x,y) * shadowParameters.x, projected.z - shadowParameters.y);
    return result / 9.0;
}
float3 DebugHue(float hue) {
    float3 k = abs(frac(hue + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0;
    return saturate(k) * 0.75 + 0.15;
}
// View > Material Debug (shadowParameters.w): 1 material IDs, 2 UV checker,
// 3 alpha mask, 4 mip level, 5 missing textures, 6 unsupported blenders,
// 7 unlit texture.  materialExtra.z holds the slot's display: 0 drawn as
// specified, 1 missing texture, 2 unsupported texture, 3 unsupported
// blender, 4 no UVs, 5 unassigned faces, 6 clay or loading.
float4 MaterialDebug(int mode, VSOutput value, float4 albedo) {
    bool textured = materialTint.a > 0.5 && materialTint.a < 1.5;
    float display = materialExtra.z;
    float gray = dot(albedo.rgb, float3(0.3, 0.59, 0.11)) * 0.45 + 0.1;
    if (mode == 1) return float4(DebugHue(materialExtra.y), 1.0);
    if (mode == 2) {
        float2 cell = floor(value.uv * 8.0);
        float check = fmod(abs(cell.x + cell.y), 2.0) > 0.5 ? 1.0 : 0.35;
        return float4(float3(frac(value.uv), 0.5) * check, 1.0);
    }
    if (mode == 3) return float4((textured ? SampleBase(value.uv).a : 1.0).xxx, 1.0);
    if (mode == 4) {
        if (!textured) return float4(0.2, 0.2, 0.2, 1.0);
        uint width, height, levels;
        baseTexture.GetDimensions(0, width, height, levels);
        float2 texel = value.uv * materialUvScale.xy * float2(width, height);
        float rho = max(length(ddx(texel)), length(ddy(texel)));
        float level = max(0.0, log2(max(rho, 0.000001)));
        // Past the last stored level the texture is too small for the view.
        if (level > (float)levels - 0.5) return float4(1.0, 1.0, 1.0, 1.0);
        return float4(DebugHue(level / 9.0), 1.0);
    }
    if (mode == 5) {
        if (display > 0.5 && display < 1.5) return float4(0.9, 0.2, 0.8, 1.0);
        if (display > 1.5 && display < 2.5) return float4(1.0, 0.55, 0.1, 1.0);
        return float4(gray.xxx, 1.0);
    }
    if (mode == 6) {
        if (display > 2.5 && display < 3.5) return float4(0.15, 0.8, 0.9, 1.0);
        return float4(gray.xxx, 1.0);
    }
    return float4(albedo.rgb, 1.0);
}
float4 PSMain(VSOutput value) : SV_TARGET {
    float3 smoothNormal = normalize(value.worldNormal);
    float3 flatNormal = normalize(cross(ddx(value.worldPosition), ddy(value.worldPosition)));
    float3 viewDirection = normalize(cameraAndShadow.xyz - value.worldPosition);
    // Two-sided surfaces light the side facing the camera; the screen-space
    // geometric normal decides the side, so winding and mirroring do not.
    if (materialParameters.z > 0.5 &&
        dot(smoothNormal, flatNormal) * dot(flatNormal, viewDirection) < 0.0)
        smoothNormal = -smoothNormal;
    if (dot(flatNormal, smoothNormal) < 0.0) flatNormal = -flatNormal;
    float3 detail;
    float4 albedo = MaterialColor(value, detail);
    int materialDebug = (int)(shadowParameters.w + 0.5);
    if (materialDebug > 0) return MaterialDebug(materialDebug, value, albedo);
    int mode = (int)(specularAndMode.z + 0.5);
    int debugMode = (int)(specularAndMode.w + 0.5);
    float3 normal = mode == 1 || debugMode == 2 ? flatNormal : smoothNormal;
    if (debugMode == 1 || debugMode == 2 || debugMode == 3)
        return float4(normal * 0.5 + 0.5, 1.0);
    // Unlit view or D3DRS_LIGHTING off: the texel times white diffuse; the
    // stage scale and detail stage apply as in the fixed-function stages.
    if (mode == 0 || materialStage.x < 0.5)
        return float4(saturate(saturate(albedo.rgb * materialStage.y) * detail), albedo.a);
    // Same model as EvaluateEditorStudioLight.  Textures and the target are
    // UNORM: texels are used exactly as stored, as the build-1935
    // fixed-function pipeline did (no sRGB reads or writes).
    float hemisphere = lerp(hemisphereAndWrap.y, hemisphereAndWrap.x,
        saturate(normal.y * 0.5 + 0.5));
    float ndl = dot(normal, -lightDirectionKey.xyz);
    float shadow = cameraAndShadow.w > 0.5 ? ShadowFactor(value.shadowPosition) : 1.0;
    float diffuse;
    if (shadowParameters.z > 0.5)
        // Build-1935 library preview lights: summed and clamped, no ambient.
        diffuse = saturate(max(ndl, 0.0) * lightDirectionKey.w * shadow +
            max(dot(normal, -fillLight.xyz), 0.0) * fillLight.w);
    else
        diffuse = saturate((ndl + hemisphereAndWrap.z) /
            (1.0 + hemisphereAndWrap.z)) * lightDirectionKey.w * shadow;
    float specular = 0.0;
    if (specularAndMode.y > 0.5) {
        float3 halfVector = normalize(viewDirection - lightDirectionKey.xyz);
        specular = hemisphereAndWrap.w * pow(saturate(dot(normal, halfVector)),
            max(1.0, specularAndMode.x)) * shadow;
    }
    float light = saturate(hemisphere + diffuse);
    if (debugMode == 4) return float4(saturate(light + specular).xxx, 1.0);
    if (debugMode == 5) return float4(hemisphere.xxx, 1.0);
    if (debugMode == 6) return float4(shadow.xxx, 1.0);
    float3 color = saturate(saturate(albedo.rgb * light * materialStage.y) * detail);
    return float4(saturate(color + specular), albedo.a);
}
float4 FlatPS(VSOutput value) : SV_TARGET { return value.instanceColor; }
ShadowOutput ShadowVS(VSInput value) {
    ShadowOutput output;
    float4x4 instanceWorld=float4x4(value.world0,value.world1,value.world2,value.world3);
    output.position = mul(mul(float4(value.position, 1.0), instanceWorld), lightViewProjection);
    output.uv = value.uv;
    return output;
}
// Alpha-tested casters keep their cutouts in the shadow map.
void ShadowCutoutPS(ShadowOutput value) {
    if (SampleBase(value.uv).a < materialParameters.x) discard;
}
OverlayOutput OverlayVS(OverlayInput value) {
    OverlayOutput output;
    output.position = mul(float4(value.position, 1.0), viewProjection);
    output.color = value.color;
    return output;
}
float4 OverlayPS(OverlayOutput value) : SV_TARGET { return value.color; }
ScreenOutput ScreenVS(ScreenInput value) {
    ScreenOutput output; output.position=float4(value.position,0.0,1.0);
    output.uv=value.uv; return output;
}
Texture2D labelTexture : register(t0);
SamplerState labelSampler : register(s0);
float4 ScreenPS(ScreenOutput value) : SV_TARGET {
    return labelTexture.Sample(labelSampler,value.uv);
}
)";

struct FrameConstants
{
    XMFLOAT4X4 viewProjection;
    XMFLOAT4X4 lightViewProjection;
    XMFLOAT4 lightDirectionKey;
    XMFLOAT4 hemisphereAndWrap;
    XMFLOAT4 specularAndMode;
    XMFLOAT4 cameraAndShadow;
    XMFLOAT4 shadowParameters;
    XMFLOAT4 fillLight;
};
struct PassConstants { XMFLOAT4 colorOverride; };
struct MaterialConstants
{
    XMFLOAT4 tint;
    XMFLOAT4 parameters;
    XMFLOAT4 stage;
    XMFLOAT4 uvScale;
    XMFLOAT4 extra;
};
static_assert(sizeof(MaterialConstants) == 80, "material constant buffer layout");
struct MeshVertex { EditorGeometryPosition position; EditorGeometryNormal normal; EditorGeometryUv uv; };
static_assert(sizeof(MeshVertex) == 32, "TEXCOORD0 sits at byte 24 of a 32-byte vertex");
using InstanceGpuData = EditorRenderInstanceData;
static_assert(sizeof(InstanceGpuData) == 160, "per-instance stride");
struct OverlayVertex { XMFLOAT3 position; XMFLOAT4 color; };
struct ScreenVertex { XMFLOAT2 position; XMFLOAT2 uv; };

XMFLOAT4 OverlayColor(EditorRenderOverlayStyle style)
{
    switch(style)
    {
    case EditorRenderOverlayStyle::Runtime: return {0.25f,0.9f,0.55f,1.0f};
    case EditorRenderOverlayStyle::Glow: return {0.3f,0.85f,0.9f,1.0f};
    case EditorRenderOverlayStyle::Light: return {1.0f,0.82f,0.25f,1.0f};
    case EditorRenderOverlayStyle::Unsupported: return {0.72f,0.72f,0.75f,1.0f};
    case EditorRenderOverlayStyle::Selected: return {1.0f,0.42f,0.08f,1.0f};
    case EditorRenderOverlayStyle::GizmoX: return {0.95f,0.2f,0.2f,1.0f};
    case EditorRenderOverlayStyle::GizmoZ: return {0.2f,0.45f,1.0f,1.0f};
    case EditorRenderOverlayStyle::Grid: return {0.18f,0.2f,0.22f,1.0f};
    default: return {0.35f,0.78f,0.85f,1.0f};
    }
}

bool Compile(const char* entry, const char* target, ComPtr<ID3DBlob>& bytecode,
    std::string& reason)
{
    ComPtr<ID3DBlob> errors;
    const HRESULT result = D3DCompile(ShaderSource, std::strlen(ShaderSource),
        "wxSDKEditor-flat.hlsl", nullptr, nullptr, entry, target,
        D3DCOMPILE_ENABLE_STRICTNESS, 0, &bytecode, &errors);
    if (SUCCEEDED(result)) return true;
    reason = errors ? static_cast<const char*>(errors->GetBufferPointer()) :
        "D3DCompile failed.";
    return false;
}

struct FrameSignature
{
    std::size_t recordGeneration = 0;
    std::size_t deviceGeneration = 0;
    int width = 0;
    int height = 0;
    bool filledMeshes = false;
    bool texturedPreview = false;
    bool shadedMeshes = false;
    bool shadows = false;
    bool wireframeOverlay = false;
    bool backfaceCulling = false;
    bool isolateSelected = false;
    bool smallObjectCulling = false;
    bool keyLightFollowsCamera = false;
    int shadingMode = 0;
    int debugMode = 0;
    int submissionMode = 0;
    int materialDebug = 0;
    int textureFilter = 0;
    bool mipmaps = true;
    float smallObjectPixels = 0.0f;
    float shadowCasterDistance = 0.0f;
    float shadowSmallObjectWorldSize = 0.0f;
    std::size_t maximumShadowCasterInstances = 0;
    bool operator==(const FrameSignature& other) const
    {
        return recordGeneration == other.recordGeneration &&
            deviceGeneration == other.deviceGeneration &&
            width == other.width && height == other.height &&
            filledMeshes == other.filledMeshes &&
            texturedPreview == other.texturedPreview &&
            shadedMeshes == other.shadedMeshes && shadows == other.shadows &&
            wireframeOverlay == other.wireframeOverlay &&
            backfaceCulling == other.backfaceCulling &&
            isolateSelected == other.isolateSelected &&
            smallObjectCulling == other.smallObjectCulling &&
            keyLightFollowsCamera == other.keyLightFollowsCamera &&
            shadingMode == other.shadingMode && debugMode == other.debugMode &&
            submissionMode == other.submissionMode &&
            materialDebug == other.materialDebug &&
            textureFilter == other.textureFilter && mipmaps == other.mipmaps &&
            smallObjectPixels == other.smallObjectPixels &&
            shadowCasterDistance == other.shadowCasterDistance &&
            shadowSmallObjectWorldSize == other.shadowSmallObjectWorldSize &&
            maximumShadowCasterInstances == other.maximumShadowCasterInstances;
    }
};

// Persistent top-down 32-bit GDI target for label text, recreated only when
// the viewport size changes.  A new surface has undefined contents.
class LabelSurface
{
public:
    LabelSurface() = default;
    LabelSurface(const LabelSurface&) = delete;
    LabelSurface& operator=(const LabelSurface&) = delete;
    ~LabelSurface() { Release(); }

    bool Ensure(int width, int height, bool& created)
    {
        created = false;
        if (bitmap_ && width == width_ && height == height_) return true;
        Release();
        dc_ = CreateCompatibleDC(nullptr);
        if (!dc_) return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap_ || !bits) { Release(); return false; }
        pixels_ = static_cast<std::uint32_t*>(bits);
        width_ = width; height_ = height;
        oldBitmap_ = SelectObject(dc_, bitmap_);
        oldFont_ = SelectObject(dc_, GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(dc_, TRANSPARENT);
        TEXTMETRICA metrics{};
        GetTextMetricsA(dc_, &metrics);
        // Ink can pass the text extent by a glyph's negative A or C width
        // and ClearType filtering adds about one pixel; the padding keeps
        // every drawn pixel inside its label's region.  Without ABC widths
        // for all characters (raster fonts, double-byte code pages) one
        // widest glyph bounds the overhang.
        LONG overhang = metrics.tmMaxCharWidth;
        CPINFO codePage{};
        std::array<ABC, 256> widths{};
        if (GetCPInfo(CP_ACP, &codePage) && codePage.MaxCharSize == 1 &&
            GetCharABCWidthsA(dc_, 0, 255, widths.data()))
        {
            overhang = metrics.tmOverhang;
            for (const ABC& glyph : widths)
                overhang = (std::max)({overhang, static_cast<LONG>(-glyph.abcA),
                    static_cast<LONG>(-glyph.abcC)});
        }
        padX_ = overhang + 2;
        padY_ = (std::max)(2L, metrics.tmHeight / 4);
        created = true;
        return true;
    }

    void Release()
    {
        if (dc_ && oldFont_) SelectObject(dc_, oldFont_);
        if (dc_ && oldBitmap_) SelectObject(dc_, oldBitmap_);
        if (bitmap_) DeleteObject(bitmap_);
        if (dc_) DeleteDC(dc_);
        dc_ = nullptr; bitmap_ = nullptr; oldBitmap_ = oldFont_ = nullptr;
        pixels_ = nullptr; width_ = height_ = 0;
    }

    HDC Dc() const { return dc_; }
    std::uint32_t* Pixels() const { return pixels_; }
    LONG PadX() const { return padX_; }
    LONG PadY() const { return padY_; }

private:
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ oldBitmap_ = nullptr, oldFont_ = nullptr;
    std::uint32_t* pixels_ = nullptr;
    int width_ = 0, height_ = 0;
    LONG padX_ = 0, padY_ = 0;
};

constexpr std::size_t MaximumLabelRegions = 64;

// Merges overlapping label rectangles until none overlap, so each pixel is
// cleared, converted and uploaded once.  Beyond MaximumLabelRegions the
// rectangles collapse to their bounds to keep merging cheap.
void MergeLabelRegions(std::vector<RECT>& regions)
{
    if (regions.size() > MaximumLabelRegions)
    {
        RECT bounds = regions.front();
        for (const RECT& region : regions) UnionRect(&bounds, &bounds, &region);
        regions.assign(1, bounds);
        return;
    }
    for (bool merged = true; merged;)
    {
        merged = false;
        for (std::size_t i = 0; i < regions.size(); ++i)
            for (std::size_t j = i + 1; j < regions.size();)
            {
                RECT overlap{};
                if (!IntersectRect(&overlap, &regions[i], &regions[j])) { ++j; continue; }
                UnionRect(&regions[i], &regions[i], &regions[j]);
                regions.erase(regions.begin() + static_cast<std::ptrdiff_t>(j));
                merged = true;
            }
    }
}
}

class EditorD3D11Renderer::Impl
{
public:
    // How a material slot is drawn this frame.  Settled states stay until
    // the texture cache or the working set changes (materialEpoch).
    enum class SlotDisplay : std::uint8_t
    {
        Unresolved, Clay, Textured, WhiteBase, Pending, MissingTexture, UnsupportedTexture,
        UnsupportedBlender, NoUv, Unassigned
    };

    struct GpuTexture
    {
        ComPtr<ID3D11ShaderResourceView> view;
        std::size_t bytes = 0;
        std::uint64_t lastUsedFrame = 0;
        std::size_t mipLevels = 0;
        bool failed = false;  // device refused the texture; drawn as unsupported
    };

    // Index range drawn with one material: faces of one surface, split by
    // whether their mesh has usable UVs.
    struct MaterialSlot
    {
        EditorHistoricalMaterial material;
        bool assigned = false;
        bool uvs = false;
        int category = 0;  // 0 opaque, 1 alpha test, 2 blend
        UINT startIndex = 0;
        UINT indexCount = 0;
        ComPtr<ID3D11Buffer> constants;
        SlotDisplay display = SlotDisplay::Unresolved;
        std::size_t epoch = 0;
        GpuTexture* texture = nullptr;  // element of `textures`, valid for `epoch`
        GpuTexture* detail = nullptr;   // BmmD detail map, same lifetime
        bool detailSettled = true;
        bool detailMissing = false;
        float debugId = 0.0f;           // stable per material, Material IDs view
    };

    struct Geometry
    {
        ComPtr<ID3D11Buffer> vertices;
        ComPtr<ID3D11Buffer> indices;
        UINT indexCount = 0;
        // Slots ordered opaque, alpha test, blend; the opaque prefix
        // [0, opaqueIndexCount) is one shadow-caster draw.
        std::vector<MaterialSlot> slots;
        UINT opaqueIndexCount = 0;
        UINT casterIndexCount = 0;  // opaque plus alpha-test indices
        bool homOccluder = false;   // eoHOM: editor\wire slots and black edges
        bool gameInvisible = false; // some slot is EditorHistoricalMaterial::gameInvisible
        std::size_t bytes = 0;
        EditorGeometryNormal normalMinimum{};
        EditorGeometryNormal normalMaximum{};
        EditorGeometryNormal normalAverage{};
        std::size_t normalCount = 0;
        std::size_t distinctNormalDirections = 0;
        std::size_t zeroLengthNormals = 0;
        bool normalStatisticsReady = false;
    };

    struct GpuTimer
    {
        ComPtr<ID3D11Query> disjoint, begin, shadow, main, end;
        bool pending = false;
    };

    bool Initialize(void* window, int width, int height, std::string* reason,
        bool forceWarp)
    {
        Shutdown();
        if (!window) return Fail("Viewport HWND is unavailable.", reason);
        hwnd = static_cast<HWND>(window);
        DXGI_SWAP_CHAIN_DESC descriptor{};
        descriptor.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        descriptor.SampleDesc.Count = 1;
        descriptor.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        descriptor.BufferCount = 2;
        descriptor.OutputWindow = hwnd;
        descriptor.Windowed = TRUE;
        descriptor.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL level{};
        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#if defined(_DEBUG)
        flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
        const auto deviceStarted = Clock::now();
        HRESULT result = E_FAIL;
        if (!forceWarp)
        {
            result = D3D11CreateDeviceAndSwapChain(nullptr,
                D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                &descriptor, &swapChain, &device, &level, &context);
#if defined(_DEBUG)
            if (FAILED(result))
            {
                flags &= ~D3D11_CREATE_DEVICE_DEBUG;
                result = D3D11CreateDeviceAndSwapChain(nullptr,
                    D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                    static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                    &descriptor, &swapChain, &device, &level, &context);
            }
#endif
        }
        if (FAILED(result))
        {
            usingWarp = true;
            result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP,
                nullptr, flags, levels, static_cast<UINT>(std::size(levels)),
                D3D11_SDK_VERSION, &descriptor, &swapChain, &device, &level,
                &context);
        }
        if (FAILED(result)) return Fail("D3D11 device creation failed.", reason);
        GetEditorStartupTimeline().RecordOnce(EditorStartupPhase::D3D11DeviceCreation,
            Milliseconds(deviceStarted, Clock::now()));
        return FinishInitialization(width, height, reason);
    }

    bool InitializeOffscreen(int width, int height, bool forceWarp,
        std::string* reason)
    {
        Shutdown();
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL level{};
        const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT result = E_FAIL;
        if (!forceWarp)
            result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                flags, levels, static_cast<UINT>(std::size(levels)),
                D3D11_SDK_VERSION, &device, &level, &context);
        if (FAILED(result))
        {
            usingWarp = true;
            result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                flags, levels, static_cast<UINT>(std::size(levels)),
                D3D11_SDK_VERSION, &device, &level, &context);
        }
        if (FAILED(result))
            return Fail("D3D11 offscreen device creation failed.", reason);
        offscreen = true;
        return FinishInitialization(width, height, reason);
    }

    bool FinishInitialization(int width, int height, std::string* reason)
    {
        if (!CreatePipeline(reason) || !Resize(width, height, reason))
        { Shutdown(); return false; }
        ++deviceGeneration;
        diagnostics = {};
        diagnostics.initialized = true;
        diagnostics.usingWarp = usingWarp;
        diagnostics.offscreen = offscreen;
        status = std::string(usingWarp ? "D3D11 WARP" : "D3D11 hardware") +
            (offscreen ? " offscreen" : "");
        diagnostics.status = status;
        return true;
    }

    bool CreatePipeline(std::string* reason)
    {
        const auto shaderStarted = Clock::now();
        std::string compileReason;
        ComPtr<ID3DBlob> vs, ps, flatPs, shadowVs, shadowCutoutPs, overlayVs, overlayPs,
            screenVs, screenPs;
        if (!Compile("VSMain", "vs_4_0", vs, compileReason) ||
            !Compile("PSMain", "ps_4_0", ps, compileReason) ||
            !Compile("FlatPS", "ps_4_0", flatPs, compileReason) ||
            !Compile("ShadowVS", "vs_4_0", shadowVs, compileReason) ||
            !Compile("ShadowCutoutPS", "ps_4_0", shadowCutoutPs, compileReason) ||
            !Compile("OverlayVS", "vs_4_0", overlayVs, compileReason) ||
            !Compile("OverlayPS", "ps_4_0", overlayPs, compileReason) ||
            !Compile("ScreenVS", "vs_4_0", screenVs, compileReason) ||
            !Compile("ScreenPS", "ps_4_0", screenPs, compileReason))
            return Fail(compileReason, reason);
        if (FAILED(device->CreateVertexShader(vs->GetBufferPointer(),
                vs->GetBufferSize(), nullptr, &vertexShader)) ||
            FAILED(device->CreatePixelShader(ps->GetBufferPointer(),
                ps->GetBufferSize(), nullptr, &pixelShader)))
            return Fail("D3D11 shader creation failed.", reason);
        if (FAILED(device->CreatePixelShader(flatPs->GetBufferPointer(),
                flatPs->GetBufferSize(), nullptr, &flatPixelShader)) ||
            FAILED(device->CreateVertexShader(shadowVs->GetBufferPointer(),
                shadowVs->GetBufferSize(), nullptr, &shadowVertexShader)) ||
            FAILED(device->CreatePixelShader(shadowCutoutPs->GetBufferPointer(),
                shadowCutoutPs->GetBufferSize(), nullptr, &shadowCutoutPixelShader)))
            return Fail("D3D11 lighting/shadow shader creation failed.", reason);
        if (FAILED(device->CreateVertexShader(overlayVs->GetBufferPointer(),
                overlayVs->GetBufferSize(), nullptr, &overlayVertexShader)) ||
            FAILED(device->CreatePixelShader(overlayPs->GetBufferPointer(),
                overlayPs->GetBufferSize(), nullptr, &overlayPixelShader)))
            return Fail("D3D11 overlay shader creation failed.", reason);
        if (FAILED(device->CreateVertexShader(screenVs->GetBufferPointer(),
                screenVs->GetBufferSize(),nullptr,&screenVertexShader)) ||
            FAILED(device->CreatePixelShader(screenPs->GetBufferPointer(),
                screenPs->GetBufferSize(),nullptr,&screenPixelShader)))
            return Fail("D3D11 label shader creation failed.",reason);
        GetEditorStartupTimeline().RecordOnce(
            EditorStartupPhase::ShaderCreationCompilation,
            Milliseconds(shaderStarted, Clock::now()));
        // Slot 0: shared mesh geometry (position, normal, TEXCOORD0).  Slot 1:
        // one InstanceGpuData per instance (world rows, normal-matrix rows,
        // semantic color, flags).
        const D3D11_INPUT_ELEMENT_DESC input[] = {{"POSITION", 0,
            DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
            D3D11_INPUT_PER_VERTEX_DATA, 0}, {"NORMAL", 0,
            DXGI_FORMAT_R32G32B32_FLOAT, 0, 12,
            D3D11_INPUT_PER_VERTEX_DATA, 0}, {"TEXCOORD", 0,
            DXGI_FORMAT_R32G32_FLOAT, 0, 24,
            D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"INSTANCEWORLD",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,0,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCEWORLD",1,DXGI_FORMAT_R32G32B32A32_FLOAT,1,16,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCEWORLD",2,DXGI_FORMAT_R32G32B32A32_FLOAT,1,32,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCEWORLD",3,DXGI_FORMAT_R32G32B32A32_FLOAT,1,48,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCENORMAL",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,64,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCENORMAL",1,DXGI_FORMAT_R32G32B32A32_FLOAT,1,80,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCENORMAL",2,DXGI_FORMAT_R32G32B32A32_FLOAT,1,96,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCENORMAL",3,DXGI_FORMAT_R32G32B32A32_FLOAT,1,112,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCECOLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,128,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCEFLAGS",0,DXGI_FORMAT_R32_UINT,1,144,D3D11_INPUT_PER_INSTANCE_DATA,1}};
        if (FAILED(device->CreateInputLayout(input, static_cast<UINT>(std::size(input)),
                vs->GetBufferPointer(), vs->GetBufferSize(), &inputLayout)))
            return Fail("D3D11 input-layout creation failed.", reason);
        if (FAILED(device->CreateInputLayout(input, static_cast<UINT>(std::size(input)),
                shadowVs->GetBufferPointer(), shadowVs->GetBufferSize(),
                &shadowInputLayout)))
            return Fail("D3D11 shadow input-layout creation failed.", reason);
        const D3D11_INPUT_ELEMENT_DESC overlayInput[] = {
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,
                D3D11_INPUT_PER_VERTEX_DATA,0},
            {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,
                D3D11_INPUT_PER_VERTEX_DATA,0}};
        if (FAILED(device->CreateInputLayout(overlayInput,2,
                overlayVs->GetBufferPointer(),overlayVs->GetBufferSize(),
                &overlayInputLayout)))
            return Fail("D3D11 overlay input-layout creation failed.",reason);
        const D3D11_INPUT_ELEMENT_DESC screenInput[]={{"POSITION",0,
            DXGI_FORMAT_R32G32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,8,
                D3D11_INPUT_PER_VERTEX_DATA,0}};
        if(FAILED(device->CreateInputLayout(screenInput,2,
                screenVs->GetBufferPointer(),screenVs->GetBufferSize(),
                &screenInputLayout)))
            return Fail("D3D11 label input-layout creation failed.",reason);
        D3D11_BUFFER_DESC buffer{};
        buffer.ByteWidth = sizeof(FrameConstants);
        buffer.Usage = D3D11_USAGE_DYNAMIC;
        buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        buffer.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(device->CreateBuffer(&buffer, nullptr, &frameConstants)))
            return Fail("D3D11 frame constant-buffer creation failed.", reason);
        // The fixed-size chunk buffer guarantees instanced drawing still works
        // (in several maps) when the bulk instance buffer cannot grow or map.
        buffer.ByteWidth=static_cast<UINT>(FallbackChunkInstances*sizeof(InstanceGpuData));
        buffer.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        if(FAILED(device->CreateBuffer(&buffer,nullptr,&chunkInstanceBuffer)))
            return Fail("D3D11 fallback instance-buffer creation failed.",reason);
        buffer.ByteWidth=static_cast<UINT>(MaximumOverlayVertices*sizeof(OverlayVertex));
        if(FAILED(device->CreateBuffer(&buffer,nullptr,&overlayVertices)))
            return Fail("D3D11 overlay vertex-buffer creation failed.",reason);
        const ScreenVertex quad[]={{{-1,1},{0,0}},{{1,1},{1,0}},{{-1,-1},{0,1}},
            {{-1,-1},{0,1}},{{1,1},{1,0}},{{1,-1},{1,1}}};
        buffer.Usage=D3D11_USAGE_IMMUTABLE;
        buffer.CPUAccessFlags=0;
        buffer.ByteWidth=sizeof(quad);
        D3D11_SUBRESOURCE_DATA quadData{quad,0,0};
        if(FAILED(device->CreateBuffer(&buffer,&quadData,&screenVertices)))
            return Fail("D3D11 label quad creation failed.",reason);
        const PassConstants solidPass{{0.0f,0.0f,0.0f,0.0f}};
        const PassConstants wirePass{{0.18f,0.75f,0.82f,1.0f}};
        buffer.ByteWidth=sizeof(PassConstants);
        buffer.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA passData{&solidPass,0,0};
        if(FAILED(device->CreateBuffer(&buffer,&passData,&solidPassConstants)))
            return Fail("D3D11 pass constant-buffer creation failed.",reason);
        passData.pSysMem=&wirePass;
        if(FAILED(device->CreateBuffer(&buffer,&passData,&wirePassConstants)))
            return Fail("D3D11 wireframe pass constant-buffer creation failed.",reason);
        // HOM edges: CEditableObject::RenderEdge(parent,0,0x00000000).
        const PassConstants homEdgePass{{0.0f,0.0f,0.0f,1.0f}};
        passData.pSysMem=&homEdgePass;
        if(FAILED(device->CreateBuffer(&buffer,&passData,&homEdgePassConstants)))
            return Fail("D3D11 HOM edge pass constant-buffer creation failed.",reason);
        // Shared clay material: instance color, opaque, no checker.
        const MaterialConstants clay=ClayConstants();
        buffer.ByteWidth=sizeof(MaterialConstants);
        passData.pSysMem=&clay;
        if(FAILED(device->CreateBuffer(&buffer,&passData,&clayMaterialConstants)))
            return Fail("D3D11 material constant-buffer creation failed.",reason);
        D3D11_DEPTH_STENCIL_DESC depth{};
        depth.DepthEnable = TRUE; depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        depth.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        if (FAILED(device->CreateDepthStencilState(&depth, &depthState)))
            return Fail("D3D11 depth-state creation failed.", reason);
        depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
        if(FAILED(device->CreateDepthStencilState(&depth,&depthReadState)))
            return Fail("D3D11 overlay depth-state creation failed.",reason);
        depth.DepthEnable=FALSE;
        if(FAILED(device->CreateDepthStencilState(&depth,&depthOffState)))
            return Fail("D3D11 overlay no-depth state creation failed.",reason);
        // Z-test off with Z-write on (S_SET "zfill"): always pass, write.
        depth.DepthEnable=TRUE;
        depth.DepthFunc=D3D11_COMPARISON_ALWAYS;
        depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        if(FAILED(device->CreateDepthStencilState(&depth,&depthWriteOnlyState)))
            return Fail("D3D11 write-only depth state creation failed.",reason);
        D3D11_BLEND_DESC blend{};
        blend.RenderTarget[0].BlendEnable=TRUE;
        blend.RenderTarget[0].SrcBlend=D3D11_BLEND_SRC_ALPHA;
        blend.RenderTarget[0].DestBlend=D3D11_BLEND_INV_SRC_ALPHA;
        blend.RenderTarget[0].BlendOp=D3D11_BLEND_OP_ADD;
        blend.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ONE;
        blend.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
        blend.RenderTarget[0].BlendOpAlpha=D3D11_BLEND_OP_ADD;
        blend.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        if(FAILED(device->CreateBlendState(&blend,&alphaBlend)))
            return Fail("D3D11 label blend-state creation failed.",reason);
        // Editor-path blend pairs (CBlender_Screen_SET and friends).
        const auto blendPair=[&](D3D11_BLEND source,D3D11_BLEND destination,
            ComPtr<ID3D11BlendState>& state)
        {
            D3D11_BLEND_DESC descriptor=blend;
            descriptor.RenderTarget[0].SrcBlend=source;
            descriptor.RenderTarget[0].DestBlend=destination;
            descriptor.RenderTarget[0].SrcBlendAlpha=D3D11_BLEND_ZERO;
            descriptor.RenderTarget[0].DestBlendAlpha=D3D11_BLEND_ONE;
            return SUCCEEDED(device->CreateBlendState(&descriptor,&state));
        };
        if(!blendPair(D3D11_BLEND_ONE,D3D11_BLEND_ONE,additiveBlend)||
            !blendPair(D3D11_BLEND_SRC_ALPHA,D3D11_BLEND_ONE,alphaAdditiveBlend)||
            !blendPair(D3D11_BLEND_DEST_COLOR,D3D11_BLEND_ZERO,multiplyBlend)||
            !blendPair(D3D11_BLEND_DEST_COLOR,D3D11_BLEND_SRC_COLOR,multiply2xBlend))
            return Fail("D3D11 material blend-state creation failed.",reason);
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD=D3D11_FLOAT32_MAX;
        if(FAILED(device->CreateSamplerState(&sampler,&labelSampler)))
            return Fail("D3D11 label sampler creation failed.",reason);
        // Material samplers are created on first use per filter setting.
        if(!MaterialSampler(EditorTextureFilter::Anisotropic8,true,false))
            return Fail("D3D11 material sampler creation failed.",reason);
        D3D11_SAMPLER_DESC shadowSamplerDescriptor{};
        shadowSamplerDescriptor.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        shadowSamplerDescriptor.AddressU = shadowSamplerDescriptor.AddressV =
            shadowSamplerDescriptor.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        shadowSamplerDescriptor.BorderColor[0] = shadowSamplerDescriptor.BorderColor[1] =
            shadowSamplerDescriptor.BorderColor[2] = shadowSamplerDescriptor.BorderColor[3] = 1.0f;
        shadowSamplerDescriptor.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        shadowSamplerDescriptor.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&shadowSamplerDescriptor,
                &shadowSampler)))
            return Fail("D3D11 shadow sampler creation failed.", reason);
        if (!CreateRasterizer(D3D11_FILL_SOLID, D3D11_CULL_BACK, FALSE, solidCull) ||
            !CreateRasterizer(D3D11_FILL_SOLID, D3D11_CULL_BACK, TRUE, solidCullMirrored) ||
            !CreateRasterizer(D3D11_FILL_SOLID, D3D11_CULL_NONE, FALSE, solidNoCull) ||
            !CreateRasterizer(D3D11_FILL_WIREFRAME, D3D11_CULL_NONE, FALSE, wireNoCull))
            return Fail("D3D11 rasterizer-state creation failed.", reason);
        D3D11_RASTERIZER_DESC shadowRasterizerDescriptor{};
        shadowRasterizerDescriptor.FillMode = D3D11_FILL_SOLID;
        shadowRasterizerDescriptor.CullMode = D3D11_CULL_NONE;
        shadowRasterizerDescriptor.DepthClipEnable = TRUE;
        shadowRasterizerDescriptor.DepthBias = 64;
        shadowRasterizerDescriptor.SlopeScaledDepthBias = 1.0f;
        shadowRasterizerDescriptor.DepthBiasClamp = 0.002f;
        if (FAILED(device->CreateRasterizerState(&shadowRasterizerDescriptor,
                &shadowRasterizer)))
            return Fail("D3D11 shadow rasterizer creation failed.", reason);
        const auto shadowStarted = Clock::now();
        D3D11_TEXTURE2D_DESC shadowTextureDescriptor{};
        shadowTextureDescriptor.Width = ShadowMapSize;
        shadowTextureDescriptor.Height = ShadowMapSize;
        shadowTextureDescriptor.MipLevels = shadowTextureDescriptor.ArraySize = 1;
        shadowTextureDescriptor.Format = DXGI_FORMAT_R32_TYPELESS;
        shadowTextureDescriptor.SampleDesc.Count = 1;
        shadowTextureDescriptor.BindFlags = D3D11_BIND_DEPTH_STENCIL |
            D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&shadowTextureDescriptor, nullptr,
                &shadowTexture)))
            return Fail("D3D11 shadow texture creation failed.", reason);
        D3D11_DEPTH_STENCIL_VIEW_DESC shadowDepthDescriptor{};
        shadowDepthDescriptor.Format = DXGI_FORMAT_D32_FLOAT;
        shadowDepthDescriptor.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        if (FAILED(device->CreateDepthStencilView(shadowTexture.Get(),
                &shadowDepthDescriptor, &shadowDepthView)))
            return Fail("D3D11 shadow depth view creation failed.", reason);
        D3D11_SHADER_RESOURCE_VIEW_DESC shadowResourceDescriptor{};
        shadowResourceDescriptor.Format = DXGI_FORMAT_R32_FLOAT;
        shadowResourceDescriptor.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        shadowResourceDescriptor.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(shadowTexture.Get(),
                &shadowResourceDescriptor, &shadowResourceView)))
            return Fail("D3D11 shadow resource view creation failed.", reason);
        GetEditorStartupTimeline().RecordOnce(
            EditorStartupPhase::ShadowResourceCreation,
            Milliseconds(shadowStarted, Clock::now()));
        // GPU timing is diagnostic only; a missing query leaves it disabled.
        gpuTimingAvailable = true;
        for (GpuTimer& timer : gpuTimers)
        {
            D3D11_QUERY_DESC query{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
            gpuTimingAvailable = gpuTimingAvailable &&
                SUCCEEDED(device->CreateQuery(&query, &timer.disjoint));
            query.Query = D3D11_QUERY_TIMESTAMP;
            for (ID3D11Query** stamp : {timer.begin.ReleaseAndGetAddressOf(),
                    timer.shadow.ReleaseAndGetAddressOf(),
                    timer.main.ReleaseAndGetAddressOf(),
                    timer.end.ReleaseAndGetAddressOf()})
                gpuTimingAvailable = gpuTimingAvailable &&
                    SUCCEEDED(device->CreateQuery(&query, stamp));
        }
        return true;
    }

    bool CreateRasterizer(D3D11_FILL_MODE fill, D3D11_CULL_MODE cull,
        BOOL frontCounterClockwise, ComPtr<ID3D11RasterizerState>& state)
    {
        D3D11_RASTERIZER_DESC descriptor{};
        descriptor.FillMode = fill; descriptor.CullMode = cull;
        descriptor.FrontCounterClockwise = frontCounterClockwise;
        descriptor.DepthClipEnable = TRUE;
        return SUCCEEDED(device->CreateRasterizerState(&descriptor, &state));
    }

    bool Resize(int width, int height, std::string* reason)
    {
        viewportWidth = (std::max)(0, width);
        viewportHeight = (std::max)(0, height);
        renderTarget.Reset(); depthView.Reset(); depthTexture.Reset();
        labelView.Reset(); labelTexture.Reset();
        offscreenTarget.Reset(); readbackTexture.Reset();
        if (!device || viewportWidth == 0 || viewportHeight == 0) return true;
        context->OMSetRenderTargets(0, nullptr, nullptr);
        if (offscreen)
        {
            D3D11_TEXTURE2D_DESC target{};
            target.Width = static_cast<UINT>(viewportWidth);
            target.Height = static_cast<UINT>(viewportHeight);
            target.MipLevels = target.ArraySize = 1;
            target.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            target.SampleDesc.Count = 1;
            target.BindFlags = D3D11_BIND_RENDER_TARGET;
            if (FAILED(device->CreateTexture2D(&target, nullptr, &offscreenTarget)) ||
                FAILED(device->CreateRenderTargetView(offscreenTarget.Get(), nullptr,
                    &renderTarget)))
                return Fail("D3D11 offscreen target creation failed.", reason);
        }
        else
        {
            if (!swapChain) return true;
            if (FAILED(swapChain->ResizeBuffers(0, static_cast<UINT>(viewportWidth),
                    static_cast<UINT>(viewportHeight), DXGI_FORMAT_UNKNOWN, 0)))
                return Fail("D3D11 swap-chain resize failed.", reason);
            ComPtr<ID3D11Texture2D> backBuffer;
            if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) ||
                FAILED(device->CreateRenderTargetView(backBuffer.Get(), nullptr,
                    &renderTarget)))
                return Fail("D3D11 back-buffer view creation failed.", reason);
        }
        D3D11_TEXTURE2D_DESC depth{};
        depth.Width = static_cast<UINT>(viewportWidth);
        depth.Height = static_cast<UINT>(viewportHeight);
        depth.MipLevels = 1; depth.ArraySize = 1;
        depth.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depth.SampleDesc.Count = 1; depth.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(device->CreateTexture2D(&depth, nullptr, &depthTexture)) ||
            FAILED(device->CreateDepthStencilView(depthTexture.Get(), nullptr,
                &depthView)))
            return Fail("D3D11 depth-buffer creation failed.", reason);
        D3D11_TEXTURE2D_DESC labels{};
        labels.Width=static_cast<UINT>(viewportWidth);
        labels.Height=static_cast<UINT>(viewportHeight);
        labels.MipLevels=labels.ArraySize=1;
        labels.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        labels.SampleDesc.Count=1;
        // Updated per label region with UpdateSubresource, not mapped whole.
        labels.Usage=D3D11_USAGE_DEFAULT;
        labels.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(device->CreateTexture2D(&labels,nullptr,&labelTexture)) ||
            FAILED(device->CreateShaderResourceView(labelTexture.Get(),nullptr,
                &labelView)))
            return Fail("D3D11 label texture creation failed.",reason);
        // The new texture's contents are undefined: rewrite all of it once.
        labelRegions.assign(1,RECT{0,0,viewportWidth,viewportHeight});
        return true;
    }

    void Shutdown()
    {
        geometry.clear(); gpuBytes = 0;
        ClearTextures();
        for (auto& sampler : materialSamplers) sampler.Reset();
        clayMaterialConstants.Reset();
        shadowCutoutPixelShader.Reset();
        if (context) context->ClearState();
        for (GpuTimer& timer : gpuTimers) timer = {};
        gpuTimingAvailable = false; gpuTimerIndex = 0; lastGpu = {};
        shadowResourceView.Reset(); shadowDepthView.Reset(); shadowTexture.Reset();
        shadowSampler.Reset(); shadowRasterizer.Reset();
        wireNoCull.Reset(); solidNoCull.Reset(); solidCull.Reset();
        solidCullMirrored.Reset();
        labelView.Reset(); labelTexture.Reset(); labelSampler.Reset();
        labelSurface.Release(); labelRegions.clear();
        alphaBlend.Reset(); depthOffState.Reset(); depthReadState.Reset(); depthState.Reset();
        additiveBlend.Reset(); alphaAdditiveBlend.Reset(); multiplyBlend.Reset();
        multiply2xBlend.Reset(); depthWriteOnlyState.Reset();
        screenVertices.Reset(); overlayVertices.Reset(); instanceBuffer.Reset();
        chunkInstanceBuffer.Reset(); instanceCapacity=0; instanceBufferGrowths=0;
        lateInstanceBuffer.Reset();
        solidPassConstants.Reset(); wirePassConstants.Reset(); homEdgePassConstants.Reset();
        frameConstants.Reset();
        screenInputLayout.Reset(); overlayInputLayout.Reset(); inputLayout.Reset();
        shadowInputLayout.Reset();
        screenPixelShader.Reset();screenVertexShader.Reset();
        overlayPixelShader.Reset(); overlayVertexShader.Reset();
        flatPixelShader.Reset(); shadowVertexShader.Reset();
        pixelShader.Reset(); vertexShader.Reset();
        offscreenTarget.Reset(); readbackTexture.Reset();
        depthView.Reset(); depthTexture.Reset(); renderTarget.Reset();
        swapChain.Reset(); context.Reset(); device.Reset();
        hwnd = nullptr; viewportWidth = viewportHeight = 0;
        offscreen = false; usingWarp = false; haveLastFrame = false;
        diagnostics = {}; status.clear();
    }

    void SetScene(const EditorRenderScene& value)
    {
        scene = value;
        const auto started = Clock::now();
        records.Build(scene);
        recordBuildMilliseconds = Milliseconds(started, Clock::now());
        if (assets) workingSet.Rebuild(scene, *assets); else workingSet.Clear();
    }

    void Bind(EditorRenderAssetRegistry* valueAssets,
        EditorRenderGeometryCache* valueCache)
    {
        if (assets != valueAssets || cpuCache != valueCache) ClearGeometry();
        assets = valueAssets; cpuCache = valueCache;
        if (assets) workingSet.Rebuild(scene, *assets); else workingSet.Clear();
    }

    void ClearGeometry() { geometry.clear(); gpuBytes = 0; }

    void BindTextures(EditorTextureWorkingSet* value)
    {
        if (value == textureSet) return;
        ClearTextures();
        textureSet = value;
        // Material slots were resolved against the previous root.
        ClearGeometry();
        materialRootGeneration = CurrentRootGeneration();
    }

    std::size_t CurrentRootGeneration() const
    {
        return textureSet && textureSet->Root() ? textureSet->Root()->Generation() : 0;
    }

    void ClearTextures()
    {
        textures.clear();
        textureBytes = 0;
        ++materialEpoch;
        if (textureSet) textureSet->MarkAllEvicted();
    }

    EditorHistoricalMaterial ResolveMaterial(const EditorHistoricalSurface& surface) const
    {
        if (textureSet && textureSet->Root()) return textureSet->Root()->ResolveMaterial(surface);
        return ResolveEditorHistoricalMaterial(surface, nullptr);
    }

    bool Upload(const std::string& assetId, const EditorStaticAssetGeometry& source)
    {
        const auto uploadStarted = Clock::now();
        if (source.normalsGeneratedMeshes != 0)
            ++diagnostics.generatedNormalAssets;
        if (source.normalGenerationFailures != 0)
            ++diagnostics.failedNormalAssets;
        std::vector<MeshVertex> vertices;
        vertices.reserve(source.totalVertices);
        // Faces grouped by (surface, mesh has UVs); EditorUnassignedSurface
        // collects faces no SFACE record assigns.
        std::vector<std::pair<std::uint64_t, std::vector<std::uint32_t>>> groups;
        std::uint64_t lastKey = ~std::uint64_t{0};
        std::size_t lastGroup = 0;
        const auto group = [&](std::uint32_t surface, bool uvs) -> std::vector<std::uint32_t>&
        {
            // Faces of one surface are usually contiguous.
            const std::uint64_t key = (static_cast<std::uint64_t>(surface) << 1) | (uvs ? 1u : 0u);
            if (key == lastKey) return groups[lastGroup].second;
            lastKey = key;
            for (lastGroup = 0; lastGroup < groups.size(); ++lastGroup)
                if (groups[lastGroup].first == key) return groups[lastGroup].second;
            groups.emplace_back(key, std::vector<std::uint32_t>());
            return groups.back().second;
        };
        for (const auto& mesh : source.meshes)
        {
            const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
            const bool uvs = mesh.uvStatus == EditorMeshUvStatus::Available &&
                !mesh.buffer.cornerUvs.empty() && !mesh.buffer.renderVertices.empty();
            if (!mesh.buffer.renderVertices.empty())
            {
                for (const auto& vertex : mesh.buffer.renderVertices)
                    vertices.push_back({vertex.position, vertex.normal, vertex.uv});
            }
            else for (std::size_t i = 0; i < mesh.buffer.positions.size(); ++i)
            {
                const EditorGeometryNormal normal = i < mesh.buffer.normals.size()
                    ? mesh.buffer.normals[i] : EditorGeometryNormal{0.0f, 1.0f, 0.0f};
                vertices.push_back({mesh.buffer.positions[i], normal, {}});
            }
            const auto& triangles = mesh.buffer.renderTriangles.empty()
                ? mesh.buffer.triangles : mesh.buffer.renderTriangles;
            for (std::size_t face = 0; face < triangles.size(); ++face)
            {
                std::uint32_t surface = face < mesh.faceSurfaces.size() ?
                    mesh.faceSurfaces[face] : EditorUnassignedSurface;
                if (surface >= source.surfaces.size()) surface = EditorUnassignedSurface;
                auto& indices = group(surface, uvs);
                const auto& triangle = triangles[face];
                indices.push_back(base + triangle.a);
                indices.push_back(base + triangle.b);
                indices.push_back(base + triangle.c);
            }
        }
        Geometry resource;
        resource.homOccluder = (source.objectFlags & EditorObjectHomFlag) != 0;
        for (const auto& entry : groups)
        {
            MaterialSlot slot;
            const std::uint32_t surface = static_cast<std::uint32_t>(entry.first >> 1);
            slot.uvs = (entry.first & 1u) != 0;
            slot.assigned = surface != EditorUnassignedSurface;
            if (slot.assigned) slot.material = ResolveMaterial(source.surfaces[surface]);
            if (slot.assigned && resource.homOccluder)
                slot.material = EditorHomOccluderMaterial(std::move(slot.material));
            // Cutouts and blending need UVs to sample alpha.  Blended
            // slots and slots whose editor path disables depth test or
            // write draw in the late, sorted pass with their own states.
            const auto& material = slot.material;
            const auto mode = material.alphaMode;
            const bool late = mode == EditorMaterialAlphaMode::Blend ||
                (mode != EditorMaterialAlphaMode::Unsupported &&
                    (!material.depthWrite || !material.depthTest));
            slot.category = !slot.assigned || !slot.uvs ? 0 : late ? 2 :
                mode == EditorMaterialAlphaMode::AlphaTest ||
                mode == EditorMaterialAlphaMode::AlphaTestBlend ? 1 : 0;
            const std::size_t hash = std::hash<std::string>()(material.shader + "|" + material.textureId);
            slot.debugId = static_cast<float>(hash % 4096u) / 4096.0f;
            slot.indexCount = static_cast<UINT>(entry.second.size());
            resource.slots.push_back(std::move(slot));
        }
        std::vector<std::size_t> order(groups.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        // Within a category, slots the game never draws follow the others,
        // so the opaque shadow-caster prefix holds drawn surfaces only.
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b)
        {
            if (resource.slots[a].category != resource.slots[b].category)
                return resource.slots[a].category < resource.slots[b].category;
            if (resource.slots[a].material.gameInvisible != resource.slots[b].material.gameInvisible)
                return resource.slots[b].material.gameInvisible;
            return groups[a].first < groups[b].first;
        });
        std::vector<std::uint32_t> indices;
        indices.reserve(source.totalTriangles * 3);
        std::vector<MaterialSlot> ordered;
        ordered.reserve(order.size());
        for (std::size_t index : order)
        {
            MaterialSlot slot = std::move(resource.slots[index]);
            slot.startIndex = static_cast<UINT>(indices.size());
            indices.insert(indices.end(), groups[index].second.begin(), groups[index].second.end());
            // Surfaces the game never draws cast no preview shadow.
            const bool caster = !slot.material.gameInvisible;
            if (slot.category == 0 && caster) resource.opaqueIndexCount = static_cast<UINT>(indices.size());
            if (slot.category <= 1 && caster) resource.casterIndexCount = static_cast<UINT>(indices.size());
            resource.gameInvisible |= slot.material.gameInvisible;
            ordered.push_back(std::move(slot));
        }
        resource.slots = std::move(ordered);
        // Textured: a HOM occluder is not level geometry (xrLC never sees
        // it), so it casts no shadow.
        if (resource.homOccluder) resource.opaqueIndexCount = resource.casterIndexCount = 0;
        const std::size_t bytes = vertices.size() * sizeof(MeshVertex) +
            indices.size() * sizeof(std::uint32_t) +
            resource.slots.size() * sizeof(MaterialConstants);
        if (vertices.empty() || indices.empty() || bytes > MaximumAssetBytes ||
            bytes > MaximumGpuBytes - gpuBytes) return false;
        resource.bytes = bytes;
        resource.indexCount = static_cast<UINT>(indices.size());
        {
            D3D11_BUFFER_DESC constants{};
            constants.ByteWidth = sizeof(MaterialConstants);
            constants.Usage = D3D11_USAGE_DEFAULT;
            constants.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            const MaterialConstants clay = ClayConstants();
            D3D11_SUBRESOURCE_DATA initial{&clay, 0, 0};
            for (MaterialSlot& slot : resource.slots)
                if (FAILED(device->CreateBuffer(&constants, &initial, &slot.constants)))
                    return false;
        }
        D3D11_BUFFER_DESC descriptor{};
        descriptor.Usage = D3D11_USAGE_IMMUTABLE;
        descriptor.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(MeshVertex));
        descriptor.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA data{vertices.data(), 0, 0};
        if (FAILED(device->CreateBuffer(&descriptor, &data, &resource.vertices)))
            return false;
        descriptor.ByteWidth = static_cast<UINT>(indices.size() * sizeof(std::uint32_t));
        descriptor.BindFlags = D3D11_BIND_INDEX_BUFFER;
        data.pSysMem = indices.data();
        if (FAILED(device->CreateBuffer(&descriptor, &data, &resource.indices)))
            return false;
        gpuBytes += bytes;
        geometry.emplace(assetId, std::move(resource));
        GetEditorStartupTimeline().RecordOnce(EditorStartupPhase::GpuBufferUpload,
            Milliseconds(uploadStarted, Clock::now()));
        return true;
    }

    // Selected-object normal diagnostics, computed once per asset on demand
    // from the CPU geometry (the same vertices Upload() sends) instead of for
    // every uploaded asset; hashing every vertex made large uploads hitch.
    void ComputeNormalStatistics(Geometry& resource, const std::string& assetId)
    {
        resource.normalStatisticsReady = true;
        const auto* cpu = cpuCache ? cpuCache->Find(assetId) : nullptr;
        if (!cpu) return;
        std::vector<std::uint32_t> keys;
        bool first = true;
        const auto add = [&](const EditorGeometryNormal& normal)
        {
            if (first) { resource.normalMinimum = resource.normalMaximum = normal; first = false; }
            resource.normalMinimum.x=(std::min)(resource.normalMinimum.x,normal.x);
            resource.normalMinimum.y=(std::min)(resource.normalMinimum.y,normal.y);
            resource.normalMinimum.z=(std::min)(resource.normalMinimum.z,normal.z);
            resource.normalMaximum.x=(std::max)(resource.normalMaximum.x,normal.x);
            resource.normalMaximum.y=(std::max)(resource.normalMaximum.y,normal.y);
            resource.normalMaximum.z=(std::max)(resource.normalMaximum.z,normal.z);
            resource.normalAverage.x+=normal.x;resource.normalAverage.y+=normal.y;
            resource.normalAverage.z+=normal.z;
            const float lengthSquared=normal.x*normal.x+normal.y*normal.y+normal.z*normal.z;
            if(!std::isfinite(lengthSquared)||lengthSquared<=1.0e-10f)
                ++resource.zeroLengthNormals;
            const auto quantize=[](float value){return static_cast<std::uint32_t>(
                static_cast<std::uint32_t>(static_cast<int>(value*511.0f)+512)&1023u);};
            keys.push_back(quantize(normal.x)|(quantize(normal.y)<<10)|
                (quantize(normal.z)<<20));
        };
        for (const auto& mesh : cpu->meshes)
        {
            if (!mesh.buffer.renderVertices.empty())
                for (const auto& vertex : mesh.buffer.renderVertices) add(vertex.normal);
            else for (std::size_t i = 0; i < mesh.buffer.positions.size(); ++i)
                add(i < mesh.buffer.normals.size() ? mesh.buffer.normals[i] :
                    EditorGeometryNormal{0.0f, 1.0f, 0.0f});
        }
        if (keys.empty()) return;
        resource.normalCount = keys.size();
        const float inverse = 1.0f / static_cast<float>(keys.size());
        resource.normalAverage.x*=inverse;resource.normalAverage.y*=inverse;
        resource.normalAverage.z*=inverse;
        std::sort(keys.begin(), keys.end());
        resource.distinctNormalDirections = static_cast<std::size_t>(
            std::unique(keys.begin(), keys.end()) - keys.begin());
    }

    // The first upload of a frame always proceeds; further ones only while
    // the frame's upload time stays under budget.
    bool UploadBudgetAvailable() const
    {
        if (!cpuCache || diagnostics.uploadsThisFrame >= MaximumUploadsPerFrame) return false;
        return diagnostics.uploadsThisFrame == 0 ||
            Milliseconds(uploadPhaseStarted, Clock::now()) < UploadMillisecondsBudget;
    }

    void UploadIfNeeded(const std::string& assetId)
    {
        if (!UploadBudgetAvailable() || geometry.find(assetId) != geometry.end()) return;
        const auto* cpu = cpuCache->Find(assetId);
        if (cpu && Upload(assetId, *cpu)) ++diagnostics.uploadsThisFrame;
    }

    static DXGI_FORMAT TextureFormat(EditorTextureFormat format)
    {
        switch (format)
        {
        case EditorTextureFormat::BC1: return DXGI_FORMAT_BC1_UNORM;
        case EditorTextureFormat::BC2: return DXGI_FORMAT_BC2_UNORM;
        case EditorTextureFormat::BC3: return DXGI_FORMAT_BC3_UNORM;
        case EditorTextureFormat::BGRA8: return DXGI_FORMAT_B8G8R8A8_UNORM;
        }
        return DXGI_FORMAT_UNKNOWN;
    }

    // Immutable texture with every decoded mip level.  Texels stay in the
    // DDS's own encoding (no sRGB conversion), as the historical renderer
    // sampled them.
    bool CreateTexture(const EditorDdsTexture& texture, GpuTexture& gpu)
    {
        if (testHooks.failTextureCreation || texture.mips.empty() || texture.bytes.empty())
            return false;
        D3D11_TEXTURE2D_DESC descriptor{};
        descriptor.Width = texture.width;
        descriptor.Height = texture.height;
        descriptor.MipLevels = static_cast<UINT>(texture.mips.size());
        descriptor.ArraySize = 1;
        descriptor.Format = TextureFormat(texture.format);
        descriptor.SampleDesc.Count = 1;
        descriptor.Usage = D3D11_USAGE_IMMUTABLE;
        descriptor.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<D3D11_SUBRESOURCE_DATA> data(texture.mips.size());
        for (std::size_t level = 0; level < texture.mips.size(); ++level)
        {
            const EditorTextureMip& mip = texture.mips[level];
            if (mip.offset + mip.size > texture.bytes.size()) return false;
            data[level] = {texture.bytes.data() + mip.offset, mip.rowPitch,
                static_cast<UINT>(mip.size)};
        }
        ComPtr<ID3D11Texture2D> resource;
        if (FAILED(device->CreateTexture2D(&descriptor, data.data(), &resource)) ||
            FAILED(device->CreateShaderResourceView(resource.Get(), nullptr, &gpu.view)))
            return false;
        gpu.bytes = texture.MemoryBytes();
        return true;
    }

    bool TextureUploadBudgetAvailable() const
    {
        if (diagnostics.textureUploadsThisFrame >= MaximumTextureUploadsPerFrame) return false;
        return diagnostics.textureUploadsThisFrame == 0 ||
            Milliseconds(textureUploadStarted, Clock::now()) < TextureUploadMillisecondsBudget;
    }

    static MaterialConstants ClayConstants()
    {
        MaterialConstants constants{};
        constants.stage = {1.0f, 1.0f, 0.0f, 0.0f};
        constants.uvScale = {1.0f, 1.0f, 1.0f, 1.0f};
        return constants;
    }

    MaterialConstants SlotConstants(const MaterialSlot& slot, SlotDisplay display,
        bool detail) const
    {
        const EditorHistoricalMaterial& material = slot.material;
        MaterialConstants constants = ClayConstants();
        const float checker = slot.uvs ? 1.0f : 0.0f;
        constants.parameters = {0.0f, 0.0f, material.twoSided ? 1.0f : 0.0f, 0.0f};
        const float displayCode = display == SlotDisplay::MissingTexture ? 1.0f :
            display == SlotDisplay::UnsupportedTexture ? 2.0f :
            display == SlotDisplay::UnsupportedBlender ? 3.0f :
            display == SlotDisplay::NoUv ? 4.0f : display == SlotDisplay::Unassigned ? 5.0f :
            display == SlotDisplay::Textured || display == SlotDisplay::WhiteBase ? 0.0f : 6.0f;
        constants.extra = {0.0f, slot.debugId, displayCode, 0.0f};
        switch (display)
        {
        case SlotDisplay::Textured:
        case SlotDisplay::WhiteBase:
            constants.tint = display == SlotDisplay::Textured ?
                XMFLOAT4{0.0f, 0.0f, 0.0f, 1.0f} : XMFLOAT4{1.0f, 1.0f, 1.0f, 2.0f};
            constants.parameters.x = material.alphaReference + 0.5f / 255.0f;
            constants.parameters.y = material.alphaTest ? 1.0f : 0.0f;
            constants.stage = {material.lit ? 1.0f : 0.0f, material.colorScale,
                material.clampAddress ? 1.0f : 0.0f,
                material.blendOp != EditorMaterialBlendOp::None ? 1.0f : 0.0f};
            constants.uvScale = {material.baseScaleU, material.baseScaleV,
                material.detailScaleU, material.detailScaleV};
            constants.extra.x = detail ? 1.0f : 0.0f;
            break;
        case SlotDisplay::MissingTexture:
            constants.tint = {0.85f, 0.25f, 0.75f, 2.0f}; constants.parameters.w = checker; break;
        case SlotDisplay::UnsupportedTexture:
            constants.tint = {0.95f, 0.55f, 0.15f, 2.0f}; constants.parameters.w = checker; break;
        case SlotDisplay::UnsupportedBlender:
            constants.tint = {0.2f, 0.75f, 0.85f, 2.0f}; constants.parameters.w = checker; break;
        case SlotDisplay::NoUv:
            constants.tint = {0.85f, 0.8f, 0.3f, 2.0f}; break;
        case SlotDisplay::Unassigned:
            constants.tint = {0.4f, 0.4f, 0.43f, 2.0f}; break;
        default: break;  // clay and pending use the instance color
        }
        return constants;
    }

    enum class TextureAcquisition : std::uint8_t { Ready, Pending, Missing, Unsupported, Unavailable };

    // Finds or uploads a texture for drawing.  Requests it (with draw-order
    // priority) when the working set does not hold it yet; uploads decoded
    // ones within the per-frame budget.
    TextureAcquisition AcquireTexture(const std::string& id, bool selected,
        std::uint32_t rank, GpuTexture*& gpuTexture)
    {
        gpuTexture = nullptr;
        if (!textureSet) return TextureAcquisition::Unavailable;
        if (const auto found = textures.find(id); found != textures.end())
        {
            if (found->second.failed) return TextureAcquisition::Unsupported;
            gpuTexture = &found->second;
            gpuTexture->lastUsedFrame = frameIndex;
            return TextureAcquisition::Ready;
        }
        const EditorTextureRecord* record = textureSet->Find(id);
        if (!record || record->state == EditorTextureState::Queued)
        {
            textureSet->Request(id, selected, rank);
            record = textureSet->Find(id);
        }
        if (record && record->state == EditorTextureState::Resident)
        {
            // The working set believes a GPU copy exists that this renderer
            // no longer has: load it again.
            textureSet->MarkEvicted(id);
            textureSet->Request(id, selected, rank);
            record = textureSet->Find(id);
        }
        switch (record ? record->state : EditorTextureState::Queued)
        {
        case EditorTextureState::Ready:
        {
            if (!TextureUploadBudgetAvailable()) return TextureAcquisition::Pending;
            const auto uploadStarted = Clock::now();
            GpuTexture gpu;
            gpu.lastUsedFrame = frameIndex;
            gpu.failed = !CreateTexture(record->texture, gpu);
            gpu.mipLevels = record->texture.mips.size();
            if (gpu.failed) ++diagnostics.textureUploadFailures;
            else { textureBytes += gpu.bytes; ++diagnostics.textureUploadsThisFrame; }
            diagnostics.textureUploadMilliseconds += Milliseconds(uploadStarted, Clock::now());
            auto& stored = textures[id] = std::move(gpu);
            textureSet->MarkResident(id);
            if (stored.failed) return TextureAcquisition::Unsupported;
            gpuTexture = &stored;
            return TextureAcquisition::Ready;
        }
        case EditorTextureState::Missing:
        case EditorTextureState::Ambiguous:
        case EditorTextureState::InvalidReference:
            return TextureAcquisition::Missing;
        case EditorTextureState::Unsupported:
        case EditorTextureState::Malformed:
            return TextureAcquisition::Unsupported;
        case EditorTextureState::Unavailable:
            return TextureAcquisition::Unavailable;
        default:
            return TextureAcquisition::Pending;
        }
    }

    // Decides how a slot draws this frame, requesting or uploading its
    // textures when needed.  Settled slots return immediately until the
    // texture cache changes.
    void ResolveSlot(MaterialSlot& slot, bool selected, std::uint32_t rank)
    {
        if (slot.epoch == materialEpoch && slot.display != SlotDisplay::Pending &&
            slot.display != SlotDisplay::Unresolved && slot.detailSettled)
        {
            if (slot.texture) slot.texture->lastUsedFrame = frameIndex;
            if (slot.detail) slot.detail->lastUsedFrame = frameIndex;
            return;
        }
        const EditorHistoricalMaterial& material = slot.material;
        SlotDisplay display = SlotDisplay::Pending;
        slot.texture = nullptr;
        GpuTexture* detail = nullptr;
        bool detailSettled = true;
        if (!slot.assigned) display = SlotDisplay::Unassigned;
        else if (material.status == EditorMaterialStatus::MissingTexture ||
            material.status == EditorMaterialStatus::InvalidTexture)
            display = SlotDisplay::MissingTexture;
        else if (material.alphaMode == EditorMaterialAlphaMode::Unsupported)
            display = SlotDisplay::UnsupportedBlender;
        // editor\wire samples no texture: HOM surfaces need no UVs.
        else if (material.homOccluder) display = SlotDisplay::WhiteBase;
        else if (!slot.uvs) display = SlotDisplay::NoUv;
        else if (material.whiteBase) display = SlotDisplay::WhiteBase;
        else switch (AcquireTexture(material.textureId, selected, rank, slot.texture))
        {
        case TextureAcquisition::Ready: display = SlotDisplay::Textured; break;
        case TextureAcquisition::Missing: display = SlotDisplay::MissingTexture; break;
        case TextureAcquisition::Unsupported: display = SlotDisplay::UnsupportedTexture; break;
        case TextureAcquisition::Unavailable: display = SlotDisplay::Clay; break;
        default: break;
        }
        if (display == SlotDisplay::Textured && !material.detailTextureId.empty())
        {
            // A missing or unsupported detail map leaves the base stage only.
            const TextureAcquisition state = AcquireTexture(material.detailTextureId,
                selected, rank, detail);
            if (state == TextureAcquisition::Pending) detailSettled = false;
            if (state != TextureAcquisition::Ready) detail = nullptr;
            slot.detailMissing = state == TextureAcquisition::Missing ||
                state == TextureAcquisition::Unsupported;
        }
        if (display != slot.display || detail != slot.detail)
        {
            const MaterialConstants constants = SlotConstants(slot, display, detail != nullptr);
            context->UpdateSubresource(slot.constants.Get(), 0, nullptr, &constants, 0, 0);
            ++diagnostics.materialConstantUpdates;
        }
        slot.detail = detail;
        slot.detailSettled = detailSettled;
        slot.display = display;
        slot.epoch = materialEpoch;
    }

    ID3D11SamplerState* MaterialSampler(EditorTextureFilter filter, bool mipmaps, bool clamp)
    {
        const std::size_t index = static_cast<std::size_t>(filter) * 4 +
            (mipmaps ? 2u : 0u) + (clamp ? 1u : 0u);
        if (index >= materialSamplers.size()) return nullptr;
        ComPtr<ID3D11SamplerState>& slot = materialSamplers[index];
        if (slot || !device) return slot.Get();
        D3D11_SAMPLER_DESC descriptor{};
        descriptor.AddressU = descriptor.AddressV = descriptor.AddressW = clamp ?
            D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
        descriptor.MaxAnisotropy = 1;
        descriptor.ComparisonFunc = D3D11_COMPARISON_NEVER;
        descriptor.MaxLOD = mipmaps ? D3D11_FLOAT32_MAX : 0.0f;
        switch (filter)
        {
        case EditorTextureFilter::Point:
            descriptor.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT; break;
        case EditorTextureFilter::Trilinear:
            descriptor.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; break;
        case EditorTextureFilter::HistoricalTrilinear:
            // Editors/ECore/Editor/Device.cpp: D3DSAMP_MIPMAPLODBIAS -1.
            descriptor.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            descriptor.MipLODBias = -1.0f;
            break;
        default:
            descriptor.Filter = D3D11_FILTER_ANISOTROPIC;
            descriptor.MaxAnisotropy = filter == EditorTextureFilter::Anisotropic4 ? 4u :
                filter == EditorTextureFilter::Anisotropic16 ? 16u : 8u;
            break;
        }
        if (FAILED(device->CreateSamplerState(&descriptor, &slot))) return nullptr;
        ++samplerCreations;
        return slot.Get();
    }

    struct BoundState
    {
        ID3D11RasterizerState* rasterizer = nullptr;
        ID3D11Buffer* material = nullptr;
        ID3D11ShaderResourceView* view = nullptr;
        ID3D11ShaderResourceView* detailView = nullptr;
        ID3D11PixelShader* pixelShader = nullptr;
        // Late pass: slots set their own blend and depth states.
        bool transparent = false;
        bool blendSet = false;
        ID3D11BlendState* blend = nullptr;
        ID3D11DepthStencilState* depth = nullptr;
    };

    struct TransparentItem
    {
        float depth = 0.0f;
        std::size_t entry = 0;      // main batch (sorted) or late-pass batch list entry
        std::uint32_t instance = 0; // instance inside the batch (sorted order only)
    };

    // Conservative screen footprint of a bounding sphere in view tangent
    // space (x/z, y/z); `whole` covers the screen (sphere reaches the near
    // plane or lies behind the camera).
    struct ScreenRect
    {
        float x0 = 0.0f, x1 = 0.0f, y0 = 0.0f, y1 = 0.0f;
        bool whole = true;
        bool Overlaps(const ScreenRect& other) const
        {
            return whole || other.whole || !(x1 < other.x0 || other.x1 < x0 ||
                y1 < other.y0 || other.y1 < y0);
        }
        void Add(const ScreenRect& other)
        {
            if (whole || other.whole) { whole = true; return; }
            x0 = (std::min)(x0, other.x0); x1 = (std::max)(x1, other.x1);
            y0 = (std::min)(y0, other.y0); y1 = (std::max)(y1, other.y1);
        }
    };

    struct TransparentRun
    {
        std::size_t source = 0;      // main batch
        std::uint32_t count = 0;
        ScreenRect footprint;        // union of its instances
    };

    ID3D11BlendState* BlendStateFor(EditorMaterialBlendOp op) const
    {
        switch (op)
        {
        case EditorMaterialBlendOp::Alpha: return alphaBlend.Get();
        case EditorMaterialBlendOp::Additive: return additiveBlend.Get();
        case EditorMaterialBlendOp::AlphaAdditive: return alphaAdditiveBlend.Get();
        case EditorMaterialBlendOp::Multiply: return multiplyBlend.Get();
        case EditorMaterialBlendOp::Multiply2x: return multiply2xBlend.Get();
        default: return nullptr;
        }
    }

    ID3D11DepthStencilState* DepthStateFor(bool test, bool write) const
    {
        if (test) return write ? depthState.Get() : depthReadState.Get();
        return write ? depthWriteOnlyState.Get() : depthOffState.Get();
    }

    ID3D11RasterizerState* BatchRasterizer(const EditorRenderBatch& batch) const
    {
        return batch.key.cullMode == EditorRenderCullMode::None ? solidNoCull.Get() :
            batch.key.cullMode == EditorRenderCullMode::BackMirrored ?
                solidCullMirrored.Get() : solidCull.Get();
    }

    // Binds a slot's material constants, texture and culling.  Two-sided
    // surfaces (CSurface sf2Sided) are never culled.  A null `rasterizer`
    // keeps the current one (shadow pass).
    void BindSlot(const MaterialSlot& slot, ID3D11RasterizerState* rasterizer,
        BoundState& bound)
    {
        ID3D11RasterizerState* wanted = !rasterizer ? nullptr :
            slot.material.twoSided ? solidNoCull.Get() : rasterizer;
        if (wanted && wanted != bound.rasterizer)
        { context->RSSetState(wanted); bound.rasterizer = wanted; }
        ID3D11Buffer* constants = slot.constants.Get();
        if (constants != bound.material)
        {
            context->PSSetConstantBuffers(2, 1, &constants);
            bound.material = constants;
            ++diagnostics.materialBinds;
        }
        ID3D11ShaderResourceView* view = slot.display == SlotDisplay::Textured &&
            slot.texture ? slot.texture->view.Get() : nullptr;
        if (view != bound.view)
        {
            context->PSSetShaderResources(0, 1, &view);
            bound.view = view;
            if (view) ++diagnostics.textureBinds;
        }
        ID3D11ShaderResourceView* detailView = slot.display == SlotDisplay::Textured &&
            slot.detail ? slot.detail->view.Get() : nullptr;
        if (detailView && detailView != bound.detailView)
        {
            context->PSSetShaderResources(2, 1, &detailView);
            bound.detailView = detailView;
            ++diagnostics.textureBinds;
        }
        if (!bound.transparent) return;
        // Fallback colors and Material Debug views are drawn opaque even
        // for blended materials; depth states keep the material's.
        const bool textured = (slot.display == SlotDisplay::Textured ||
            slot.display == SlotDisplay::WhiteBase) &&
            diagnostics.materialDebug == EditorMaterialDebugMode::Off;
        ID3D11BlendState* blend = textured ? BlendStateFor(slot.material.blendOp) : nullptr;
        if (!bound.blendSet || blend != bound.blend)
        {
            const float blendFactor[4]{};
            context->OMSetBlendState(blend, blendFactor, 0xffffffffu);
            bound.blend = blend;
            bound.blendSet = true;
            ++diagnostics.blendStateChanges;
        }
        ID3D11DepthStencilState* depth = DepthStateFor(slot.material.depthTest,
            slot.material.depthWrite);
        if (depth != bound.depth)
        {
            context->OMSetDepthStencilState(depth, 0);
            bound.depth = depth;
            ++diagnostics.depthStateChanges;
        }
    }

    // Per-frame counts of drawn slots by how they were drawn.
    void CountSlots(const Geometry& resource, bool blendPass)
    {
        for (const MaterialSlot& slot : resource.slots)
        {
            if ((slot.category == 2) != blendPass) continue;
            switch (slot.display)
            {
            case SlotDisplay::Textured:
            case SlotDisplay::WhiteBase: ++diagnostics.texturedSlots; break;
            case SlotDisplay::MissingTexture: ++diagnostics.missingTextureSlots; break;
            case SlotDisplay::UnsupportedTexture: ++diagnostics.unsupportedTextureSlots; break;
            case SlotDisplay::UnsupportedBlender: ++diagnostics.unsupportedMaterialSlots; break;
            case SlotDisplay::NoUv: ++diagnostics.noUvSlots; break;
            case SlotDisplay::Unassigned: ++diagnostics.unassignedSlots; break;
            case SlotDisplay::Pending: ++diagnostics.pendingTextureSlots; break;
            default: ++diagnostics.claySlots; break;
            }
            if (slot.detail) ++diagnostics.detailSlots;
            if (slot.detailMissing) ++diagnostics.detailMissingSlots;
            if (slot.category == 1) ++diagnostics.alphaTestSlots;
            if (slot.category == 2) ++diagnostics.blendSlots;
            if (slot.material.twoSided) ++diagnostics.twoSidedSlots;
        }
    }

    // Least recently drawn textures beyond the budget are released; their
    // working-set records are forgotten so a later request reloads them.
    void EvictTextures()
    {
        const std::size_t budget = testHooks.maximumTextureBytes != 0 ?
            testHooks.maximumTextureBytes : MaximumTextureBytes;
        if (textureBytes <= budget) return;
        std::vector<std::pair<std::uint64_t, std::string>> candidates;
        for (const auto& entry : textures)
            if (entry.second.lastUsedFrame < frameIndex)
                candidates.emplace_back(entry.second.lastUsedFrame, entry.first);
        std::sort(candidates.begin(), candidates.end());
        for (const auto& candidate : candidates)
        {
            if (textureBytes <= budget) break;
            const auto found = textures.find(candidate.second);
            textureBytes -= found->second.bytes;
            textures.erase(found);
            if (textureSet) textureSet->MarkEvicted(candidate.second);
            ++diagnostics.textureEvictions;
        }
        // Slots may point at erased textures.
        if (diagnostics.textureEvictions != 0) ++materialEpoch;
    }

    std::size_t InstanceCapacityLimit() const
    {
        return testHooks.maximumInstanceCapacity != 0 ?
            (std::min)(testHooks.maximumInstanceCapacity, MaximumInstanceCapacity) :
            MaximumInstanceCapacity;
    }

    bool EnsureInstanceCapacity(std::size_t count)
    {
        const std::size_t limit = InstanceCapacityLimit();
        if (count > limit) return false;
        if (count <= instanceCapacity && instanceBuffer) return true;
        std::size_t capacity = (std::max)(instanceCapacity, InitialInstanceCapacity);
        while (capacity < count) capacity *= 2;
        capacity = (std::min)(capacity, limit);
        if (testHooks.failInstanceBufferCreation) return false;
        D3D11_BUFFER_DESC descriptor{};
        descriptor.ByteWidth = static_cast<UINT>(capacity * sizeof(InstanceGpuData));
        descriptor.Usage = D3D11_USAGE_DYNAMIC;
        descriptor.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ComPtr<ID3D11Buffer> replacement;
        if (FAILED(device->CreateBuffer(&descriptor, nullptr, &replacement)))
            return false;
        instanceBuffer = std::move(replacement);
        instanceCapacity = capacity;
        ++instanceBufferGrowths;
        return true;
    }

    void WriteInstances(InstanceGpuData* output,
        const EditorRenderBatchCollection& collection, const EditorRenderBatch& batch,
        std::size_t first, std::size_t count) const
    {
        for (std::size_t index = 0; index < count; ++index)
            output[index] = records.Instance(
                collection.records[batch.firstInstance + first + index]);
    }

    // Orders the frame's late pass before anything is drawn.  When the
    // blended instances fit the limit, each is sorted far to near by the
    // view depth of its record centre and grouped into runs of one batch
    // (same geometry, same slots), each drawn as one instanced draw.  An
    // instance continues the latest run of its batch when no run started
    // since then overlaps its conservative screen footprint: blending and
    // depth results then match drawing every instance in sorted order,
    // because instances that are moved past each other share no pixels.
    // Consecutive instances of one batch always merge.  Runs never exceed
    // the limit.  lateBatches.records holds the records run by run, in
    // sorted order inside each run; lateBatches.batches holds one batch per
    // run; UploadLateInstances copies them to their own buffer.  Above the
    // limit lateSorted stays false and the late pass orders whole batches
    // instead.
    void BuildLatePass(const EditorViewportState& state, bool textured)
    {
        lateBatches.Clear();
        lateRunSources.clear();
        lateSorted = false;
        if (!textured) return;
        auto& sources = lateSourceScratch;
        sources.clear();
        std::size_t total = 0;
        for (std::size_t index = 0; index < mainBatches.batches.size(); ++index)
        {
            const EditorRenderBatch& batch = mainBatches.batches[index];
            const auto found = geometry.find(records.AssetId(batch.key.assetSlot));
            // Slots are ordered opaque, alpha test, late: the last one tells.
            if (found == geometry.end() || found->second.slots.empty() ||
                found->second.slots.back().category != 2)
                continue;
            sources.push_back(index);
            total += batch.instanceCount;
        }
        if (total == 0 || total > MaximumSortedTransparentInstances) return;
        const EditorWireframeCamera camera = MakeEditorWireframeCamera(state);
        const EditorWireframeCameraBasis basis = ComputeEditorWireframeCameraBasis(camera);
        const auto view = [&](const EditorWireframeVector3& point, const EditorWireframeVector3& axis)
        {
            return (point.x - camera.x) * axis.x + (point.y - camera.y) * axis.y +
                (point.z - camera.z) * axis.z;
        };
        auto& items = transparentScratch;
        items.clear();
        for (const std::size_t index : sources)
        {
            const EditorRenderBatch& batch = mainBatches.batches[index];
            for (std::uint32_t k = 0; k < batch.instanceCount; ++k)
            {
                const EditorRenderSceneRecord& record =
                    records.Records()[mainBatches.records[batch.firstInstance + k]];
                items.push_back({view(record.center, basis.forward), index, k});
            }
        }
        std::stable_sort(items.begin(), items.end(),
            [](const TransparentItem& a, const TransparentItem& b) { return a.depth > b.depth; });

        // Footprint: the extremes of x/z and y/z over the box around the
        // sphere in view space (z > near plane), which contains it.
        const auto footprint = [&](const EditorRenderSceneRecord& record)
        {
            ScreenRect rect;
            const float r = record.radius;
            const float z0 = view(record.center, basis.forward) - r;
            if (!(z0 > camera.nearPlane) || !std::isfinite(r)) return rect;
            const float z1 = z0 + 2.0f * r;
            const float x = view(record.center, basis.right), y = view(record.center, basis.up);
            const auto low = [&](float value) { return value >= 0.0f ? value / z1 : value / z0; };
            const auto high = [&](float value) { return value >= 0.0f ? value / z0 : value / z1; };
            rect.x0 = low(x - r); rect.x1 = high(x + r);
            rect.y0 = low(y - r); rect.y1 = high(y + r);
            rect.whole = false;
            return rect;
        };
        constexpr std::size_t None = static_cast<std::size_t>(-1);
        auto& runs = transparentRunScratch;
        runs.clear();
        auto& latest = latestRunScratch;
        latest.assign(mainBatches.batches.size(), None);
        auto& itemRuns = itemRunScratch;
        itemRuns.resize(items.size());
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            const TransparentItem& item = items[i];
            const ScreenRect rect = footprint(records.Records()[
                mainBatches.records[mainBatches.batches[item.entry].firstInstance + item.instance]]);
            std::size_t target = latest[item.entry];
            if (target != None && (runs[target].count >= MaximumSortedTransparentInstances ||
                    testHooks.unmergedTransparentRuns ||
                    runs.size() - 1 - target > MaximumTransparentRunLookback))
                target = None;
            if (target != None)
                for (std::size_t later = target + 1; later < runs.size(); ++later)
                    if (runs[later].footprint.Overlaps(rect)) { target = None; break; }
            if (target == None)
            {
                runs.push_back({item.entry, 0, rect});
                target = runs.size() - 1;
                latest[item.entry] = target;
            }
            else runs[target].footprint.Add(rect);
            ++runs[target].count;
            itemRuns[i] = target;
        }
        // Records run by run; instances keep their sorted order in a run.
        lateBatches.batches.reserve(runs.size());
        std::uint32_t first = 0;
        for (const TransparentRun& run : runs)
        {
            EditorRenderBatch batch = mainBatches.batches[run.source];
            batch.firstInstance = first;
            batch.instanceCount = 0;
            lateBatches.batches.push_back(batch);
            lateRunSources.push_back(run.source);
            first += run.count;
        }
        lateBatches.records.resize(items.size());
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            const TransparentItem& item = items[i];
            EditorRenderBatch& run = lateBatches.batches[itemRuns[i]];
            lateBatches.records[run.firstInstance + run.instanceCount++] =
                mainBatches.records[mainBatches.batches[item.entry].firstInstance + item.instance];
        }
        lateSorted = true;
    }

    // Sorted late-pass instances go to a buffer of their own, mapped once
    // just before the late pass.  (Appending them to the frame's instance
    // buffer made its discard map wait for the GPU: 1.1 ms per frame on
    // l01_escape.)  Returns false when the late pass must use the chunked
    // fallback path instead.
    bool UploadLateInstances()
    {
        const std::size_t count = lateBatches.records.size();
        if (count == 0) return true;
        if (count > MaximumSortedTransparentInstances || testHooks.failInstanceMap) return false;
        if (!lateInstanceBuffer)
        {
            D3D11_BUFFER_DESC descriptor{};
            descriptor.ByteWidth = static_cast<UINT>(
                MaximumSortedTransparentInstances * sizeof(InstanceGpuData));
            descriptor.Usage = D3D11_USAGE_DYNAMIC;
            descriptor.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            if (testHooks.failInstanceBufferCreation ||
                FAILED(device->CreateBuffer(&descriptor, nullptr, &lateInstanceBuffer)))
                return false;
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(lateInstanceBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return false;
        auto* output = static_cast<InstanceGpuData*>(mapped.pData);
        for (std::size_t index = 0; index < count; ++index)
            output[index] = records.Instance(lateBatches.records[index]);
        context->Unmap(lateInstanceBuffer.Get(), 0);
        ++diagnostics.instanceMaps;
        diagnostics.instanceBufferBytesUpdated += count * sizeof(InstanceGpuData);
        return true;
    }

    // One WRITE_DISCARD map per frame: main instances at [0, main), shadow
    // instances at [main, main + shadow).  Returns false when the caller must
    // use the chunked fallback path instead.
    bool UploadFrameInstances()
    {
        const std::size_t mainCount = mainBatches.records.size();
        const std::size_t shadowCount = shadowBatches.records.size();
        const std::size_t total = mainCount + shadowCount;
        shadowInstanceBase = static_cast<UINT>(mainCount);
        if (total == 0) return true;
        if (!EnsureInstanceCapacity(total))
        { ++diagnostics.instanceBufferFailures; return false; }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (testHooks.failInstanceMap || FAILED(context->Map(instanceBuffer.Get(), 0,
                D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        { ++diagnostics.instanceBufferFailures; return false; }
        auto* output = static_cast<InstanceGpuData*>(mapped.pData);
        for (std::size_t index = 0; index < mainCount; ++index)
            output[index] = records.Instance(mainBatches.records[index]);
        for (std::size_t index = 0; index < shadowCount; ++index)
            output[mainCount + index] = records.Instance(shadowBatches.records[index]);
        context->Unmap(instanceBuffer.Get(), 0);
        ++diagnostics.instanceMaps;
        diagnostics.instanceBufferBytesUpdated += total * sizeof(InstanceGpuData);
        return true;
    }

    // Draws `count` instances of `batch` for each index range that `range`
    // accepts (it binds that range's state and returns start and count).
    // The bulk path offsets StartInstanceLocation; the fallback path maps the
    // fixed chunk buffer once per chunk (chunk size 1 reproduces per-object
    // submission) and draws every range from it.  `draws` receives the
    // number of API draw calls issued.  `bulkInstances` replaces the frame's
    // instance buffer on the bulk path (late-pass copies).
    template <typename Range>
    bool DrawBatchRanges(const Geometry& resource,
        const EditorRenderBatchCollection& collection, const EditorRenderBatch& batch,
        std::size_t count, UINT bulkBase, bool bulk, std::size_t chunkSize,
        std::size_t rangeCount, Range&& range, std::size_t& draws,
        ID3D11Buffer* bulkInstances = nullptr)
    {
        draws = 0;
        const UINT strides[] = {sizeof(MeshVertex), sizeof(InstanceGpuData)};
        const UINT offsets[] = {0, 0};
        UINT start = 0, indexCount = 0;
        if (bulk)
        {
            ID3D11Buffer* buffers[] = {resource.vertices.Get(),
                bulkInstances ? bulkInstances : instanceBuffer.Get()};
            context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
            context->IASetIndexBuffer(resource.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
            for (std::size_t index = 0; index < rangeCount; ++index)
            {
                if (!range(index, start, indexCount) || indexCount == 0) continue;
                context->DrawIndexedInstanced(indexCount, static_cast<UINT>(count),
                    start, 0, bulkBase + batch.firstInstance);
                ++draws;
            }
            return true;
        }
        ID3D11Buffer* buffers[] = {resource.vertices.Get(), chunkInstanceBuffer.Get()};
        context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
        context->IASetIndexBuffer(resource.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
        for (std::size_t first = 0; first < count; first += chunkSize)
        {
            const std::size_t chunk = (std::min)(chunkSize, count - first);
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(context->Map(chunkInstanceBuffer.Get(), 0,
                    D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return false;
            WriteInstances(static_cast<InstanceGpuData*>(mapped.pData), collection,
                batch, first, chunk);
            context->Unmap(chunkInstanceBuffer.Get(), 0);
            ++diagnostics.instanceMaps;
            ++diagnostics.instanceFallbackChunks;
            diagnostics.instanceBufferBytesUpdated += chunk * sizeof(InstanceGpuData);
            for (std::size_t index = 0; index < rangeCount; ++index)
            {
                if (!range(index, start, indexCount) || indexCount == 0) continue;
                context->DrawIndexedInstanced(indexCount, static_cast<UINT>(chunk),
                    start, 0, 0);
                ++draws;
            }
        }
        return true;
    }

    bool DrawBatchInstances(const Geometry& resource,
        const EditorRenderBatchCollection& collection, const EditorRenderBatch& batch,
        std::size_t count, UINT bulkBase, bool bulk, std::size_t chunkSize,
        std::size_t& draws)
    {
        return DrawBatchRanges(resource, collection, batch, count, bulkBase, bulk,
            chunkSize, 1, [&](std::size_t, UINT& start, UINT& indexCount)
            { start = 0; indexCount = resource.indexCount; return true; }, draws);
    }

    // Clay, wireframe and clay shadows with game-invisible surfaces hidden:
    // every other slot's range, without material state.
    bool DrawVisibleSlots(const Geometry& resource,
        const EditorRenderBatchCollection& collection, const EditorRenderBatch& batch,
        std::size_t count, UINT bulkBase, bool bulk, std::size_t chunkSize,
        std::size_t& draws)
    {
        return DrawBatchRanges(resource, collection, batch, count, bulkBase, bulk,
            chunkSize, resource.slots.size(), [&](std::size_t index, UINT& start, UINT& indexCount)
            {
                const MaterialSlot& slot = resource.slots[index];
                if (slot.material.gameInvisible) return false;
                start = slot.startIndex; indexCount = slot.indexCount;
                return true;
            }, draws);
    }

    void DrawOverlayLines(const EditorRenderOverlayBatch& overlay,
        bool depthTest)
    {
        std::vector<OverlayVertex>& vertices = overlayScratch;
        vertices.clear();
        vertices.reserve((std::min)(overlay.lines.size()*2,
            MaximumOverlayVertices));
        for(const auto& line:overlay.lines)
        {
            if(line.depthTest!=depthTest || vertices.size()+2>MaximumOverlayVertices)
                continue;
            const XMFLOAT4 color=OverlayColor(line.style);
            vertices.push_back({{line.first.x,line.first.y,line.first.z},color});
            vertices.push_back({{line.second.x,line.second.y,line.second.z},color});
        }
        if(vertices.empty()) return;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(context->Map(overlayVertices.Get(),0,D3D11_MAP_WRITE_DISCARD,
                0,&mapped))) return;
        std::memcpy(mapped.pData,vertices.data(),vertices.size()*sizeof(vertices[0]));
        context->Unmap(overlayVertices.Get(),0);
        const UINT stride=sizeof(OverlayVertex),offset=0;
        ID3D11Buffer* buffer=overlayVertices.Get();
        context->IASetInputLayout(overlayInputLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        context->IASetVertexBuffers(0,1,&buffer,&stride,&offset);
        context->IASetIndexBuffer(nullptr,DXGI_FORMAT_UNKNOWN,0);
        context->VSSetShader(overlayVertexShader.Get(),nullptr,0);
        context->PSSetShader(overlayPixelShader.Get(),nullptr,0);
        context->OMSetDepthStencilState(depthTest?depthReadState.Get():
            depthOffState.Get(),0);
        context->RSSetState(solidNoCull.Get());
        context->Draw(static_cast<UINT>(vertices.size()),0);
        ++diagnostics.overlayDrawCalls;
        diagnostics.overlayPrimitives+=vertices.size()/2;
    }

    void DrawLabels(const EditorRenderOverlayBatch& overlay)
    {
        if(overlay.labels.empty() || !labelTexture || viewportWidth<=0 ||
            viewportHeight<=0) return;
        bool created=false;
        if(!labelSurface.Ensure(viewportWidth,viewportHeight,created)) return;
        const RECT viewport{0,0,viewportWidth,viewportHeight};
        if(created) labelRegions.assign(1,viewport);
        HDC dc=labelSurface.Dc();
        // Only pixels inside label extents change.  The DIB and the texture
        // are zero outside the previous frame's regions, so clearing and
        // uploading previous plus current regions reproduces a full rewrite.
        labelCurrent.clear();
        // Many labels cover most of the viewport, and measuring each one
        // (several microseconds per GetTextExtentPoint32A) costs more than
        // the smaller region would save.
        if(testHooks.fullViewportLabels || overlay.labels.size()>MaximumLabelRegions)
            labelCurrent.push_back(viewport);
        else
            for(const auto& label:overlay.labels)
            {
                SIZE size{};
                GetTextExtentPoint32A(dc,label.text.c_str(),
                    static_cast<int>(label.text.size()),&size);
                const LONG x=static_cast<int>(label.screenX);
                const LONG y=static_cast<int>(label.screenY);
                RECT region{x-labelSurface.PadX(),y-labelSurface.PadY(),
                    x+size.cx+labelSurface.PadX(),y+size.cy+labelSurface.PadY()};
                if(IntersectRect(&region,&region,&viewport))
                    labelCurrent.push_back(region);
            }
        MergeLabelRegions(labelCurrent);
        labelDirty=labelRegions;
        labelDirty.insert(labelDirty.end(),labelCurrent.begin(),labelCurrent.end());
        MergeLabelRegions(labelDirty);
        std::uint32_t* pixels=labelSurface.Pixels();
        const std::size_t pitch=static_cast<std::size_t>(viewportWidth);
        for(const RECT& region:labelDirty)
            for(LONG y=region.top;y<region.bottom;++y)
                std::memset(pixels+y*pitch+region.left,0,
                    static_cast<std::size_t>(region.right-region.left)*4);
        for(const auto& label:overlay.labels)
        {
            SetTextColor(dc,label.selected?RGB(255,145,55):RGB(220,225,230));
            TextOutA(dc,static_cast<int>(label.screenX),
                static_cast<int>(label.screenY),label.text.c_str(),
                static_cast<int>(label.text.size()));
        }
        GdiFlush();
        // Text lands only inside the current regions; the rest of the dirty
        // area is zero, which the alpha conversion leaves unchanged.
        for(const RECT& region:labelCurrent)
            for(LONG y=region.top;y<region.bottom;++y)
            {
                std::uint32_t* row=pixels+y*pitch;
                for(LONG x=region.left;x<region.right;++x)
                {
                    const std::uint32_t rgb=row[x]&0x00ffffffu;
                    const std::uint32_t b=rgb&255u,g=(rgb>>8)&255u,r=(rgb>>16)&255u;
                    row[x]=rgb|((std::max)({r,g,b})<<24);
                }
            }
        for(const RECT& region:labelDirty)
        {
            const D3D11_BOX box{static_cast<UINT>(region.left),
                static_cast<UINT>(region.top),0,static_cast<UINT>(region.right),
                static_cast<UINT>(region.bottom),1};
            context->UpdateSubresource(labelTexture.Get(),0,&box,
                pixels+region.top*pitch+region.left,static_cast<UINT>(pitch*4),0);
            diagnostics.labelPixelsUpdated+=static_cast<std::size_t>(
                region.right-region.left)*(region.bottom-region.top);
        }
        diagnostics.labelRegionsUpdated=labelDirty.size();
        labelRegions.swap(labelCurrent);
        const UINT stride=sizeof(ScreenVertex),offset=0;
        ID3D11Buffer* buffer=screenVertices.Get();
        context->IASetInputLayout(screenInputLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->IASetVertexBuffers(0,1,&buffer,&stride,&offset);
        context->VSSetShader(screenVertexShader.Get(),nullptr,0);
        context->PSSetShader(screenPixelShader.Get(),nullptr,0);
        ID3D11ShaderResourceView* view=labelView.Get();
        ID3D11SamplerState* sampler=labelSampler.Get();
        context->PSSetShaderResources(0,1,&view);
        context->PSSetSamplers(0,1,&sampler);
        context->OMSetDepthStencilState(depthOffState.Get(),0);
        const float blendFactor[4]{};
        context->OMSetBlendState(alphaBlend.Get(),blendFactor,0xffffffffu);
        context->Draw(6,0);
        context->OMSetBlendState(nullptr,blendFactor,0xffffffffu);
        ID3D11ShaderResourceView* nullView=nullptr;
        context->PSSetShaderResources(0,1,&nullView);
        ++diagnostics.overlayDrawCalls;
    }

    // Reads the oldest timer set.  Windowed frames never block; offscreen
    // frames wait so CPU submission cannot run unboundedly ahead of the GPU.
    void CollectGpuTimer(GpuTimer& timer)
    {
        if (!timer.pending) return;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
        HRESULT result = S_FALSE;
        for (;;)
        {
            result = context->GetData(timer.disjoint.Get(), &disjoint,
                sizeof(disjoint), offscreen ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (result != S_FALSE || !offscreen) break;
            Sleep(0);
        }
        if (result != S_OK) return;
        timer.pending = false;
        UINT64 stamps[4]{};
        ID3D11Query* queries[] = {timer.begin.Get(), timer.shadow.Get(),
            timer.main.Get(), timer.end.Get()};
        for (int index = 0; index < 4; ++index)
            if (context->GetData(queries[index], &stamps[index], sizeof(UINT64),
                    D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
                return;
        if (disjoint.Disjoint || disjoint.Frequency == 0) return;
        const double scale = 1000.0 / static_cast<double>(disjoint.Frequency);
        lastGpu.valid = true;
        lastGpu.shadow = static_cast<double>(stamps[1] - stamps[0]) * scale;
        lastGpu.main = static_cast<double>(stamps[2] - stamps[1]) * scale;
        lastGpu.overlay = static_cast<double>(stamps[3] - stamps[2]) * scale;
        lastGpu.total = static_cast<double>(stamps[3] - stamps[0]) * scale;
    }

    bool Render(const EditorViewportState& state,
        const EditorD3D11RenderOptions& options,
        const EditorRenderOverlayBatch& overlay)
    {
        const auto start = Clock::now();
        diagnostics = {};
        diagnostics.initialized = device != nullptr;
        diagnostics.usingWarp = usingWarp; diagnostics.offscreen = offscreen;
        diagnostics.status = status;
        diagnostics.submissionMode = options.submissionMode;
        diagnostics.workingSetAssets = workingSet.Statistics().uniqueAssets;
        diagnostics.normalInputLayout="stride=32 POSITION@0 NORMAL@12 TEXCOORD0@24; instance stride=160 @slot1";
        diagnostics.texturedPreview = options.texturedPreview;
        ++frameIndex;
        // A different game-data root changes every material and texture.
        if (CurrentRootGeneration() != materialRootGeneration)
        {
            ClearTextures();
            ClearGeometry();
            materialRootGeneration = CurrentRootGeneration();
        }
        if (textureSet && textureSet->Generation() != textureSetGeneration)
        {
            textureSetGeneration = textureSet->Generation();
            ++materialEpoch;
        }
        diagnostics.residentAssets = geometry.size(); diagnostics.gpuBytes = gpuBytes;
        const auto& recordStatistics = records.Statistics();
        diagnostics.totalSceneInstances = recordStatistics.sceneInstances;
        diagnostics.meshRecords = recordStatistics.meshRecords;
        diagnostics.recordAssets = recordStatistics.uniqueAssets;
        diagnostics.excludedHidden = recordStatistics.hidden;
        diagnostics.excludedWithoutAsset = recordStatistics.withoutAsset;
        diagnostics.excludedSkeletal = recordStatistics.skeletalDeferred;
        diagnostics.excludedUnsupported = recordStatistics.nonStaticOrUnsupported;
        diagnostics.excludedInvalid = recordStatistics.invalidBounds +
            recordStatistics.invalidTransform;
        diagnostics.mirroredInstances = recordStatistics.mirrored;
        diagnostics.recordBuildMilliseconds = recordBuildMilliseconds;
        diagnostics.instanceCapacity = instanceCapacity;
        if (!device || !renderTarget || state.width <= 0 || state.height <= 0)
            return false;

        GpuTimer* timer = nullptr;
        if (gpuTimingAvailable)
        {
            timer = &gpuTimers[gpuTimerIndex];
            gpuTimerIndex = (gpuTimerIndex + 1) % gpuTimers.size();
            CollectGpuTimer(*timer);
            context->Begin(timer->disjoint.Get());
            context->End(timer->begin.Get());
        }

        // EPrefs.scene_clear_color default, DEFAULT_CLEARCOLOR 0x00555555
        // (Editors/ECore/Editor/Device.h): empty space reads as background,
        // not as a dark surface.
        const float clear[] = {85.0f / 255.0f, 85.0f / 255.0f, 85.0f / 255.0f, 1.0f};
        context->OMSetRenderTargets(1, renderTarget.GetAddressOf(), depthView.Get());
        context->ClearRenderTargetView(renderTarget.Get(), clear);
        context->ClearDepthStencilView(depthView.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        D3D11_VIEWPORT viewport{0, 0, static_cast<float>(state.width),
            static_cast<float>(state.height), 0.0f, 1.0f};
        context->RSSetViewports(1, &viewport);
        context->OMSetDepthStencilState(depthState.Get(), 0);
        ID3D11Buffer* frameBuffers[] = {frameConstants.Get()};
        context->VSSetConstantBuffers(0, 1, frameBuffers);
        context->PSSetConstantBuffers(0, 1, frameBuffers);
        FrameConstants frameData;
        const auto matrix=BuildEditorViewProjectionMatrix(
            MakeEditorRenderFrameContext(state));
        std::memcpy(&frameData.viewProjection,matrix.data(),sizeof(matrix));

        const EditorSolidShadingMode effectiveMode=options.shadedMeshes?
            options.shadingMode:EditorSolidShadingMode::Unlit;
        const bool wantShadows = options.shadows && options.filledMeshes &&
            effectiveMode==EditorSolidShadingMode::SmoothSolidShadows;

        // Main pass: frustum and projected-size culling over cached records.
        EditorRenderBatchOptions mainOptions;
        mainOptions.pass=EditorRenderBatchPass::Main;
        mainOptions.backfaceCulling=options.backfaceCulling;
        mainOptions.isolateSelected=options.isolateSelected;
        mainOptions.smallObjectCulling=options.smallObjectCulling;
        mainOptions.smallObjectPixels=options.smallObjectPixels;
        mainOptions.maximumInstances=MaximumMainInstances;
        BuildEditorRenderBatches(records, state, mainOptions, mainBatches);
        const auto& mainStatistics = mainBatches.statistics;
        diagnostics.mainCullMilliseconds = mainStatistics.cullMilliseconds;
        diagnostics.mainBatchMilliseconds = mainStatistics.batchMilliseconds;
        diagnostics.culledFrustum = mainStatistics.culledFrustum;
        diagnostics.smallObjectsCulled = mainStatistics.culledSmall;
        diagnostics.culledIsolated = mainStatistics.culledIsolated;
        diagnostics.culledInstances = mainStatistics.culledFrustum +
            mainStatistics.culledSmall;
        diagnostics.mainTruncated = mainStatistics.truncatedByBudget;
        diagnostics.mainBatches = mainStatistics.batches;
        diagnostics.largestMainBatch = mainStatistics.largestBatch;

        // The shadow volume always uses the same key direction as lighting.
        const auto& lighting=options.studioLighting;
        const bool libraryRig = lighting.rig == EditorLightingRig::LibraryPreview;
        const float ambient = (std::clamp)(lighting.ambientStrength, 0.0f, 1.0f);
        const EditorWireframeVector3 lightDirection = ComputeEditorKeyLightDirection(
            state, libraryRig ? EditorLibraryKeyDirection : lighting.keyDirection,
            !libraryRig && options.keyLightFollowsCamera);
        frameData.lightDirectionKey = {lightDirection.x, lightDirection.y,
            lightDirection.z, libraryRig ? EditorLibraryKeyIntensity : 1.0f - ambient};
        frameData.fillLight = {EditorLibraryFillDirection.x, EditorLibraryFillDirection.y,
            EditorLibraryFillDirection.z, libraryRig ? EditorLibraryFillIntensity : 0.0f};
        XMStoreFloat4x4(&frameData.lightViewProjection, XMMatrixIdentity());
        shadowBatches.Clear();
        if (wantShadows)
        {
            const auto selectionStarted = Clock::now();
            const EditorShadowVolume volume = ComputeEditorShadowVolume(state,
                lightDirection, ShadowFocusDistance, ShadowCasterDistance,
                ShadowMapSize);
            EditorRenderBatchOptions shadowOptions;
            shadowOptions.pass=EditorRenderBatchPass::Shadow;
            shadowOptions.isolateSelected=options.isolateSelected;
            shadowOptions.shadowCasterDistance=options.shadowCasterDistance;
            shadowOptions.shadowSmallObjectWorldSize=options.shadowSmallObjectWorldSize;
            shadowOptions.maximumInstances=(std::clamp)(
                options.maximumShadowCasterInstances, std::size_t{1},
                MaximumShadowCasterInstances);
            shadowOptions.shadowVolume=&volume;
            if (volume.valid)
            {
                BuildEditorRenderBatches(records, state, shadowOptions, shadowBatches);
                std::memcpy(&frameData.lightViewProjection, volume.viewProjection.data(),
                    sizeof(volume.viewProjection));
                diagnostics.shadowWorldSize = volume.halfWidth * 2.0f;
                diagnostics.shadowTexelWorldSize = volume.texelWorldSize;
            }
            const auto& shadowStatistics = shadowBatches.statistics;
            diagnostics.shadowSelectionMilliseconds =
                Milliseconds(selectionStarted, Clock::now()) -
                shadowStatistics.batchMilliseconds;
            diagnostics.shadowBatchMilliseconds = shadowStatistics.batchMilliseconds;
            diagnostics.shadowCandidates = shadowStatistics.acceptedInstances;
            diagnostics.shadowCulledVolume = shadowStatistics.culledShadowVolume;
            diagnostics.shadowCulledDistance = shadowStatistics.culledShadowDistance;
            diagnostics.shadowCulledSmall = shadowStatistics.culledShadowSmall;
            diagnostics.shadowTruncated = shadowStatistics.truncatedByBudget;
            diagnostics.shadowBatches = shadowStatistics.batches;
            diagnostics.largestShadowBatch = shadowStatistics.largestBatch;
        }
        const bool useShadows = wantShadows && !shadowBatches.records.empty() &&
            shadowDepthView;
        diagnostics.shadowsEnabled=useShadows;
        frameData.hemisphereAndWrap={libraryRig ? 0.0f : ambient,
            libraryRig ? 0.0f : ambient * lighting.groundAmbientRatio,
            lighting.wrappedDiffuse, lighting.specularStrength};
        frameData.specularAndMode={lighting.specularPower,
            lighting.specularEnabled && !libraryRig ? 1.0f : 0.0f,
            static_cast<float>(effectiveMode),static_cast<float>(options.debugMode)};
        frameData.cameraAndShadow={state.camera.x,state.camera.y,state.camera.z,
            useShadows?1.0f:0.0f};
        frameData.shadowParameters={1.0f/static_cast<float>(ShadowMapSize),
            0.0005f,libraryRig ? 1.0f : 0.0f,
            static_cast<float>(options.texturedPreview ? options.materialDebug :
                EditorMaterialDebugMode::Off)};
        diagnostics.materialDebug = options.texturedPreview ? options.materialDebug :
            EditorMaterialDebugMode::Off;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(frameConstants.Get(), 0,
                D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
        *static_cast<FrameConstants*>(mapped.pData) = frameData;
        context->Unmap(frameConstants.Get(), 0);

        // Geometry upload budget: visible batches (selected, then nearest),
        // then shadow casters, then the rest of the active working set.  The
        // CPU cache is only queried; nothing is decoded here.
        uploadPhaseStarted = Clock::now();
        for (const EditorRenderBatch& batch : mainBatches.batches)
            UploadIfNeeded(records.AssetId(batch.key.assetSlot));
        if (useShadows)
            for (const EditorRenderBatch& batch : shadowBatches.batches)
                UploadIfNeeded(records.AssetId(batch.key.assetSlot));
        for (const auto& entry : workingSet.Entries())
        {
            if (!UploadBudgetAvailable()) break;
            if (entry.staticGeometry) UploadIfNeeded(entry.assetId);
        }
        diagnostics.geometryUploadMilliseconds = Milliseconds(uploadPhaseStarted, Clock::now());

        // Textured preview: settle every visible material slot (selected and
        // nearest batches first), then alpha-tested shadow casters.  Texture
        // requests carry that order as their priority; uploads have their own
        // per-frame budget.
        const bool textured = options.texturedPreview && options.filledMeshes;
        const bool hideInvisible = !options.drawGameInvisibleSurfaces;
        textureUploadStarted = Clock::now();
        if (textured)
        {
            std::uint32_t rank = 0;
            for (const EditorRenderBatch& batch : mainBatches.batches)
            {
                ++rank;
                const auto found = geometry.find(records.AssetId(batch.key.assetSlot));
                if (found == geometry.end()) continue;
                for (MaterialSlot& slot : found->second.slots)
                    ResolveSlot(slot, batch.containsSelected, rank);
            }
            if (useShadows)
                for (const EditorRenderBatch& batch : shadowBatches.batches)
                {
                    ++rank;
                    const auto found = geometry.find(records.AssetId(batch.key.assetSlot));
                    if (found == geometry.end()) continue;
                    for (MaterialSlot& slot : found->second.slots)
                        if (slot.category == 1) ResolveSlot(slot, false, rank);
                }
        }
        // s0 wraps (D3DTADDRESS_WRAP, the historical stage default); s2
        // clamps for stages that set D3DTADDRESS_CLAMP.
        ID3D11SamplerState* wrapState = MaterialSampler(options.textureFilter,
            options.mipmaps, false);
        ID3D11SamplerState* clampState = MaterialSampler(options.textureFilter,
            options.mipmaps, true);
        context->PSSetSamplers(0, 1, &wrapState);
        context->PSSetSamplers(2, 1, &clampState);
        diagnostics.textureFilter = options.textureFilter;
        diagnostics.mipmapsEnabled = options.mipmaps;
        diagnostics.samplerCreations = samplerCreations;

        const bool perObject =
            options.submissionMode == EditorD3D11SubmissionMode::PerObjectDiagnostic;
        if (!useShadows) shadowBatches.Clear();
        const auto latePassStarted = Clock::now();
        BuildLatePass(state, textured);
        diagnostics.latePassBuildMilliseconds = Milliseconds(latePassStarted, Clock::now());
        const auto instanceStarted = Clock::now();
        const bool bulk = !perObject && UploadFrameInstances();
        diagnostics.usingFallbackInstancing = !perObject && !bulk;
        const std::size_t chunkSize = perObject ? 1 : FallbackChunkInstances;
        diagnostics.instanceUploadMilliseconds = Milliseconds(instanceStarted, Clock::now());
        diagnostics.instanceCapacity = instanceCapacity;
        diagnostics.instanceBufferGrowths = instanceBufferGrowths;

        if (useShadows)
        {
            ID3D11ShaderResourceView* nullShadow = nullptr;
            context->PSSetShaderResources(1, 1, &nullShadow);
            context->OMSetRenderTargets(0, nullptr, shadowDepthView.Get());
            context->ClearDepthStencilView(shadowDepthView.Get(),
                D3D11_CLEAR_DEPTH, 1.0f, 0);
            D3D11_VIEWPORT shadowViewport{0, 0,
                static_cast<float>(ShadowMapSize),
                static_cast<float>(ShadowMapSize), 0.0f, 1.0f};
            context->RSSetViewports(1, &shadowViewport);
            context->RSSetState(shadowRasterizer.Get());
            context->OMSetDepthStencilState(depthState.Get(), 0);
            context->IASetInputLayout(shadowInputLayout.Get());
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(shadowVertexShader.Get(), nullptr, 0);
            context->PSSetShader(nullptr, nullptr, 0);
            BoundState shadowBound;
            shadowBound.rasterizer = shadowRasterizer.Get();
            diagnostics.shadowReceivers=mainBatches.records.size();
            const auto shadowSubmitStarted=Clock::now();
            std::size_t shadowBatchesDrawn=0;
            for (const EditorRenderBatch& batch : shadowBatches.batches)
            {
                if(shadowBatchesDrawn>=MaximumShadowBatches)
                {
                    ++diagnostics.shadowBatchesSkipped;
                    diagnostics.shadowInstancesSkipped+=batch.instanceCount;
                    continue;
                }
                const auto found = geometry.find(records.AssetId(batch.key.assetSlot));
                if (found == geometry.end()) continue;
                const Geometry& resource = found->second;
                // Textured: blended surfaces cast no shadow; alpha-tested
                // ones cast their cutouts once their texture is resident.
                const UINT casterIndices = textured ? resource.casterIndexCount :
                    resource.indexCount;
                if (casterIndices == 0) continue;
                // Batches are priority ordered and instances inside a batch
                // are nearest-first, so the triangle budget trims far casters.
                const std::size_t triangles=(std::max)(std::size_t{1},
                    static_cast<std::size_t>(casterIndices/3));
                const std::size_t remaining=MaximumShadowTriangles-
                    diagnostics.shadowTrianglesSubmitted;
                const std::size_t count=(std::min)(
                    static_cast<std::size_t>(batch.instanceCount),remaining/triangles);
                diagnostics.shadowInstancesSkipped+=batch.instanceCount-count;
                if(count==0){++diagnostics.shadowBatchesSkipped;continue;}
                std::size_t draws=0;
                const bool drawn = !textured ?
                    (hideInvisible && resource.gameInvisible ?
                        DrawVisibleSlots(resource,shadowBatches,batch,count,
                            shadowInstanceBase,bulk,chunkSize,draws) :
                        DrawBatchInstances(resource,shadowBatches,batch,count,
                            shadowInstanceBase,bulk,chunkSize,draws)) :
                    DrawBatchRanges(resource,shadowBatches,batch,count,shadowInstanceBase,
                        bulk,chunkSize,resource.slots.size()+1,
                        [&](std::size_t index, UINT& first, UINT& indexCount)
                        {
                            ID3D11PixelShader* wanted = nullptr;
                            if (index == 0) { first = 0; indexCount = resource.opaqueIndexCount; }
                            else
                            {
                                const MaterialSlot& slot = resource.slots[index - 1];
                                if (slot.category != 1 || slot.material.gameInvisible) return false;
                                first = slot.startIndex; indexCount = slot.indexCount;
                                if (slot.display == SlotDisplay::Textured)
                                {
                                    wanted = shadowCutoutPixelShader.Get();
                                    BindSlot(slot, nullptr, shadowBound);
                                    ++diagnostics.shadowCutoutDraws;
                                }
                            }
                            if (wanted != shadowBound.pixelShader)
                            {
                                context->PSSetShader(wanted, nullptr, 0);
                                shadowBound.pixelShader = wanted;
                            }
                            return true;
                        }, draws);
                diagnostics.shadowDrawCalls+=draws;
                if(!drawn) { ++diagnostics.instanceBufferFailures; continue; }
                ++shadowBatchesDrawn;
                diagnostics.shadowCasters+=count;
                diagnostics.shadowTrianglesSubmitted+=triangles*count;
            }
            diagnostics.shadowSubmissionMilliseconds=
                Milliseconds(shadowSubmitStarted, Clock::now());
            diagnostics.shadowMapSize = ShadowMapSize;
        }
        if (timer) context->End(timer->shadow.Get());

        context->OMSetRenderTargets(1, renderTarget.GetAddressOf(), depthView.Get());
        context->RSSetViewports(1, &viewport);
        context->OMSetDepthStencilState(depthState.Get(), 0);
        context->IASetInputLayout(inputLayout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertexShader.Get(), nullptr, 0);
        context->PSSetShader(pixelShader.Get(), nullptr, 0);
        ID3D11ShaderResourceView* shadowView = shadowResourceView.Get();
        ID3D11SamplerState* shadowState = shadowSampler.Get();
        context->PSSetShaderResources(1, 1, &shadowView);
        context->PSSetSamplers(1, 1, &shadowState);

        // Blended slots are drawn after every opaque and cutout slot, far
        // batches first, without depth writes.
        std::vector<std::pair<std::size_t, Geometry*>>& blendBatches = blendScratch;
        blendBatches.clear();
        // Geometry of every main batch whose late slots were deferred.
        std::vector<Geometry*>& lateGeometry = lateGeometryScratch;
        lateGeometry.assign(mainBatches.batches.size(), nullptr);
        auto drawPass = [&](bool wireframe)
        {
            ID3D11Buffer* pass[] = {wireframe ? wirePassConstants.Get() :
                solidPassConstants.Get()};
            context->VSSetConstantBuffers(1, 1, pass);
            BoundState bound;
            bound.material = clayMaterialConstants.Get();
            context->PSSetConstantBuffers(2, 1, &bound.material);
            context->PSSetShaderResources(0, 1, &bound.view);
            context->PSSetShaderResources(2, 1, &bound.detailView);
            const bool materials = textured && !wireframe;
            ID3D11RasterizerState*& boundState = bound.rasterizer;
            const auto submitStarted=Clock::now();
            std::size_t batchesDrawn = 0;
            for (std::size_t batchIndex = 0; batchIndex < mainBatches.batches.size(); ++batchIndex)
            {
                const EditorRenderBatch& batch = mainBatches.batches[batchIndex];
                if (batchesDrawn >= MaximumDrawCalls) break;
                const std::string& assetId = records.AssetId(batch.key.assetSlot);
                const auto found = geometry.find(assetId);
                if (found == geometry.end())
                {
                    if (!wireframe)
                    {
                        ++diagnostics.cacheMisses;
                        diagnostics.fallbackBounds += batch.instanceCount;
                        diagnostics.pendingGeometryInstances += batch.instanceCount;
                    }
                    continue;
                }
                if (!wireframe) ++diagnostics.cacheHits;
                Geometry& resource = found->second;
                if(!wireframe&&batch.containsSelected)
                {
                    if(!resource.normalStatisticsReady)
                        ComputeNormalStatistics(resource, assetId);
                    diagnostics.selectedNormalCount=resource.normalCount;
                    diagnostics.selectedDistinctNormalDirections=
                        resource.distinctNormalDirections;
                    diagnostics.selectedZeroLengthNormals=resource.zeroLengthNormals;
                    diagnostics.selectedNormalMinimum=resource.normalMinimum;
                    diagnostics.selectedNormalMaximum=resource.normalMaximum;
                    diagnostics.selectedNormalAverage=resource.normalAverage;
                }
                ID3D11RasterizerState* wanted = wireframe ? wireNoCull.Get() :
                    BatchRasterizer(batch);
                std::size_t draws = 0;
                bool drawn = false;
                if (!materials)
                {
                    if (wanted != boundState)
                    { context->RSSetState(wanted); boundState = wanted; }
                    drawn = hideInvisible && resource.gameInvisible ?
                        DrawVisibleSlots(resource, mainBatches, batch, batch.instanceCount, 0,
                            bulk, chunkSize, draws) :
                        DrawBatchInstances(resource, mainBatches, batch,
                            batch.instanceCount, 0, bulk, chunkSize, draws);
                }
                else
                {
                    bool blended = false;
                    drawn = DrawBatchRanges(resource, mainBatches, batch,
                        batch.instanceCount, 0, bulk, chunkSize, resource.slots.size(),
                        [&](std::size_t index, UINT& first, UINT& indexCount)
                        {
                            const MaterialSlot& slot = resource.slots[index];
                            if (slot.material.gameInvisible)
                            {
                                ++diagnostics.gameInvisibleSlots;
                                if (hideInvisible) { ++diagnostics.gameInvisibleSlotsSkipped; return false; }
                            }
                            if (slot.category == 2) { blended = true; return false; }
                            BindSlot(slot, wanted, bound);
                            first = slot.startIndex; indexCount = slot.indexCount;
                            return true;
                        }, draws);
                    diagnostics.materialDraws += draws;
                    if (drawn) CountSlots(resource, false);
                    if (blended)
                    {
                        blendBatches.emplace_back(batchIndex, &resource);
                        lateGeometry[batchIndex] = &resource;
                    }
                }
                diagnostics.drawCalls += draws;
                if (!wireframe) diagnostics.mainInstancedDrawCalls += draws;
                if (!drawn)
                {
                    ++diagnostics.instanceBufferFailures;
                    if (!wireframe) diagnostics.fallbackBounds += batch.instanceCount;
                    continue;
                }
                ++batchesDrawn;
                if (!wireframe)
                {
                    diagnostics.instancesDrawn += batch.instanceCount;
                    if (effectiveMode!=EditorSolidShadingMode::Unlit)
                        diagnostics.shadedInstances += batch.instanceCount;
                    diagnostics.trianglesSubmitted += static_cast<std::size_t>(
                        resource.indexCount / 3) * batch.instanceCount;
                }
            }
            const double elapsed = Milliseconds(submitStarted, Clock::now());
            if (wireframe) diagnostics.wireframeSubmissionMilliseconds = elapsed;
            else diagnostics.mainSubmissionMilliseconds = elapsed;
        };
        if (options.filledMeshes) drawPass(false);
        if (textured)
        {
            // HOM occluders: CEditableObject::Render draws every edge black
            // (RenderEdge, wireframe, nearer) with its editor\wire fill, in
            // the opaque priority before blended surfaces.  Edges share the
            // fill's depth, so LESS_EQUAL keeps them on top.
            bool edgeStates = false;
            for (const EditorRenderBatch& batch : mainBatches.batches)
            {
                const auto found = geometry.find(records.AssetId(batch.key.assetSlot));
                if (found == geometry.end() || !found->second.homOccluder) continue;
                if (!edgeStates)
                {
                    ID3D11Buffer* pass[] = {homEdgePassConstants.Get()};
                    context->VSSetConstantBuffers(1, 1, pass);
                    context->RSSetState(wireNoCull.Get());
                    context->PSSetShader(flatPixelShader.Get(), nullptr, 0);
                    edgeStates = true;
                }
                std::size_t draws = 0;
                if (DrawBatchInstances(found->second, mainBatches, batch,
                        batch.instanceCount, 0, bulk, chunkSize, draws))
                    diagnostics.homOccluderInstances += batch.instanceCount;
                diagnostics.homEdgeDrawCalls += draws;
                diagnostics.drawCalls += draws;
            }
            if (edgeStates)
            {
                // The late pass keeps the solid pass's instance colors.
                ID3D11Buffer* pass[] = {solidPassConstants.Get()};
                context->VSSetConstantBuffers(1, 1, pass);
                context->PSSetShader(pixelShader.Get(), nullptr, 0);
            }
        }
        if (!blendBatches.empty())
        {
            // Late pass: blended slots and slots whose editor path disables
            // depth test or write, after every opaque and cutout slot.
            // Instances are drawn far to near by the view depth of their
            // bounding-sphere centre; triangles inside an instance keep their
            // order (no per-triangle sorting).  Each run built by
            // BuildLatePass is one instanced draw over the sorted copies in
            // lateInstanceBuffer.  Above the limit, whole batches are ordered
            // by their nearest instance instead.
            const auto blendStarted = Clock::now();
            const float blendFactor[4]{};
            BoundState bound;
            bound.transparent = true;
            const auto drawLate = [&](const Geometry& resource,
                const EditorRenderBatchCollection& collection, const EditorRenderBatch& batch,
                bool lateBulk, ID3D11Buffer* instances)
            {
                ID3D11RasterizerState* wanted = BatchRasterizer(batch);
                std::size_t draws = 0;
                DrawBatchRanges(resource, collection, batch, batch.instanceCount, 0, lateBulk,
                    chunkSize, resource.slots.size(),
                    [&](std::size_t index, UINT& first, UINT& indexCount)
                    {
                        const MaterialSlot& slot = resource.slots[index];
                        if (slot.category != 2 || (hideInvisible && slot.material.gameInvisible))
                            return false;
                        BindSlot(slot, wanted, bound);
                        first = slot.startIndex; indexCount = slot.indexCount;
                        return true;
                    }, draws, instances);
                diagnostics.materialDraws += draws;
                diagnostics.blendDrawCalls += draws;
                diagnostics.drawCalls += draws;
                diagnostics.mainInstancedDrawCalls += draws;
            };
            if (lateSorted)
            {
                const bool lateBulk = bulk && UploadLateInstances();
                for (std::size_t run = 0; run < lateBatches.batches.size(); ++run)
                {
                    // Batches the main pass did not draw stay undrawn here.
                    const Geometry* resource = lateGeometry[lateRunSources[run]];
                    if (!resource) continue;
                    drawLate(*resource, lateBatches, lateBatches.batches[run], lateBulk,
                        lateInstanceBuffer.Get());
                    diagnostics.sortedTransparentInstances += lateBatches.batches[run].instanceCount;
                    ++diagnostics.transparentRuns;
                }
            }
            else
            {
                auto& items = transparentScratch;
                items.clear();
                for (std::size_t entry = 0; entry < blendBatches.size(); ++entry)
                    items.push_back({mainBatches.batches[blendBatches[entry].first].nearestDistance,
                        entry, 0});
                std::stable_sort(items.begin(), items.end(),
                    [](const TransparentItem& a, const TransparentItem& b) { return a.depth > b.depth; });
                for (const TransparentItem& item : items)
                    drawLate(*blendBatches[item.entry].second, mainBatches,
                        mainBatches.batches[blendBatches[item.entry].first], bulk, nullptr);
            }
            for (const auto& entry : blendBatches) CountSlots(*entry.second, true);
            context->OMSetBlendState(nullptr, blendFactor, 0xffffffffu);
            context->OMSetDepthStencilState(depthState.Get(), 0);
            diagnostics.blendBatches = blendBatches.size();
            diagnostics.mainSubmissionMilliseconds += Milliseconds(blendStarted, Clock::now());
        }
        if (options.wireframeOverlay) drawPass(true);
        if (timer) context->End(timer->main.Get());
        const auto overlayStarted = Clock::now();
        DrawOverlayLines(overlay,true);
        DrawOverlayLines(overlay,false);
        const auto labelsStarted = Clock::now();
        DrawLabels(overlay);
        const auto labelsFinished = Clock::now();
        diagnostics.overlayLineMilliseconds = Milliseconds(overlayStarted, labelsStarted);
        diagnostics.labelMilliseconds = Milliseconds(labelsStarted, labelsFinished);
        ID3D11ShaderResourceView* nullShadow = nullptr;
        context->PSSetShaderResources(1, 1, &nullShadow);
        diagnostics.labelsDrawn=overlay.labels.size();
        EvictTextures();
        diagnostics.texturesResident = textures.size();
        diagnostics.textureGpuBytes = textureBytes;
        if (timer)
        {
            context->End(timer->end.Get());
            context->End(timer->disjoint.Get());
            timer->pending = true;
        }
        diagnostics.gpuTimingValid = lastGpu.valid;
        diagnostics.gpuShadowMilliseconds = lastGpu.shadow;
        diagnostics.gpuMainMilliseconds = lastGpu.main;
        diagnostics.gpuOverlayMilliseconds = lastGpu.overlay;
        diagnostics.gpuFrameMilliseconds = lastGpu.total;

        const auto presentStarted = Clock::now();
        HRESULT present = S_OK;
        if (offscreen) context->Flush();
        else present = swapChain->Present(1, 0);
        diagnostics.presentMilliseconds=Milliseconds(presentStarted, Clock::now());
        diagnostics.presentSucceeded = SUCCEEDED(present);
        diagnostics.presentOccluded = present == DXGI_STATUS_OCCLUDED;
        if (SUCCEEDED(present) && !offscreen)
            GetEditorStartupTimeline().RecordOnce(
                EditorStartupPhase::FirstSuccessfulPresent,
                Milliseconds(presentStarted, Clock::now()));
        diagnostics.residentAssets = geometry.size(); diagnostics.gpuBytes = gpuBytes;

        FrameSignature signature;
        signature.recordGeneration = records.Generation();
        signature.deviceGeneration = deviceGeneration;
        signature.width = state.width; signature.height = state.height;
        signature.filledMeshes = options.filledMeshes;
        signature.texturedPreview = options.texturedPreview;
        signature.shadedMeshes = options.shadedMeshes;
        signature.shadows = options.shadows;
        signature.wireframeOverlay = options.wireframeOverlay;
        signature.backfaceCulling = options.backfaceCulling;
        signature.isolateSelected = options.isolateSelected;
        signature.smallObjectCulling = options.smallObjectCulling;
        signature.keyLightFollowsCamera = options.keyLightFollowsCamera;
        signature.shadingMode = static_cast<int>(options.shadingMode);
        signature.debugMode = static_cast<int>(options.debugMode);
        signature.submissionMode = static_cast<int>(options.submissionMode);
        signature.materialDebug = static_cast<int>(options.materialDebug);
        signature.textureFilter = static_cast<int>(options.textureFilter);
        signature.mipmaps = options.mipmaps;
        signature.smallObjectPixels = options.smallObjectPixels;
        signature.shadowCasterDistance = options.shadowCasterDistance;
        signature.shadowSmallObjectWorldSize = options.shadowSmallObjectWorldSize;
        signature.maximumShadowCasterInstances = options.maximumShadowCasterInstances;
        const bool cameraChanged = !haveLastFrame ||
            state.camera.x != lastCamera.x || state.camera.y != lastCamera.y ||
            state.camera.z != lastCamera.z || state.camera.yaw != lastCamera.yaw ||
            state.camera.pitch != lastCamera.pitch;
        diagnostics.recordsRebuilt = !haveLastFrame ||
            lastSignature.recordGeneration != signature.recordGeneration;
        diagnostics.cameraOnlyFrame = haveLastFrame && cameraChanged &&
            signature == lastSignature && diagnostics.uploadsThisFrame == 0 &&
            diagnostics.textureUploadsThisFrame == 0;
        lastCamera = state.camera; lastSignature = signature; haveLastFrame = true;
        diagnostics.cpuFrameMilliseconds = Milliseconds(start, Clock::now());
        if (FAILED(present)) diagnostics.status = "D3D11 present/device failure";
        return SUCCEEDED(present);
    }

    bool ReadPixels(std::vector<std::uint32_t>& pixels, int& width, int& height)
    {
        if (!offscreen || !offscreenTarget) return false;
        if (!readbackTexture)
        {
            D3D11_TEXTURE2D_DESC descriptor{};
            offscreenTarget->GetDesc(&descriptor);
            descriptor.BindFlags = 0; descriptor.MiscFlags = 0;
            descriptor.Usage = D3D11_USAGE_STAGING;
            descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&descriptor, nullptr, &readbackTexture)))
                return false;
        }
        context->CopyResource(readbackTexture.Get(), offscreenTarget.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(readbackTexture.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
            return false;
        width = viewportWidth; height = viewportHeight;
        pixels.resize(static_cast<std::size_t>(width) * height);
        for (int y = 0; y < height; ++y)
            std::memcpy(pixels.data() + static_cast<std::size_t>(y) * width,
                static_cast<const std::uint8_t*>(mapped.pData) +
                    static_cast<std::size_t>(y) * mapped.RowPitch,
                static_cast<std::size_t>(width) * 4);
        context->Unmap(readbackTexture.Get(), 0);
        return true;
    }

    bool Fail(const std::string& message, std::string* reason)
    { diagnostics.status = message; status = message; if (reason) *reason = message; return false; }

    struct GpuTimes { bool valid = false; double shadow = 0, main = 0, overlay = 0, total = 0; };

    HWND hwnd = nullptr; int viewportWidth = 0, viewportHeight = 0;
    bool offscreen = false, usingWarp = false;
    std::string status;
    ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swapChain; ComPtr<ID3D11RenderTargetView> renderTarget;
    ComPtr<ID3D11Texture2D> offscreenTarget, readbackTexture;
    ComPtr<ID3D11Texture2D> depthTexture; ComPtr<ID3D11DepthStencilView> depthView;
    ComPtr<ID3D11VertexShader> vertexShader,shadowVertexShader,
        overlayVertexShader,screenVertexShader;
    ComPtr<ID3D11PixelShader> pixelShader,flatPixelShader,
        overlayPixelShader,screenPixelShader,shadowCutoutPixelShader;
    // Indexed by filter, mipmaps on/off and wrap/clamp.
    std::array<ComPtr<ID3D11SamplerState>, EditorTextureFilterCount * 4> materialSamplers;
    std::size_t samplerCreations = 0;
    ComPtr<ID3D11Buffer> clayMaterialConstants;
    EditorTextureWorkingSet* textureSet = nullptr;
    std::unordered_map<std::string, GpuTexture> textures;
    std::size_t textureBytes = 0;
    // Bumped whenever GPU textures are released or the working set restarts;
    // material slots re-resolve when their epoch differs.
    std::size_t materialEpoch = 1;
    std::size_t materialRootGeneration = 0;
    std::size_t textureSetGeneration = 0;
    std::uint64_t frameIndex = 0;
    Clock::time_point textureUploadStarted;
    std::vector<std::pair<std::size_t, Geometry*>> blendScratch;
    ComPtr<ID3D11InputLayout> inputLayout,shadowInputLayout,overlayInputLayout,
        screenInputLayout;
    ComPtr<ID3D11Buffer> frameConstants,solidPassConstants,wirePassConstants,
        homEdgePassConstants,instanceBuffer,chunkInstanceBuffer,overlayVertices,screenVertices;
    std::size_t instanceCapacity=0, instanceBufferGrowths=0;
    UINT shadowInstanceBase=0;
    Clock::time_point uploadPhaseStarted;
    std::size_t deviceGeneration=0;
    EditorViewportCamera lastCamera;
    FrameSignature lastSignature;
    bool haveLastFrame=false;
    ComPtr<ID3D11DepthStencilState> depthState,depthReadState,depthOffState,depthWriteOnlyState;
    ComPtr<ID3D11BlendState> alphaBlend,additiveBlend,alphaAdditiveBlend,multiplyBlend,
        multiply2xBlend;
    std::vector<TransparentItem> transparentScratch;
    std::vector<TransparentRun> transparentRunScratch;
    std::vector<std::size_t> latestRunScratch;
    std::vector<std::size_t> itemRunScratch;
    // Sorted late pass of the current frame (BuildLatePass): records in draw
    // order, one batch per run, the main batch of each run, and the buffer
    // of their instance copies.
    EditorRenderBatchCollection lateBatches;
    ComPtr<ID3D11Buffer> lateInstanceBuffer;
    std::vector<std::size_t> lateRunSources;
    std::vector<std::size_t> lateSourceScratch;
    std::vector<Geometry*> lateGeometryScratch;
    bool lateSorted = false;
    ComPtr<ID3D11SamplerState> labelSampler;
    ComPtr<ID3D11SamplerState> shadowSampler;
    ComPtr<ID3D11Texture2D> labelTexture;
    ComPtr<ID3D11ShaderResourceView> labelView;
    LabelSurface labelSurface;
    // labelRegions: where the label DIB and texture may be nonzero (the last
    // drawn labels).  The other two are per-frame scratch.
    std::vector<RECT> labelRegions, labelCurrent, labelDirty;
    ComPtr<ID3D11Texture2D> shadowTexture;
    ComPtr<ID3D11DepthStencilView> shadowDepthView;
    ComPtr<ID3D11ShaderResourceView> shadowResourceView;
    ComPtr<ID3D11RasterizerState> solidCull, solidCullMirrored, solidNoCull,
        wireNoCull, shadowRasterizer;
    std::array<GpuTimer, 4> gpuTimers;
    std::size_t gpuTimerIndex = 0;
    bool gpuTimingAvailable = false;
    GpuTimes lastGpu;
    EditorD3D11TestHooks testHooks;
    EditorRenderAssetRegistry* assets = nullptr;
    EditorRenderGeometryCache* cpuCache = nullptr;
    EditorRenderScene scene; EditorRenderAssetWorkingSet workingSet;
    EditorRenderSceneRecords records;
    double recordBuildMilliseconds = 0.0;
    EditorRenderBatchCollection mainBatches, shadowBatches;
    std::vector<OverlayVertex> overlayScratch;
    std::unordered_map<std::string, Geometry> geometry;
    std::size_t gpuBytes = 0; EditorD3D11Diagnostics diagnostics;
};

const char* ToString(EditorTextureFilter value)
{
    switch (value)
    {
    case EditorTextureFilter::Point: return "Point";
    case EditorTextureFilter::Trilinear: return "Trilinear";
    case EditorTextureFilter::HistoricalTrilinear: return "Trilinear, LOD bias -1 (build 1935)";
    case EditorTextureFilter::Anisotropic4: return "Anisotropic 4x";
    case EditorTextureFilter::Anisotropic8: return "Anisotropic 8x";
    case EditorTextureFilter::Anisotropic16: return "Anisotropic 16x";
    }
    return "Unknown";
}

const char* ToString(EditorMaterialDebugMode value)
{
    switch (value)
    {
    case EditorMaterialDebugMode::Off: return "Lit Texture";
    case EditorMaterialDebugMode::MaterialIds: return "Material IDs";
    case EditorMaterialDebugMode::UvChecker: return "UV Checker";
    case EditorMaterialDebugMode::AlphaMask: return "Alpha Mask";
    case EditorMaterialDebugMode::MipLevel: return "Mip Level";
    case EditorMaterialDebugMode::MissingTextures: return "Missing Textures";
    case EditorMaterialDebugMode::UnsupportedBlenders: return "Unsupported Blender";
    case EditorMaterialDebugMode::UnlitTexture: return "Unlit Texture";
    }
    return "Unknown";
}

const char* EditorMaterialDebugLegend(EditorMaterialDebugMode value)
{
    switch (value)
    {
    case EditorMaterialDebugMode::MaterialIds: return "one color per shader and texture";
    case EditorMaterialDebugMode::UvChecker: return "8x8 checker per UV tile, red/green = U/V";
    case EditorMaterialDebugMode::AlphaMask: return "white opaque, black transparent (test off)";
    case EditorMaterialDebugMode::MipLevel: return "hue = sampled mip level, white = beyond stored levels";
    case EditorMaterialDebugMode::MissingTextures: return "magenta missing, orange unsupported, gray resolved";
    case EditorMaterialDebugMode::UnsupportedBlenders: return "cyan unsupported blender class, gray supported";
    case EditorMaterialDebugMode::UnlitTexture: return "texels only: no light, stage scale or detail";
    default: return "";
    }
}

EditorD3D11Renderer::EditorD3D11Renderer() : impl_(std::make_unique<Impl>()) {}
EditorD3D11Renderer::~EditorD3D11Renderer() = default;
bool EditorD3D11Renderer::Initialize(void* h,int w,int v,std::string* r,bool warp){return impl_->Initialize(h,w,v,r,warp);}
bool EditorD3D11Renderer::InitializeOffscreen(int w,int h,bool warp,std::string* r){return impl_->InitializeOffscreen(w,h,warp,r);}
void EditorD3D11Renderer::Shutdown(){impl_->Shutdown();}
bool EditorD3D11Renderer::Resize(int w,int h,std::string* r){return impl_->Resize(w,h,r);}
void EditorD3D11Renderer::Bind(EditorRenderAssetRegistry* a,EditorRenderGeometryCache* c){impl_->Bind(a,c);}
void EditorD3D11Renderer::BindTextures(EditorTextureWorkingSet* t){impl_->BindTextures(t);}
void EditorD3D11Renderer::SetScene(const EditorRenderScene& s){impl_->SetScene(s);}
void EditorD3D11Renderer::ClearGeometryCache(){impl_->ClearGeometry();}
bool EditorD3D11Renderer::Render(const EditorViewportState& s,const EditorD3D11RenderOptions& o,const EditorRenderOverlayBatch& v){return impl_->Render(s,o,v);}
bool EditorD3D11Renderer::ReadPixels(std::vector<std::uint32_t>& p,int& w,int& h){return impl_->ReadPixels(p,w,h);}
void EditorD3D11Renderer::SetTestHooks(const EditorD3D11TestHooks& hooks){impl_->testHooks=hooks;}
bool EditorD3D11Renderer::IsInitialized() const{return impl_->device!=nullptr;}
const EditorD3D11Diagnostics& EditorD3D11Renderer::Diagnostics() const{return impl_->diagnostics;}
const EditorRenderAssetWorkingSet& EditorD3D11Renderer::WorkingSet() const{return impl_->workingSet;}

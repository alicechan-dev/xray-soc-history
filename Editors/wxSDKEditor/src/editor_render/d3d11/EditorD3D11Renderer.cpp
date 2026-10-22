#include "editor_render/d3d11/EditorD3D11Renderer.h"

#include "editor_render/EditorRenderAssetRegistry.h"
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
};
cbuffer PassConstants : register(b1) {
    float4 passColorOverride;
};
struct VSInput {
    float3 position : POSITION; float3 normal : NORMAL;
    float4 world0 : INSTANCEWORLD0; float4 world1 : INSTANCEWORLD1;
    float4 world2 : INSTANCEWORLD2; float4 world3 : INSTANCEWORLD3;
    float4 normal0 : INSTANCENORMAL0; float4 normal1 : INSTANCENORMAL1;
    float4 normal2 : INSTANCENORMAL2; float4 normal3 : INSTANCENORMAL3;
    float4 instanceColor : INSTANCECOLOR; uint instanceFlags : INSTANCEFLAGS;
};
struct VSOutput { float4 position : SV_POSITION; float3 worldNormal : NORMAL; float3 worldPosition : TEXCOORD0; float4 shadowPosition : TEXCOORD1; nointerpolation float4 instanceColor : COLOR0; };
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
    // The wireframe overlay recolors unselected instances only.
    bool overrideColor = passColorOverride.w > 0.5 && (value.instanceFlags & 1u) == 0u;
    output.instanceColor = overrideColor ? float4(passColorOverride.rgb, 1.0) : value.instanceColor;
    return output;
}
Texture2D shadowMap : register(t1);
SamplerComparisonState shadowSampler : register(s1);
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
float4 PSMain(VSOutput value) : SV_TARGET {
    float3 smoothNormal = normalize(value.worldNormal);
    float3 flatNormal = normalize(cross(ddx(value.worldPosition), ddy(value.worldPosition)));
    if (dot(flatNormal, smoothNormal) < 0.0) flatNormal = -flatNormal;
    int mode = (int)(specularAndMode.z + 0.5);
    int debugMode = (int)(specularAndMode.w + 0.5);
    float3 normal = mode == 1 || debugMode == 2 ? flatNormal : smoothNormal;
    if (debugMode == 1 || debugMode == 2 || debugMode == 3)
        return float4(normal * 0.5 + 0.5, 1.0);
    if (mode == 0) return value.instanceColor;
    float hemisphere = lerp(hemisphereAndWrap.y, hemisphereAndWrap.x,
        saturate(normal.y * 0.5 + 0.5));
    float ndl = dot(normal, -lightDirectionKey.xyz);
    float diffuse = saturate((ndl + hemisphereAndWrap.z) /
        (1.0 + hemisphereAndWrap.z)) * lightDirectionKey.w;
    float shadow = cameraAndShadow.w > 0.5 ? ShadowFactor(value.shadowPosition) : 1.0;
    diffuse *= shadow;
    float specular = 0.0;
    float3 viewDirection = normalize(cameraAndShadow.xyz - value.worldPosition);
    float cameraFill = shadowParameters.z * saturate(dot(normal, viewDirection));
    if (specularAndMode.y > 0.5) {
        float3 halfVector = normalize(viewDirection - lightDirectionKey.xyz);
        specular = hemisphereAndWrap.w * pow(saturate(dot(normal, halfVector)),
            max(1.0, specularAndMode.x)) * shadow;
    }
    if (debugMode == 4) return float4((hemisphere + cameraFill + diffuse + specular).xxx, 1.0);
    if (debugMode == 5) return float4(hemisphere.xxx, 1.0);
    if (debugMode == 6) return float4(shadow.xxx, 1.0);
    return float4(saturate(value.instanceColor.rgb * (hemisphere + cameraFill + diffuse) + specular), value.instanceColor.a);
}
float4 FlatPS(VSOutput value) : SV_TARGET { return value.instanceColor; }
float4 ShadowVS(VSInput value) : SV_POSITION {
    float4x4 instanceWorld=float4x4(value.world0,value.world1,value.world2,value.world3);
    return mul(mul(float4(value.position, 1.0), instanceWorld), lightViewProjection);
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
};
struct PassConstants { XMFLOAT4 colorOverride; };
struct MeshVertex { EditorGeometryPosition position; EditorGeometryNormal normal; };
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
            shadedMeshes == other.shadedMeshes && shadows == other.shadows &&
            wireframeOverlay == other.wireframeOverlay &&
            backfaceCulling == other.backfaceCulling &&
            isolateSelected == other.isolateSelected &&
            smallObjectCulling == other.smallObjectCulling &&
            keyLightFollowsCamera == other.keyLightFollowsCamera &&
            shadingMode == other.shadingMode && debugMode == other.debugMode &&
            submissionMode == other.submissionMode &&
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
            for (const ABC& width : widths)
                overhang = (std::max)({overhang, static_cast<LONG>(-width.abcA),
                    static_cast<LONG>(-width.abcC)});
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
    struct Geometry
    {
        ComPtr<ID3D11Buffer> vertices;
        ComPtr<ID3D11Buffer> indices;
        UINT indexCount = 0;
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
        ComPtr<ID3DBlob> vs, ps, flatPs, shadowVs, overlayVs, overlayPs,
            screenVs, screenPs;
        if (!Compile("VSMain", "vs_4_0", vs, compileReason) ||
            !Compile("PSMain", "ps_4_0", ps, compileReason) ||
            !Compile("FlatPS", "ps_4_0", flatPs, compileReason) ||
            !Compile("ShadowVS", "vs_4_0", shadowVs, compileReason) ||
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
                shadowVs->GetBufferSize(), nullptr, &shadowVertexShader)))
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
        // Slot 0: shared mesh geometry.  Slot 1: one InstanceGpuData per
        // instance (world rows, normal-matrix rows, semantic color, flags).
        const D3D11_INPUT_ELEMENT_DESC input[] = {{"POSITION", 0,
            DXGI_FORMAT_R32G32B32_FLOAT, 0, 0,
            D3D11_INPUT_PER_VERTEX_DATA, 0}, {"NORMAL", 0,
            DXGI_FORMAT_R32G32B32_FLOAT, 0, 12,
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
        D3D11_SAMPLER_DESC sampler{};
        sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD=D3D11_FLOAT32_MAX;
        if(FAILED(device->CreateSamplerState(&sampler,&labelSampler)))
            return Fail("D3D11 label sampler creation failed.",reason);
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
        screenVertices.Reset(); overlayVertices.Reset(); instanceBuffer.Reset();
        chunkInstanceBuffer.Reset(); instanceCapacity=0; instanceBufferGrowths=0;
        solidPassConstants.Reset(); wirePassConstants.Reset(); frameConstants.Reset();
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

    bool Upload(const std::string& assetId, const EditorStaticAssetGeometry& source)
    {
        const auto uploadStarted = Clock::now();
        if (source.normalsGeneratedMeshes != 0)
            ++diagnostics.generatedNormalAssets;
        if (source.normalGenerationFailures != 0)
            ++diagnostics.failedNormalAssets;
        std::vector<MeshVertex> vertices;
        std::vector<std::uint32_t> indices;
        vertices.reserve(source.totalVertices);
        indices.reserve(source.totalTriangles * 3);
        for (const auto& mesh : source.meshes)
        {
            const std::uint32_t base = static_cast<std::uint32_t>(vertices.size());
            if (!mesh.buffer.renderVertices.empty())
            {
                for (const auto& vertex : mesh.buffer.renderVertices)
                    vertices.push_back({vertex.position, vertex.normal});
            }
            else for (std::size_t i = 0; i < mesh.buffer.positions.size(); ++i)
            {
                const EditorGeometryNormal normal = i < mesh.buffer.normals.size()
                    ? mesh.buffer.normals[i] : EditorGeometryNormal{0.0f, 1.0f, 0.0f};
                vertices.push_back({mesh.buffer.positions[i], normal});
            }
            const auto& triangles = mesh.buffer.renderTriangles.empty()
                ? mesh.buffer.triangles : mesh.buffer.renderTriangles;
            for (const auto& triangle : triangles)
            {
                indices.push_back(base + triangle.a);
                indices.push_back(base + triangle.b);
                indices.push_back(base + triangle.c);
            }
        }
        const std::size_t bytes = vertices.size() * sizeof(MeshVertex) +
            indices.size() * sizeof(std::uint32_t);
        if (vertices.empty() || indices.empty() || bytes > MaximumAssetBytes ||
            bytes > MaximumGpuBytes - gpuBytes) return false;
        Geometry resource; resource.bytes = bytes;
        resource.indexCount = static_cast<UINT>(indices.size());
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

    // One WRITE_DISCARD map per frame: main instances at [0, main), shadow
    // instances at [main, main + shadow).  Returns false when the caller must
    // use the chunked fallback path instead.
    bool UploadFrameInstances()
    {
        const std::size_t mainCount = mainBatches.records.size();
        const std::size_t total = mainCount + shadowBatches.records.size();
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
        for (std::size_t index = 0; index < shadowBatches.records.size(); ++index)
            output[mainCount + index] = records.Instance(shadowBatches.records[index]);
        context->Unmap(instanceBuffer.Get(), 0);
        ++diagnostics.instanceMaps;
        diagnostics.instanceBufferBytesUpdated += total * sizeof(InstanceGpuData);
        return true;
    }

    // Draws `count` instances of `batch` starting at `first`.  The bulk path
    // offsets StartInstanceLocation; the fallback path maps the fixed chunk
    // buffer once per chunk (chunk size 1 reproduces per-object submission).
    // `draws` receives the number of API draw calls issued.
    bool DrawBatchInstances(const Geometry& resource,
        const EditorRenderBatchCollection& collection, const EditorRenderBatch& batch,
        std::size_t count, UINT bulkBase, bool bulk, std::size_t chunkSize,
        std::size_t& draws)
    {
        draws = 0;
        const UINT strides[] = {sizeof(MeshVertex), sizeof(InstanceGpuData)};
        const UINT offsets[] = {0, 0};
        if (bulk)
        {
            ID3D11Buffer* buffers[] = {resource.vertices.Get(), instanceBuffer.Get()};
            context->IASetVertexBuffers(0, 2, buffers, strides, offsets);
            context->IASetIndexBuffer(resource.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
            context->DrawIndexedInstanced(resource.indexCount, static_cast<UINT>(count),
                0, 0, bulkBase + batch.firstInstance);
            draws = 1;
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
            context->DrawIndexedInstanced(resource.indexCount, static_cast<UINT>(chunk),
                0, 0, 0);
            ++draws;
        }
        return true;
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
        diagnostics.normalInputLayout="stride=24 POSITION@0 NORMAL@12; instance stride=160 @slot1";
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

        const float clear[] = {0.055f, 0.065f, 0.075f, 1.0f};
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
        const EditorWireframeVector3 lightDirection = ComputeEditorKeyLightDirection(
            state, lighting.keyDirection, options.keyLightFollowsCamera);
        frameData.lightDirectionKey = {lightDirection.x, lightDirection.y,
            lightDirection.z, lighting.keyIntensity};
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
        frameData.hemisphereAndWrap={lighting.hemisphereSky,
            lighting.hemisphereGround,lighting.wrappedDiffuse,
            lighting.specularStrength};
        frameData.specularAndMode={lighting.specularPower,
            lighting.specularEnabled?1.0f:0.0f,
            static_cast<float>(effectiveMode),static_cast<float>(options.debugMode)};
        frameData.cameraAndShadow={state.camera.x,state.camera.y,state.camera.z,
            useShadows?1.0f:0.0f};
        frameData.shadowParameters={1.0f/static_cast<float>(ShadowMapSize),
            0.0005f,lighting.cameraFill,0.0f};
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

        const bool perObject =
            options.submissionMode == EditorD3D11SubmissionMode::PerObjectDiagnostic;
        const auto instanceStarted = Clock::now();
        if (!useShadows) shadowBatches.Clear();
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
                // Batches are priority ordered and instances inside a batch
                // are nearest-first, so the triangle budget trims far casters.
                const std::size_t triangles=(std::max)(std::size_t{1},
                    static_cast<std::size_t>(resource.indexCount/3));
                const std::size_t remaining=MaximumShadowTriangles-
                    diagnostics.shadowTrianglesSubmitted;
                const std::size_t count=(std::min)(
                    static_cast<std::size_t>(batch.instanceCount),remaining/triangles);
                diagnostics.shadowInstancesSkipped+=batch.instanceCount-count;
                if(count==0){++diagnostics.shadowBatchesSkipped;continue;}
                std::size_t draws=0;
                const bool drawn=DrawBatchInstances(resource,shadowBatches,batch,count,
                    shadowInstanceBase,bulk,chunkSize,draws);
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

        auto drawPass = [&](bool wireframe)
        {
            ID3D11Buffer* pass[] = {wireframe ? wirePassConstants.Get() :
                solidPassConstants.Get()};
            context->VSSetConstantBuffers(1, 1, pass);
            ID3D11RasterizerState* boundState = nullptr;
            const auto submitStarted=Clock::now();
            std::size_t batchesDrawn = 0;
            for (const EditorRenderBatch& batch : mainBatches.batches)
            {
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
                    batch.key.cullMode == EditorRenderCullMode::None ? solidNoCull.Get() :
                    batch.key.cullMode == EditorRenderCullMode::BackMirrored ?
                        solidCullMirrored.Get() : solidCull.Get();
                if (wanted != boundState)
                { context->RSSetState(wanted); boundState = wanted; }
                std::size_t draws = 0;
                const bool drawn = DrawBatchInstances(resource, mainBatches, batch,
                    batch.instanceCount, 0, bulk, chunkSize, draws);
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
            signature == lastSignature && diagnostics.uploadsThisFrame == 0;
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
        overlayPixelShader,screenPixelShader;
    ComPtr<ID3D11InputLayout> inputLayout,shadowInputLayout,overlayInputLayout,
        screenInputLayout;
    ComPtr<ID3D11Buffer> frameConstants,solidPassConstants,wirePassConstants,
        instanceBuffer,chunkInstanceBuffer,overlayVertices,screenVertices;
    std::size_t instanceCapacity=0, instanceBufferGrowths=0;
    UINT shadowInstanceBase=0;
    Clock::time_point uploadPhaseStarted;
    std::size_t deviceGeneration=0;
    EditorViewportCamera lastCamera;
    FrameSignature lastSignature;
    bool haveLastFrame=false;
    ComPtr<ID3D11DepthStencilState> depthState,depthReadState,depthOffState;
    ComPtr<ID3D11BlendState> alphaBlend;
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

EditorD3D11Renderer::EditorD3D11Renderer() : impl_(std::make_unique<Impl>()) {}
EditorD3D11Renderer::~EditorD3D11Renderer() = default;
bool EditorD3D11Renderer::Initialize(void* h,int w,int v,std::string* r,bool warp){return impl_->Initialize(h,w,v,r,warp);}
bool EditorD3D11Renderer::InitializeOffscreen(int w,int h,bool warp,std::string* r){return impl_->InitializeOffscreen(w,h,warp,r);}
void EditorD3D11Renderer::Shutdown(){impl_->Shutdown();}
bool EditorD3D11Renderer::Resize(int w,int h,std::string* r){return impl_->Resize(w,h,r);}
void EditorD3D11Renderer::Bind(EditorRenderAssetRegistry* a,EditorRenderGeometryCache* c){impl_->Bind(a,c);}
void EditorD3D11Renderer::SetScene(const EditorRenderScene& s){impl_->SetScene(s);}
void EditorD3D11Renderer::ClearGeometryCache(){impl_->ClearGeometry();}
bool EditorD3D11Renderer::Render(const EditorViewportState& s,const EditorD3D11RenderOptions& o,const EditorRenderOverlayBatch& v){return impl_->Render(s,o,v);}
bool EditorD3D11Renderer::ReadPixels(std::vector<std::uint32_t>& p,int& w,int& h){return impl_->ReadPixels(p,w,h);}
void EditorD3D11Renderer::SetTestHooks(const EditorD3D11TestHooks& hooks){impl_->testHooks=hooks;}
bool EditorD3D11Renderer::IsInitialized() const{return impl_->device!=nullptr;}
const EditorD3D11Diagnostics& EditorD3D11Renderer::Diagnostics() const{return impl_->diagnostics;}
const EditorRenderAssetWorkingSet& EditorD3D11Renderer::WorkingSet() const{return impl_->workingSet;}

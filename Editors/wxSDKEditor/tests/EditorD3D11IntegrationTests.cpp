#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include "editor_assets/EditorObjectLibraryLoader.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_render/EditorRenderProjection.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_render/d3d11/EditorD3D11Renderer.h"
#include "editor_view/EditorViewportState.h"

#include "EditorTestObjectFiles.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
LRESULT CALLBACK WindowProcedure(HWND window, UINT message, WPARAM w, LPARAM l)
{ return DefWindowProc(window, message, w, l); }

bool Check(bool condition, const char* message)
{
    if (condition) return true;
    std::cerr << "D3D11 integration test failed: " << message << '\n';
    return false;
}

// Device-feature smoke test with a miniature shader: smooth/flat gradients,
// comparison-sampled shadows and swap-chain resize on WARP.  The production
// renderer is exercised separately below.
bool RunMiniatureDeviceTest(HWND window)
{
    bool ok = true;
    DXGI_SWAP_CHAIN_DESC swap{};
    swap.BufferDesc.Width = 64; swap.BufferDesc.Height = 64;
    swap.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swap.SampleDesc.Count = 1; swap.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap.BufferCount = 2; swap.OutputWindow = window; swap.Windowed = TRUE;
    swap.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    ComPtr<ID3D11Device> device; ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swapChain; D3D_FEATURE_LEVEL feature{};
    HRESULT result = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP,
        nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
        D3D11_SDK_VERSION, &swap, &swapChain, &device, &feature, &context);
    ok &= Check(SUCCEEDED(result), "WARP device and swap chain creation");

    const char* shader =
        "cbuffer C:register(b0){float4 mode;}"
        "Texture2D sh:register(t0);SamplerComparisonState ss:register(s0);"
        "struct I{float3 p:POSITION;float3 n:NORMAL;};"
        "struct O{float4 p:SV_POSITION;float3 n:NORMAL;float3 w:TEXCOORD0;float4 sp:TEXCOORD1;};"
        "O VS(I i){O o;o.p=float4(i.p,1);o.n=i.n;o.w=i.p;o.sp=o.p;return o;}"
        "float4 PS(O o):SV_TARGET{float3 s=normalize(o.n);float3 f=normalize(cross(ddx(o.w),ddy(o.w)));"
        "if(dot(f,s)<0)f=-f;float3 n=mode.x>0.5?f:s;float ambient=0.12+0.12*saturate(n.y*.5+.5);"
        "float shadow=1;if(mode.z>0.5){float2 uv=float2(o.sp.x*.5+.5,-o.sp.y*.5+.5);"
        "shadow=sh.SampleCmpLevelZero(ss,uv,o.sp.z-.0005);}"
        "float diffuse=.76*saturate(dot(n,float3(0,0,1)))*shadow;"
        "float3 base=mode.y>0.5?float3(.9,.35,.1):float3(.48,.52,.55);"
        "return float4(base*(ambient+diffuse),1);}";
    ComPtr<ID3DBlob> vsCode, psCode, errors;
    result = D3DCompile(shader, std::strlen(shader), "test", nullptr, nullptr,
        "VS", "vs_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &vsCode, &errors);
    ok &= Check(SUCCEEDED(result), "vertex shader compilation");
    result = D3DCompile(shader, std::strlen(shader), "test", nullptr, nullptr,
        "PS", "ps_4_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &psCode, &errors);
    ok &= Check(SUCCEEDED(result), "pixel shader compilation");
    ComPtr<ID3D11VertexShader> vertexShader; ComPtr<ID3D11PixelShader> pixelShader;
    ComPtr<ID3D11InputLayout> layout;
    if (device && vsCode && psCode)
    {
        ok &= Check(SUCCEEDED(device->CreateVertexShader(vsCode->GetBufferPointer(),
            vsCode->GetBufferSize(), nullptr, &vertexShader)), "vertex shader creation");
        ok &= Check(SUCCEEDED(device->CreatePixelShader(psCode->GetBufferPointer(),
            psCode->GetBufferSize(), nullptr, &pixelShader)), "pixel shader creation");
        const D3D11_INPUT_ELEMENT_DESC input[] = {
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,
                D3D11_INPUT_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,
                D3D11_INPUT_PER_VERTEX_DATA,0}};
        ok &= Check(SUCCEEDED(device->CreateInputLayout(input,2,
            vsCode->GetBufferPointer(),vsCode->GetBufferSize(),&layout)),
            "position/normal input layout creation");
    }

    const std::array<float,36> vertices{
        -0.7f,-0.7f,0.2f, -.7f,0,.714f, 0.0f,0.7f,0.2f, 0,0,1,
         0.7f,-0.7f,0.2f, .7f,0,.714f,
        -0.7f,-0.7f,0.8f, 0,0,-1, 0.0f,0.7f,0.8f, 0,0,-1,
         0.7f,-0.7f,0.8f, 0,0,-1};
    const std::array<std::uint32_t,6> indices{0,1,2,3,4,5};
    ComPtr<ID3D11Buffer> vertexBuffer, indexBuffer, modeBuffer;
    ComPtr<ID3D11Texture2D> shadowTexture;
    ComPtr<ID3D11DepthStencilView> shadowDepth;
    ComPtr<ID3D11ShaderResourceView> shadowView;
    ComPtr<ID3D11SamplerState> comparisonSampler;
    if (device)
    {
        D3D11_BUFFER_DESC description{}; D3D11_SUBRESOURCE_DATA data{};
        description.ByteWidth=sizeof(vertices);description.Usage=D3D11_USAGE_IMMUTABLE;
        description.BindFlags=D3D11_BIND_VERTEX_BUFFER;data.pSysMem=vertices.data();
        ok &= Check(SUCCEEDED(device->CreateBuffer(&description,&data,&vertexBuffer)),
            "immutable vertex buffer creation");
        description.ByteWidth=sizeof(indices);description.BindFlags=D3D11_BIND_INDEX_BUFFER;
        data.pSysMem=indices.data();
        ok &= Check(SUCCEEDED(device->CreateBuffer(&description,&data,&indexBuffer)),
            "immutable 32-bit index buffer creation");
        description={};description.ByteWidth=16;description.Usage=D3D11_USAGE_DEFAULT;
        description.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        ok &= Check(SUCCEEDED(device->CreateBuffer(&description,nullptr,&modeBuffer)),
            "solid-shading mode buffer creation");

        D3D11_TEXTURE2D_DESC shadow{};
        shadow.Width=shadow.Height=64;shadow.MipLevels=shadow.ArraySize=1;
        shadow.Format=DXGI_FORMAT_R32_TYPELESS;shadow.SampleDesc.Count=1;
        shadow.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        ok &= Check(SUCCEEDED(device->CreateTexture2D(&shadow,nullptr,&shadowTexture)),
            "directional shadow texture creation");
        D3D11_DEPTH_STENCIL_VIEW_DESC dsv{};dsv.Format=DXGI_FORMAT_D32_FLOAT;
        dsv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=DXGI_FORMAT_R32_FLOAT;
        srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
        ok &= Check(shadowTexture &&
            SUCCEEDED(device->CreateDepthStencilView(shadowTexture.Get(),&dsv,&shadowDepth)) &&
            SUCCEEDED(device->CreateShaderResourceView(shadowTexture.Get(),&srv,&shadowView)),
            "shadow depth and sampling views creation");
        D3D11_SAMPLER_DESC comparison{};
        comparison.Filter=D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        comparison.AddressU=comparison.AddressV=comparison.AddressW=
            D3D11_TEXTURE_ADDRESS_BORDER;
        comparison.BorderColor[0]=comparison.BorderColor[1]=
            comparison.BorderColor[2]=comparison.BorderColor[3]=1.0f;
        comparison.ComparisonFunc=D3D11_COMPARISON_LESS_EQUAL;
        comparison.MaxLOD=D3D11_FLOAT32_MAX;
        ok &= Check(SUCCEEDED(device->CreateSamplerState(&comparison,
            &comparisonSampler)),"shadow comparison sampler creation");
    }

    if (context && swapChain && vertexBuffer && indexBuffer && modeBuffer)
    {
        ComPtr<ID3D11Texture2D> backBuffer, depth;
        ComPtr<ID3D11RenderTargetView> target; ComPtr<ID3D11DepthStencilView> depthView;
        ComPtr<ID3D11DepthStencilState> depthState;
        ok &= Check(SUCCEEDED(swapChain->GetBuffer(0,IID_PPV_ARGS(&backBuffer))) &&
            SUCCEEDED(device->CreateRenderTargetView(backBuffer.Get(),nullptr,&target)),
            "render target creation");
        D3D11_TEXTURE2D_DESC depthDesc{};depthDesc.Width=64;depthDesc.Height=64;
        depthDesc.MipLevels=1;depthDesc.ArraySize=1;depthDesc.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count=1;depthDesc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ok &= Check(SUCCEEDED(device->CreateTexture2D(&depthDesc,nullptr,&depth)) &&
            SUCCEEDED(device->CreateDepthStencilView(depth.Get(),nullptr,&depthView)),
            "depth target creation");
        D3D11_DEPTH_STENCIL_DESC depthStateDesc{};depthStateDesc.DepthEnable=TRUE;
        depthStateDesc.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        depthStateDesc.DepthFunc=D3D11_COMPARISON_LESS;
        ok &= Check(SUCCEEDED(device->CreateDepthStencilState(&depthStateDesc,&depthState)),
            "depth state creation");
        context->OMSetRenderTargets(1,target.GetAddressOf(),depthView.Get());
        context->OMSetDepthStencilState(depthState.Get(),0);
        const float clear[4]{0,0,0,1};context->ClearRenderTargetView(target.Get(),clear);
        context->ClearDepthStencilView(depthView.Get(),D3D11_CLEAR_DEPTH,1,0);
        D3D11_VIEWPORT viewport{0,0,64,64,0,1};context->RSSetViewports(1,&viewport);
        UINT stride=24,offset=0;ID3D11Buffer* vb=vertexBuffer.Get();
        context->IASetVertexBuffers(0,1,&vb,&stride,&offset);
        context->IASetIndexBuffer(indexBuffer.Get(),DXGI_FORMAT_R32_UINT,0);
        context->IASetInputLayout(layout.Get());
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertexShader.Get(),nullptr,0);
        ID3D11Buffer* constants=modeBuffer.Get();
        context->PSSetConstantBuffers(0,1,&constants);
        context->OMSetRenderTargets(0,nullptr,shadowDepth.Get());
        context->ClearDepthStencilView(shadowDepth.Get(),D3D11_CLEAR_DEPTH,1,0);
        context->PSSetShader(nullptr,nullptr,0);
        context->DrawIndexed(3,0,0);
        context->OMSetRenderTargets(1,target.GetAddressOf(),depthView.Get());
        context->PSSetShader(pixelShader.Get(),nullptr,0);
        ID3D11ShaderResourceView* sampledShadow=shadowView.Get();
        ID3D11SamplerState* sampledShadowState=comparisonSampler.Get();
        context->PSSetShaderResources(0,1,&sampledShadow);
        context->PSSetSamplers(0,1,&sampledShadowState);
        D3D11_TEXTURE2D_DESC stagingDesc{};backBuffer->GetDesc(&stagingDesc);
        stagingDesc.BindFlags=0;stagingDesc.MiscFlags=0;
        stagingDesc.Usage=D3D11_USAGE_STAGING;stagingDesc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        ok &= Check(SUCCEEDED(device->CreateTexture2D(&stagingDesc,nullptr,&staging)),
            "staging readback creation");
        const auto renderSample=[&](float flat,float selected,float shadow,
            UINT startIndex,
            std::array<std::uint8_t,8>& sample)
        {
            const std::array<float,4> mode{flat,selected,shadow,0};
            context->UpdateSubresource(modeBuffer.Get(),0,nullptr,mode.data(),0,0);
            context->ClearRenderTargetView(target.Get(),clear);
            context->ClearDepthStencilView(depthView.Get(),D3D11_CLEAR_DEPTH,1,0);
            context->DrawIndexed(3,startIndex,0);
            context->CopyResource(staging.Get(),backBuffer.Get());
            D3D11_MAPPED_SUBRESOURCE pixels{};
            if(FAILED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&pixels)))
            {ok&=Check(false,"solid-shading readback");return;}
            const auto* bytes=static_cast<const std::uint8_t*>(pixels.pData);
            const auto* center=bytes+32*pixels.RowPitch+32*4;
            const auto* edge=bytes+48*pixels.RowPitch+15*4;
            for(int i=0;i<4;++i){sample[i]=center[i];sample[4+i]=edge[i];}
            context->Unmap(staging.Get(),0);
        };
        std::array<std::uint8_t,8> smooth{},flat{},shadowed{},selected{};
        renderSample(0,0,0,0,smooth);renderSample(1,0,0,0,flat);
        renderSample(0,0,1,3,shadowed);renderSample(0,1,0,0,selected);
        ok&=Check(smooth[1]>smooth[5]+8,
            "smooth solid curved normals produce center-to-edge gradient");
        ok&=Check(std::abs(static_cast<int>(flat[1])-flat[5])<6,
            "flat mode produces face-constant lighting");
        ok&=Check(shadowed[1]+20<smooth[1],
            "real occluder depth map shadows the receiver");
        ok&=Check(selected[0]>selected[1]&&selected[0]>selected[4]+8,
            "selected orange tint preserves smooth luminance variation");
        ok &= Check(SUCCEEDED(swapChain->Present(0,0)), "draw and present");
        ID3D11ShaderResourceView* noShadow=nullptr;
        context->PSSetShaderResources(0,1,&noShadow);
        context->OMSetRenderTargets(0,nullptr,nullptr);target.Reset();depthView.Reset();
        backBuffer.Reset();depth.Reset();
        ok &= Check(SUCCEEDED(swapChain->ResizeBuffers(0,96,72,DXGI_FORMAT_UNKNOWN,0)),
            "swap-chain resize");
    }
    if (context) context->ClearState();
    return ok;
}

// ---------------------------------------------------------------------------
// Production renderer tests (EditorD3D11Renderer, WARP, offscreen target).

using namespace editor_test_objects;

constexpr int Width = 320;
constexpr int Height = 240;

struct Rgba { int r = 0, g = 0, b = 0, a = 0; };

struct Image
{
    std::vector<std::uint32_t> pixels;
    int width = 0, height = 0;
    Rgba At(int x, int y) const
    {
        if (x < 0 || y < 0 || x >= width || y >= height) return {};
        const std::uint32_t value = pixels[static_cast<std::size_t>(y) * width + x];
        return {static_cast<int>(value & 255u), static_cast<int>((value >> 8) & 255u),
            static_cast<int>((value >> 16) & 255u), static_cast<int>(value >> 24)};
    }
};

bool Close(const Rgba& value, int r, int g, int b, int tolerance = 2)
{
    return std::abs(value.r - r) <= tolerance && std::abs(value.g - g) <= tolerance &&
        std::abs(value.b - b) <= tolerance;
}

bool IsGray(const Rgba& value) { return Close(value, 138, 138, 138); }
bool IsOrange(const Rgba& value) { return Close(value, 255, 107, 20); }
// DEFAULT_CLEARCOLOR 0x00555555, the build-1935 editor background.
bool IsBackground(const Rgba& value) { return Close(value, 85, 85, 85); }

struct Assets
{
    std::filesystem::path root;
    EditorObjectLibrary library;
    EditorRenderAssetRegistry registry;
    EditorRenderGeometryCache cache;

    bool Load()
    {
        const auto unique = std::chrono::high_resolution_clock::now()
            .time_since_epoch().count();
        root = std::filesystem::temp_directory_path() /
            ("xr-wx-d3d11-instancing-" + std::to_string(unique));
        const MeshSpec quad{{{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}},
            {{0, 1, 2}, {0, 2, 3}}};
        const MeshSpec reversed{{{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}},
            {{0, 2, 1}, {0, 3, 2}}};
        const MeshSpec ground{{{-12, 0, -12}, {12, 0, -12}, {12, 0, 12}, {-12, 0, 12}},
            {{0, 2, 1}, {0, 3, 2}}};
        MeshSpec cube;
        cube.positions = {{-1,-1,-1},{1,-1,-1},{1,1,-1},{-1,1,-1},
            {-1,-1,1},{1,-1,1},{1,1,1},{-1,1,1}};
        cube.triangles = {{0,2,1},{0,3,2},{4,5,6},{4,6,7},{0,1,5},{0,5,4},
            {2,3,7},{2,7,6},{1,2,6},{1,6,5},{0,4,7},{0,7,3}};
        std::string reason;
        if (!Write(root / "quad.object", BuildObject({quad})) ||
            !Write(root / "reversed.object", BuildObject({reversed})) ||
            !Write(root / "ground.object", BuildObject({ground})) ||
            !Write(root / "cube.object", BuildObject({cube})) ||
            !Write(root / "pending.object", BuildObject({quad})) ||
            !Write(root / "skinned.object", BuildObject({quad}, true)))
            return false;
        EditorObjectLibraryLoadStatistics statistics;
        if (!EditorObjectLibraryLoader().Load(root, library, statistics, &reason) ||
            !registry.Build(library, &reason)) return false;
        cache.Bind(library.Root(), &registry);
        // "pending" stays undecoded to model an asset still in the CPU queue.
        for (const char* id : {"quad", "reversed", "ground", "cube"})
            if (const auto* asset = registry.Find(id); !asset || !cache.Request(*asset, &reason))
                return false;
        return true;
    }

    EditorRenderInstance Instance(const char* id, float x, float y, float z,
        bool selected = false) const
    {
        EditorRenderInstance instance;
        instance.assetId = id;
        instance.logicalPath = std::string(id) + "@" + std::to_string(x) + "," +
            std::to_string(y) + "," + std::to_string(z);
        instance.transform.x = x; instance.transform.y = y; instance.transform.z = z;
        instance.selected = selected;
        if (const auto* asset = registry.Find(id))
        {
            instance.objectBounds = asset->bounds;
            instance.readiness = asset->readiness;
            instance.fallback = !asset->bounds.valid;
        }
        return instance;
    }

    ~Assets()
    {
        std::error_code ignored;
        if (!root.empty()) std::filesystem::remove_all(root, ignored);
    }
};

EditorViewportState View(float x = 0, float y = 0, float z = -10, float yaw = 0,
    float pitch = 0, int width = Width, int height = Height)
{
    EditorViewportState state;
    state.width = width; state.height = height;
    state.camera.x = x; state.camera.y = y; state.camera.z = z;
    state.camera.yaw = yaw; state.camera.pitch = pitch;
    return state;
}

EditorD3D11RenderOptions Unlit()
{
    EditorD3D11RenderOptions options;
    options.shadedMeshes = false;
    options.shadows = false;
    options.backfaceCulling = false;
    options.smallObjectCulling = false;
    return options;
}

bool RenderResident(EditorD3D11Renderer& renderer, const EditorViewportState& state,
    const EditorD3D11RenderOptions& options, Image* image = nullptr)
{
    // Geometry uploads are budgeted per frame; render until nothing uploads.
    bool ok = false;
    for (int frame = 0; frame < 8; ++frame)
    {
        ok = renderer.Render(state, options);
        if (!ok || renderer.Diagnostics().uploadsThisFrame == 0) break;
    }
    if (ok && image) ok = renderer.ReadPixels(image->pixels, image->width, image->height);
    return ok;
}

Rgba Projected(const Image& image, const EditorViewportState& state,
    float x, float y, float z)
{
    const auto point = ProjectEditorWorldPoint({x, y, z}, MakeEditorRenderFrameContext(state));
    return image.At(static_cast<int>(point.screenX), static_cast<int>(point.screenY));
}

std::size_t CountPixels(const Image& image, bool (*predicate)(const Rgba&))
{
    std::size_t count = 0;
    for (int y = 0; y < image.height; ++y)
        for (int x = 0; x < image.width; ++x)
            count += predicate(image.At(x, y)) ? 1u : 0u;
    return count;
}

EditorRenderScene GridScene(const Assets& assets, int count, float spacing = 0.06f)
{
    EditorRenderScene scene;
    const int side = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
    for (int i = 0; i < count; ++i)
    {
        EditorRenderInstance instance = assets.Instance("quad",
            (static_cast<float>(i % side) - side * 0.5f) * spacing * 4.0f,
            (static_cast<float>(i / side) - side * 0.5f) * spacing * 4.0f, 10.0f);
        instance.transform.sx = instance.transform.sy = instance.transform.sz = spacing;
        scene.Add(instance);
    }
    return scene;
}

bool RunProductionRendererTests(HWND window)
{
    bool ok = true;
    Assets assets;
    ok &= Check(assets.Load(), "synthetic Object Library, registry and CPU cache");
    if (!ok) return false;

    EditorD3D11Renderer renderer;
    std::string reason;
    ok &= Check(renderer.InitializeOffscreen(Width, Height, true, &reason) &&
        renderer.Diagnostics().usingWarp && renderer.Diagnostics().offscreen,
        "production renderer initializes offscreen on WARP (shaders + input layout)");
    if (!ok) { std::cerr << reason << '\n'; return false; }
    renderer.Bind(&assets.registry, &assets.cache);

    // Instance transforms and semantic colors through slot-1 instance data.
    {
        EditorRenderScene scene;
        scene.Add(assets.Instance("quad", -2.5f, 0, 0));
        scene.Add(assets.Instance("quad", 2.5f, 0, 0, true));
        EditorRenderInstance scaled = assets.Instance("quad", 0, 2.6f, 0);
        scaled.transform.sx = 2.0f; scaled.transform.sy = 0.5f;
        scaled.transform.roll = 0.0f;
        scene.Add(scaled);
        EditorRenderInstance rotated = assets.Instance("quad", 0, -2.6f, 0);
        rotated.transform.yaw = 1.2f;
        scene.Add(rotated);
        renderer.SetScene(scene);
        const EditorViewportState state = View();
        Image image;
        ok &= Check(RenderResident(renderer, state, Unlit(), &image),
            "unlit instanced frame renders and reads back");
        const auto& d = renderer.Diagnostics();
        ok &= Check(d.mainBatches == 1 && d.mainInstancedDrawCalls == 1 &&
            d.instancesDrawn == 4 && d.largestMainBatch == 4 && d.instanceMaps == 1 &&
            d.trianglesSubmitted == 8 && !d.usingFallbackInstancing,
            "four instances of one asset draw with one instanced call and one map");
        ok &= Check(IsGray(Projected(image, state, -2.5f, 0, 0)) &&
            IsOrange(Projected(image, state, 2.5f, 0, 0)) &&
            IsBackground(Projected(image, state, 0, 0, 0)),
            "per-instance translation and selected/unselected colors reach the shader");
        ok &= Check(IsGray(Projected(image, state, 1.7f, 2.6f, 0)) &&
            IsBackground(Projected(image, state, 0, 2.6f + 0.8f, 0)),
            "per-instance nonuniform scale is applied");
        // Fmatrix::setHPB(yaw): local +X turns toward world +Z.
        const float c = std::cos(1.2f), s = std::sin(1.2f);
        ok &= Check(IsGray(Projected(image, state, 0.9f * c, -2.6f, 0.9f * s)) &&
            IsBackground(Projected(image, state, 0.95f, -2.6f, 0)),
            "per-instance yaw rotation is applied");

        // Wireframe overlay recolors unselected instances, keeps selected orange.
        EditorD3D11RenderOptions wire = Unlit();
        wire.filledMeshes = false;
        wire.wireframeOverlay = true;
        Image wireImage;
        ok &= Check(RenderResident(renderer, state, wire, &wireImage),
            "wireframe overlay frame renders");
        ok &= Check(CountPixels(wireImage, [](const Rgba& p)
                { return Close(p, 46, 191, 209, 3); }) > 50 &&
            CountPixels(wireImage, IsOrange) > 20 &&
            CountPixels(wireImage, IsGray) == 0,
            "wireframe pass override recolors only unselected instances");

        // Per-object A/B submission is pixel-identical and maps per instance.
        EditorD3D11RenderOptions perObject = Unlit();
        perObject.submissionMode = EditorD3D11SubmissionMode::PerObjectDiagnostic;
        Image perObjectImage;
        ok &= Check(RenderResident(renderer, state, perObject, &perObjectImage) &&
            perObjectImage.pixels == image.pixels &&
            renderer.Diagnostics().instanceMaps == 4 &&
            renderer.Diagnostics().instanceFallbackChunks == 4 &&
            renderer.Diagnostics().mainInstancedDrawCalls == 4,
            "per-object diagnostic submission matches the instanced image");
    }

    // Winding: mirrored instances keep the same visibility as unmirrored ones.
    {
        EditorRenderScene scene;
        for (const char* id : {"quad", "reversed"})
        {
            const float y = std::string(id) == "quad" ? 1.5f : -1.5f;
            scene.Add(assets.Instance(id, -2.5f, y, 0));
            EditorRenderInstance mirrored = assets.Instance(id, 2.5f, y, 0);
            mirrored.transform.sx = -1.0f;
            scene.Add(mirrored);
        }
        renderer.SetScene(scene);
        EditorD3D11RenderOptions culled = Unlit();
        culled.backfaceCulling = true;
        const EditorViewportState state = View();
        Image image;
        ok &= Check(RenderResident(renderer, state, culled, &image),
            "back-face culled frame renders");
        const bool quadPlain = IsGray(Projected(image, state, -2.5f, 1.5f, 0));
        const bool quadMirrored = IsGray(Projected(image, state, 2.5f, 1.5f, 0));
        const bool reversedPlain = IsGray(Projected(image, state, -2.5f, -1.5f, 0));
        const bool reversedMirrored = IsGray(Projected(image, state, 2.5f, -1.5f, 0));
        ok &= Check(quadPlain != reversedPlain,
            "back-face culling keeps exactly one of two opposite windings");
        ok &= Check(quadMirrored == quadPlain && reversedMirrored == reversedPlain &&
            renderer.Diagnostics().mirroredInstances == 2 &&
            renderer.Diagnostics().mainBatches == 4,
            "mirrored instances draw with flipped front faces in their own batches");
    }

    // Instanced shadow pass on the production shadow map (2048^2).
    {
        const EditorViewportState state = View(0, 6, -9, 0, -28);
        EditorRenderScene receiverOnly;
        receiverOnly.Add(assets.Instance("ground", 0, 0, 2));
        EditorRenderScene withCasters = receiverOnly;
        for (float x : {-2.5f, 0.0f, 2.5f})
            withCasters.Add(assets.Instance("cube", x, 2.0f, 2.0f));
        EditorD3D11RenderOptions shadowFactor;
        shadowFactor.backfaceCulling = false;
        shadowFactor.debugMode = EditorShadingDebugMode::ShadowFactor;
        const auto shadowed = [](const Rgba& p)
        { return p.r < 100 && p.g < 100 && !IsBackground(p); };
        Image without, with;
        renderer.SetScene(receiverOnly);
        ok &= Check(RenderResident(renderer, state, shadowFactor, &without),
            "receiver-only shadow frame renders");
        renderer.SetScene(withCasters);
        ok &= Check(RenderResident(renderer, state, shadowFactor, &with),
            "shadow-caster frame renders");
        const auto& d = renderer.Diagnostics();
        ok &= Check(d.shadowsEnabled && d.shadowMapSize == 2048 &&
            d.shadowDrawCalls == 2 && d.shadowCasters == 4 &&
            d.shadowBatches == 2 && d.largestShadowBatch == 3 &&
            d.instanceMaps == 1,
            "three cube casters share one instanced shadow draw on the 2048 map");
        ok &= Check(CountPixels(with, shadowed) > CountPixels(without, shadowed) + 300,
            "instanced casters darken the receiver through the shadow map");
        EditorD3D11RenderOptions noShadows = shadowFactor;
        noShadows.shadows = false;
        ok &= Check(renderer.Render(state, noShadows) &&
            !renderer.Diagnostics().shadowsEnabled &&
            renderer.Diagnostics().shadowCandidates == 0 &&
            renderer.Diagnostics().shadowDrawCalls == 0,
            "disabled shadows skip caster selection and submission");
        EditorD3D11RenderOptions limited = shadowFactor;
        limited.maximumShadowCasterInstances = 2;
        ok &= Check(renderer.Render(state, limited) &&
            renderer.Diagnostics().shadowCasters == 2 &&
            renderer.Diagnostics().shadowTruncated == 2,
            "the shadow caster instance limit is independent of the main pass");
    }

    // Growth, overflow and failure fallbacks produce identical pixels.
    {
        const EditorViewportState state = View(0, 0, 0);
        renderer.SetScene(GridScene(assets, 300));
        Image bulk300;
        ok &= Check(RenderResident(renderer, state, Unlit(), &bulk300) &&
            renderer.Diagnostics().instancesDrawn == 300 &&
            renderer.Diagnostics().instanceCapacity == 512 &&
            renderer.Diagnostics().instanceMaps == 1,
            "the instance buffer grows geometrically from 256 to 512");
        const std::size_t growths = renderer.Diagnostics().instanceBufferGrowths;
        renderer.SetScene(GridScene(assets, 600));
        Image bulk600;
        ok &= Check(RenderResident(renderer, state, Unlit(), &bulk600) &&
            renderer.Diagnostics().instancesDrawn == 600 &&
            renderer.Diagnostics().instanceCapacity == 1024 &&
            renderer.Diagnostics().instanceBufferGrowths == growths + 1,
            "a larger frame grows the instance buffer once more");
        ok &= Check(CountPixels(bulk600, IsGray) > CountPixels(bulk300, IsGray),
            "all grown instances are visible");

        EditorD3D11TestHooks overflow;
        overflow.maximumInstanceCapacity = 64;
        renderer.SetTestHooks(overflow);
        Image overflowImage;
        ok &= Check(RenderResident(renderer, state, Unlit(), &overflowImage) &&
            overflowImage.pixels == bulk600.pixels &&
            renderer.Diagnostics().usingFallbackInstancing &&
            renderer.Diagnostics().instanceFallbackChunks == 3 &&
            renderer.Diagnostics().mainInstancedDrawCalls == 3 &&
            renderer.Diagnostics().instancesDrawn == 600 &&
            renderer.Diagnostics().instanceBufferFailures >= 1,
            "capacity overflow falls back to chunked instancing with identical output");

        EditorD3D11TestHooks mapFailure;
        mapFailure.failInstanceMap = true;
        renderer.SetTestHooks(mapFailure);
        Image mapImage;
        ok &= Check(RenderResident(renderer, state, Unlit(), &mapImage) &&
            mapImage.pixels == bulk600.pixels &&
            renderer.Diagnostics().usingFallbackInstancing,
            "an instance-buffer map failure falls back without losing instances");

        renderer.Shutdown();
        ok &= Check(!renderer.IsInitialized() && !renderer.Render(state, Unlit()),
            "a released renderer refuses to render");
        ok &= Check(renderer.InitializeOffscreen(Width, Height, true, &reason),
            "the renderer re-initializes after release");
        EditorD3D11TestHooks createFailure;
        createFailure.failInstanceBufferCreation = true;
        renderer.SetTestHooks(createFailure);
        renderer.Bind(&assets.registry, &assets.cache);
        renderer.SetScene(GridScene(assets, 600));
        Image createImage;
        ok &= Check(RenderResident(renderer, state, Unlit(), &createImage) &&
            createImage.pixels == bulk600.pixels &&
            renderer.Diagnostics().instanceCapacity == 0 &&
            renderer.Diagnostics().usingFallbackInstancing,
            "instance-buffer creation failure falls back to the fixed chunk buffer");
        renderer.SetTestHooks({});
    }

    // Labels: rewriting only the previous and current label regions matches
    // a full-viewport rewrite frame by frame (moved, removed, clipped,
    // overlapping and many labels, and a frame without labels).
    {
        EditorRenderScene scene;
        scene.Add(assets.Instance("quad", 0, 0, 0, true));
        renderer.SetScene(scene);
        const EditorViewportState state = View();
        Image plain;
        ok &= Check(RenderResident(renderer, state, Unlit(), &plain),
            "label base frame renders");
        const auto labels = [](std::vector<EditorRenderLabel> values)
        {
            EditorRenderOverlayBatch batch;
            batch.labels = std::move(values);
            return batch;
        };
        std::vector<EditorRenderLabel> many;
        for (int i = 0; i < 80; ++i)
            many.push_back({"many " + std::to_string(i),
                static_cast<float>((i * 37) % Width), static_cast<float>((i * 23) % Height),
                0.0f, i % 7 == 0, static_cast<std::size_t>(i)});
        const std::vector<EditorRenderOverlayBatch> frames{
            labels({{"Selected label", 40.0f, 30.0f, 0.0f, true, 0},
                {"WMW fjy_/|\\ overhang", 120.7f, 200.2f, 0.0f, false, 1}}),
            labels({{"Selected label", 44.0f, 33.0f, 0.0f, true, 0}}),
            labels({}),
            labels({{"Clipped at the top left", -6.0f, -5.0f, 0.0f, false, 0},
                {"Clipped at the right edge", Width - 30.0f, Height - 8.0f, 0.0f, false, 1}}),
            labels({{"Overlapping A", 100.0f, 100.0f, 0.0f, false, 0},
                {"Overlapping B", 104.0f, 104.0f, 0.0f, true, 1}}),
            labels(many),
            labels({{"Back to one", 10.0f, 10.0f, 0.0f, false, 0}})};
        constexpr std::size_t FullPixels = static_cast<std::size_t>(Width) * Height;
        std::vector<Image> regionImages(frames.size());
        std::vector<std::size_t> regionPixels;
        bool rendered = true;
        for (std::size_t i = 0; i < frames.size(); ++i)
        {
            rendered &= renderer.Render(state, Unlit(), frames[i]) &&
                renderer.ReadPixels(regionImages[i].pixels, regionImages[i].width,
                    regionImages[i].height);
            regionPixels.push_back(renderer.Diagnostics().labelPixelsUpdated);
        }
        ok &= Check(rendered, "label-region frames render and read back");
        EditorD3D11TestHooks fullLabels;
        fullLabels.fullViewportLabels = true;
        renderer.SetTestHooks(fullLabels);
        bool identical = true;
        for (std::size_t i = 0; i < frames.size(); ++i)
        {
            Image image;
            identical &= renderer.Render(state, Unlit(), frames[i]) &&
                renderer.ReadPixels(image.pixels, image.width, image.height) &&
                image.pixels == regionImages[i].pixels;
            if (!frames[i].labels.empty())
                identical &= renderer.Diagnostics().labelPixelsUpdated == FullPixels;
        }
        renderer.SetTestHooks({});
        ok &= Check(identical,
            "label regions produce the same pixels as full-viewport label uploads");
        ok &= Check(regionImages[0].pixels != plain.pixels &&
            regionImages[2].pixels == plain.pixels,
            "labels draw text and a frame without labels shows none");
        ok &= Check(regionPixels[1] > 0 && regionPixels[1] < FullPixels / 4 &&
            regionPixels[2] == 0,
            "a moved label rewrites only its previous and current regions");
    }

    // Camera-only detection, invalidation, pending and skeletal handling.
    {
        EditorRenderScene scene;
        scene.Add(assets.Instance("quad", -2, 0, 0));
        scene.Add(assets.Instance("pending", 2, 0, 0));
        scene.Add(assets.Instance("skinned", 0, 2, 0));
        renderer.SetScene(scene);
        EditorViewportState state = View();
        ok &= Check(renderer.Render(state, Unlit()) &&
            renderer.Diagnostics().recordsRebuilt &&
            !renderer.Diagnostics().cameraOnlyFrame,
            "the first frame after SetScene reports rebuilt records");
        ok &= Check(RenderResident(renderer, state, Unlit()),
            "pending/skeletal scene renders");
        const auto& d = renderer.Diagnostics();
        ok &= Check(d.excludedSkeletal == 1 && d.meshRecords == 2 &&
            d.pendingGeometryInstances == 1 && d.fallbackBounds == 1 &&
            d.instancesDrawn == 1,
            "skeletal records are excluded and undecoded assets stay pending");
        state.camera.yaw = 3.0f;
        ok &= Check(renderer.Render(state, Unlit()) &&
            renderer.Diagnostics().cameraOnlyFrame &&
            !renderer.Diagnostics().recordsRebuilt,
            "a camera-only change is detected as a camera-only frame");
        EditorD3D11RenderOptions changed = Unlit();
        changed.isolateSelected = true;
        state.camera.yaw = 4.0f;
        ok &= Check(renderer.Render(state, changed) &&
            !renderer.Diagnostics().cameraOnlyFrame,
            "an option change is not a camera-only frame");
        ok &= Check(renderer.Render(state, changed) &&
            !renderer.Diagnostics().cameraOnlyFrame,
            "an unchanged frame is not a camera-only frame");
        bool gpuTiming = false;
        for (int frame = 0; frame < 8 && !gpuTiming; ++frame)
        {
            renderer.Render(state, Unlit());
            gpuTiming = renderer.Diagnostics().gpuTimingValid &&
                renderer.Diagnostics().gpuFrameMilliseconds >= 0.0;
        }
        ok &= Check(gpuTiming, "GPU timestamp queries produce frame timings");
    }

    // Offscreen resize and windowed swap-chain lifecycle.
    {
        ok &= Check(renderer.Resize(200, 120, &reason) &&
            renderer.Render(View(0, 0, -10, 0, 0, 200, 120), Unlit()),
            "offscreen resize renders at the new size");
        Image resized;
        ok &= Check(renderer.ReadPixels(resized.pixels, resized.width, resized.height) &&
            resized.width == 200 && resized.height == 120,
            "readback follows the resized target");
        renderer.Shutdown();

        EditorD3D11Renderer windowed;
        ok &= Check(windowed.Initialize(window, 64, 64, &reason, true) &&
            windowed.Diagnostics().usingWarp && !windowed.Diagnostics().offscreen,
            "windowed WARP swap chain initializes");
        windowed.Bind(&assets.registry, &assets.cache);
        EditorRenderScene scene;
        scene.Add(assets.Instance("quad", 0, 0, 0));
        windowed.SetScene(scene);
        ok &= Check(windowed.Render(View(0, 0, -10, 0, 0, 64, 64), Unlit()) &&
            windowed.Diagnostics().presentSucceeded,
            "windowed frame presents");
        ok &= Check(windowed.Resize(96, 72, &reason) &&
            windowed.Render(View(0, 0, -10, 0, 0, 96, 72), Unlit()) &&
            windowed.Diagnostics().presentSucceeded,
            "swap-chain resize keeps presenting");
        ok &= Check(windowed.Resize(0, 0, &reason) &&
            !windowed.Render(View(0, 0, -10, 0, 0, 0, 0), Unlit()),
            "a minimized (zero-size) viewport skips rendering safely");
        ok &= Check(windowed.Resize(80, 60, &reason) &&
            windowed.Render(View(0, 0, -10, 0, 0, 80, 60), Unlit()),
            "restoring from zero size renders again");
        windowed.Shutdown();
        ok &= Check(!windowed.IsInitialized(), "windowed renderer releases");
    }
    return ok;
}
}

bool RunTexturedRendererTests();

int main()
{
    bool ok = true;
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = WindowProcedure;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.lpszClassName = L"wxSDKEditorD3D11TestWindow";
    RegisterClassW(&windowClass);
    HWND window = CreateWindowW(windowClass.lpszClassName, L"D3D11 test",
        WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
        windowClass.hInstance, nullptr);
    ok &= Check(window != nullptr, "hidden test window creation");
    if (window)
    {
        ok &= RunMiniatureDeviceTest(window);
        ok &= RunProductionRendererTests(window);
        ok &= RunTexturedRendererTests();
        DestroyWindow(window);
    }
    UnregisterClassW(windowClass.lpszClassName, windowClass.hInstance);
    if (!ok) return 1;
    std::cout << "PASS: wxSDKEditor D3D11 device features and production renderer "
        "(instancing, colors, transforms, winding, shadows, growth, overflow, "
        "failure fallback, label regions, camera-only, GPU timing, resize/release) and "
        "textured preview (UV regions, materials, shared textures, fallbacks, alpha test, "
        "blending, two-sided, cutout shadows, eviction, device re-creation) on WARP\n";
    return 0;
}

#include "MainFrame.h"

#include "editor_app/EditorTreePresenter.h"
#include "editor_model/EditorTreeSnapshot.h"
#include "editor_assets/EditorMetadataCatalogAdapter.h"
#include "editor_assets/EditorMetadataLoader.h"
#include "editor_scene/EditorHistoricalSceneProbe.h"
#include "editor_scene/EditorHistoricalConversionReport.h"
#include "wxEditorTree.h"
#include "wxAssetBrowser.h"
#include "wxObjectLibraryBrowser.h"
#include "wxEditorViewport.h"
#include "editor_render/EditorRenderScene.h"
#include "editor_app/EditorStartupTimeline.h"
#include "wxPropertyPanel.h"
#include "wxSceneInspector.h"
#include "wxMaterialInspector.h"
#include "editor_render/EditorMaterialInspection.h"
#include "editor_render/EditorRenderGeometryCache.h"

#include <filesystem>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <vector>
#include <wx/artprov.h>
#include <wx/button.h>
#include <wx/choicdlg.h>
#include <wx/config.h>
#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/numdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/toolbar.h>
#include <wx/treectrl.h>

namespace
{
enum
{
    IdAdapterStatus = wxID_HIGHEST + 1,
    IdAddDemoObject,
    IdAddDemoGroup,
    IdDeleteSelected,
    IdMoveSelected,
    IdImportPathList,
    IdInspectHistoricalScene,
    IdOpenHistoricalScene,
    IdConvertHistoricalScene,
    IdHistoricalConversionSummary,
    IdFindItem,
    IdClearSelection,
    IdShowSelection,
    IdViewSceneTree,
    IdViewProperties,
    IdViewOutput,
    IdViewAssetBrowser,
    IdViewObjectLibrary,
    IdViewSceneInspector,
    IdViewMaterialInspector,
    IdResetLayout,
    IdToggleViewportGrid,
    IdResetViewportCamera,
    IdFocusViewport,
    IdRebuildPreview,
    IdTogglePreviewLabels,
    IdLabelsOff,
    IdLabelsSelected,
    IdLabelsAll,
    IdToggleRuntimeMarkers,
    IdToggleGlowMarkers,
    IdToggleLightMarkers,
    IdToggleUnsupportedBounds,
    IdToggleRuntimeMarkerDepth,
    IdToggleObjectBounds,
    IdToggleRenderAssetDiagnostics,
    IdToggleRealMeshWireframe,
    IdToggleBackfaceCulling,
    IdBackendDirect3D11,
    IdBackendSoftwareDiagnostic,
    IdToggleFilledMeshes,
    IdToggleShadedMeshes,
    IdToggleShadows,
    IdShadingUnlit,
    IdShadingFlat,
    IdShadingSmooth,
    IdShadingSmoothShadows,
    IdDebugShowNormals,
    IdDebugNormalRgb,
    IdDebugFlatNormals,
    IdDebugSmoothNormals,
    IdDebugLightOnly,
    IdDebugAmbientOnly,
    IdDebugShadowFactor,
    IdToggleStudioSpecular,
    IdToggleWireframeOverlay,
    IdToggleIsolateSelected,
    IdFrameSelected,
    IdToggleMoveSnap,
    IdToolSelect,
    IdToolMove,
    IdToolPlaceObject,
    IdToolPlaceLight,
    IdObjectLibrarySummary
    ,IdInvertHorizontalLook
    ,IdInvertVerticalLook
    ,IdMouseLookSensitivity
    ,IdCameraMovementSpeed
    ,IdSmallObjectCulling
    ,IdShadowCasterDistance
    ,IdShadowSmallObjectThreshold
    ,IdMaximumShadowCasters
    ,IdPerObjectSubmission
    ,IdCaptureFrameStatistics
    ,IdCameraSweepBenchmark
    ,IdKeyLightFollowsCamera
    ,IdPreviewUnlitTextured
    ,IdPreviewShadedTextured
    ,IdPreviewShadedTexturedShadows
    ,IdPreviewSolidClay
    ,IdPreviewWireframe
    ,IdSdkDataPaths
    ,IdLightingStudio
    ,IdLightingLibrary
    ,IdLightingUnlit
    ,IdLightingShadows
    ,IdLightDirection
    ,IdAmbientStrength
    ,IdFilterPoint
    ,IdFilterTrilinear
    ,IdFilterHistoricalTrilinear
    ,IdFilterAnisotropic4
    ,IdFilterAnisotropic8
    ,IdFilterAnisotropic16
    ,IdToggleMipmaps
    ,IdMaterialDebugOff
    ,IdMaterialDebugIds
    ,IdMaterialDebugUvChecker
    ,IdMaterialDebugAlphaMask
    ,IdMaterialDebugMipLevel
    ,IdMaterialDebugMissing
    ,IdMaterialDebugUnsupported
    ,IdMaterialDebugUnlit
    ,IdMaterialDebugNormalRgb
    ,IdMaterialDebugShadowFactor
    ,IdToggleHomOccluders
    ,IdToggleCompiledLevel
};

const char* SceneTreePane = "scene_tree";
const char* PropertiesPane = "properties";
const char* OutputPane = "output";
const char* AssetBrowserPane = "asset_browser";
const char* ObjectLibraryPane = "object_library";
const char* SceneInspectorPane = "scene_inspector";
const char* MaterialInspectorPane = "material_inspector";
const char* ViewportPane = "viewport";
const char* PerspectiveKey = "/layout/aui_perspective";
const char* InvertHorizontalKey = "/camera/invert_horizontal";
const char* InvertVerticalKey = "/camera/invert_vertical";
const char* MouseSensitivityKey = "/camera/mouse_sensitivity";
const char* SdkDataRootKey = "/object_library/sdk_data_root";
const char* GameDataRootKey = "/textures/game_data_root";
const char* PreviewModeKey = "/viewport/preview_mode";
const char* ShadingModeKey = "/viewport/shading_mode";
const char* StudioSpecularKey = "/viewport/studio_specular";
const char* KeyLightFollowsCameraKey = "/viewport/key_light_follows_camera";
const char* LightingRigKey = "/viewport/lighting_rig";
const char* GameInvisibleKey = "/viewport/show_game_invisible";
const char* CompiledLevelKey = "/viewport/show_compiled_level";
const char* LightAzimuthKey = "/viewport/light_azimuth";
const char* LightElevationKey = "/viewport/light_elevation";
const char* AmbientStrengthKey = "/viewport/ambient_strength";
const char* TextureFilterKey = "/viewport/texture_filter";
const char* MipmapsKey = "/viewport/mipmaps";

const char* SnapshotWildcard =
    "wxSDKEditor snapshots (*.wx_tree_snapshot)|*.wx_tree_snapshot|All files (*.*)|*.*";
const char* PathListWildcard =
    "wxSDKEditor path lists (*.wx_tree_paths)|*.wx_tree_paths|Text files (*.txt)|*.txt|All files (*.*)|*.*";

}

wxSDKEditorFrame::wxSDKEditorFrame() :
    wxFrame(nullptr, wxID_ANY, "wxSDKEditor", wxDefaultPosition, wxSize(1280, 850)),
    dialogService_(this), backgroundTimer_(this)
{
    CreateMenus();
    CreateEditorToolbar();
    CreateWorkspace();
    std::string selfCheckFailure;
    if (!RunEditorTreeModelSelfCheck(&selfCheckFailure))
        dialogService_.Error("Editor tree model self-check failed", selfCheckFailure.c_str());
    if (!RunEditorTreeSnapshotSelfCheck(&selfCheckFailure))
        dialogService_.Error("Editor tree snapshot self-check failed", selfCheckFailure.c_str());
    CreateStatusBar();
    SetStatusText("wxSDKEditor experimental shell");
    Centre();
    Bind(wxEVT_TIMER, &wxSDKEditorFrame::OnBackgroundTimer, this,
        backgroundTimer_.GetId());
    Bind(wxEVT_IDLE, &wxSDKEditorFrame::OnFirstIdle, this);
    backgroundTimer_.Start(100);
    CallAfter([this]() { RestoreObjectLibraryConfiguration(); });
}

void wxSDKEditorFrame::CreateMenus()
{
    auto* menuBar = new wxMenuBar();

    auto* fileMenu = new wxMenu();
    fileMenu->Append(wxID_NEW, "&New\tCtrl+N");
    fileMenu->Append(wxID_OPEN, "&Open Snapshot...\tCtrl+O");
    fileMenu->Append(wxID_SAVE, "&Save\tCtrl+S");
    fileMenu->Append(wxID_SAVEAS, "Save &As...\tCtrl+Shift+S");
    fileMenu->AppendSeparator();
    fileMenu->Append(IdImportPathList, "&Import Demo Path List...");
    fileMenu->Append(IdInspectHistoricalScene,
        "Inspect &Historical Scene...");
    fileMenu->Append(IdOpenHistoricalScene,
        "Open Historical Scene &Read-Only...");
    fileMenu->Append(IdConvertHistoricalScene,
        "&Convert Historical Scene to Editable Copy...");
    fileMenu->AppendSeparator();
    fileMenu->Append(wxID_EXIT, "E&xit\tAlt-X");
    menuBar->Append(fileMenu, "&File");

    auto* editMenu = new wxMenu();
    editMenu->Append(wxID_UNDO, "&Undo\tCtrl+Z");
    editMenu->Append(wxID_REDO, "&Redo\tCtrl+Y");
    menuBar->Append(editMenu, "&Edit");

    auto* viewMenu = new wxMenu();
    viewMenu->AppendCheckItem(IdViewSceneTree, "Scene &Tree");
    viewMenu->AppendCheckItem(IdViewProperties, "&Properties");
    viewMenu->AppendCheckItem(IdViewOutput, "&Output");
    viewMenu->AppendCheckItem(IdViewAssetBrowser, "&Asset Browser");
    viewMenu->AppendCheckItem(IdViewObjectLibrary, "Object &Library");
    viewMenu->AppendCheckItem(IdViewSceneInspector, "Scene &Inspector");
    viewMenu->AppendCheckItem(IdViewMaterialInspector, "&Material Inspector");
    viewMenu->AppendSeparator();
    viewMenu->Append(IdResetLayout, "&Reset Layout");
    viewMenu->AppendSeparator();
    viewMenu->AppendCheckItem(IdToggleViewportGrid, "Viewport &Grid");
    viewMenu->Append(IdResetViewportCamera, "Reset Viewport &Camera");
    viewMenu->Append(IdFocusViewport, "&Focus Viewport");
    auto* cameraMenu = new wxMenu();
    cameraMenu->AppendCheckItem(IdInvertHorizontalLook,
        "Invert &Horizontal Look");
    cameraMenu->AppendCheckItem(IdInvertVerticalLook,
        "Invert &Vertical Look");
    cameraMenu->Append(IdMouseLookSensitivity, "Mouse Look &Sensitivity...");
    cameraMenu->Append(IdCameraMovementSpeed, "Movement &Speed...");
    viewMenu->AppendSubMenu(cameraMenu, "Camera &Controls");
    auto* performanceMenu=new wxMenu();
    performanceMenu->AppendCheckItem(IdSmallObjectCulling,"&Small Object Culling");
    performanceMenu->Append(IdShadowCasterDistance,"Shadow Caster &Distance...");
    performanceMenu->Append(IdShadowSmallObjectThreshold,
        "Shadow Small-Object &Threshold...");
    performanceMenu->Append(IdMaximumShadowCasters,"Maximum Shadow &Casters...");
    performanceMenu->AppendSeparator();
    performanceMenu->AppendCheckItem(IdPerObjectSubmission,
        "Per-Object Submission (A/B &Diagnostic)");
    performanceMenu->Append(IdCaptureFrameStatistics,
        "Capture &Frame Statistics (10 s)");
    performanceMenu->Append(IdCameraSweepBenchmark,
        "Run Camera S&weep Benchmark (10 s)");
    viewMenu->AppendSubMenu(performanceMenu,"&Performance");
    viewMenu->AppendSeparator();
    viewMenu->Append(IdRebuildPreview, "&Rebuild Preview Scene");
    auto* labelsMenu=new wxMenu();
    labelsMenu->AppendRadioItem(IdLabelsOff,"&Off");
    labelsMenu->AppendRadioItem(IdLabelsSelected,"&Selected Only");
    labelsMenu->AppendRadioItem(IdLabelsAll,"&All");
    viewMenu->AppendSubMenu(labelsMenu,"Preview &Labels");
    viewMenu->AppendCheckItem(IdToggleRuntimeMarkers,"Runtime &Markers");
    viewMenu->AppendCheckItem(IdToggleGlowMarkers,"&Glow Markers");
    viewMenu->AppendCheckItem(IdToggleLightMarkers,"&Light Markers");
    viewMenu->AppendCheckItem(IdToggleUnsupportedBounds,"&Unsupported Bounds");
    viewMenu->AppendCheckItem(IdToggleRuntimeMarkerDepth,
        "&Depth Test Runtime Markers");
    viewMenu->AppendCheckItem(IdToggleObjectBounds, "Object &Bounds");
    viewMenu->AppendCheckItem(IdToggleHomOccluders, "Show &Game-Invisible Geometry");
    viewMenu->AppendCheckItem(IdToggleCompiledLevel, "Show &Compiled Game Level");
    viewMenu->AppendCheckItem(IdToggleRenderAssetDiagnostics,
        "Render Asset &Diagnostics");
    viewMenu->AppendCheckItem(IdToggleRealMeshWireframe,
        "Real Mesh &Wireframe");
    viewMenu->AppendCheckItem(IdToggleBackfaceCulling,
        "&Backface Culling");
    auto* backendMenu = new wxMenu();
    backendMenu->AppendRadioItem(IdBackendDirect3D11, "Direct3D &11");
    backendMenu->AppendRadioItem(IdBackendSoftwareDiagnostic,
        "&Software Diagnostic");
    viewMenu->AppendSubMenu(backendMenu, "Renderer &Backend");
    auto* previewMenu=new wxMenu();
    previewMenu->AppendRadioItem(IdPreviewUnlitTextured,"&Unlit Textured");
    previewMenu->AppendRadioItem(IdPreviewShadedTextured,"&Shaded Textured");
    previewMenu->AppendRadioItem(IdPreviewShadedTexturedShadows,
        "Shaded Textured + Sha&dows");
    previewMenu->AppendRadioItem(IdPreviewSolidClay,"Solid &Clay");
    previewMenu->AppendRadioItem(IdPreviewWireframe,"&Wireframe");
    viewMenu->AppendSubMenu(previewMenu,"&Textured Preview");
    auto* lightingMenu=new wxMenu();
    lightingMenu->AppendRadioItem(IdLightingStudio,"&Studio Lighting");
    lightingMenu->AppendRadioItem(IdLightingLibrary,"Build-1935 &Library Preview Lights");
    lightingMenu->AppendRadioItem(IdLightingUnlit,"&Unlit (build-1935 default)");
    lightingMenu->AppendSeparator();
    lightingMenu->AppendCheckItem(IdLightingShadows,"S&hadows");
    lightingMenu->Append(IdLightDirection,"Light &Direction...");
    lightingMenu->Append(IdAmbientStrength,"&Ambient Strength...");
    viewMenu->AppendSubMenu(lightingMenu,"&Lighting");
    auto* filterMenu=new wxMenu();
    filterMenu->AppendRadioItem(IdFilterPoint,"&Point");
    filterMenu->AppendRadioItem(IdFilterTrilinear,"&Trilinear");
    filterMenu->AppendRadioItem(IdFilterHistoricalTrilinear,"Trilinear, LOD Bias -1 (&build 1935)");
    filterMenu->AppendRadioItem(IdFilterAnisotropic4,"Anisotropic &4x");
    filterMenu->AppendRadioItem(IdFilterAnisotropic8,"Anisotropic &8x");
    filterMenu->AppendRadioItem(IdFilterAnisotropic16,"Anisotropic &16x");
    filterMenu->AppendSeparator();
    filterMenu->AppendCheckItem(IdToggleMipmaps,"&Mipmaps");
    viewMenu->AppendSubMenu(filterMenu,"Texture &Filtering");
    // Session-only views of the textured preview; never saved or undone.
    auto* materialDebugMenu=new wxMenu();
    materialDebugMenu->AppendRadioItem(IdMaterialDebugOff,"&Lit Texture (off)");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugUnlit,"&Unlit Texture");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugIds,"Material &IDs");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugUvChecker,"UV &Checker");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugNormalRgb,"&Normal RGB");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugAlphaMask,"&Alpha Mask");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugMipLevel,"&Mip Level");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugMissing,"Missing &Textures");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugUnsupported,"Unsupported &Blender");
    materialDebugMenu->AppendRadioItem(IdMaterialDebugShadowFactor,"&Shadow Factor");
    viewMenu->AppendSubMenu(materialDebugMenu,"&Material Debug");
    viewMenu->AppendCheckItem(IdToggleFilledMeshes, "&Filled Mesh Preview");
    viewMenu->AppendCheckItem(IdToggleShadedMeshes, "&Shaded Mesh Preview");
    viewMenu->AppendCheckItem(IdToggleShadows, "&Shadows");
    auto* shadingMenu=new wxMenu();
    shadingMenu->AppendRadioItem(IdShadingUnlit,"&Unlit");
    shadingMenu->AppendRadioItem(IdShadingFlat,"&Flat");
    shadingMenu->AppendRadioItem(IdShadingSmooth,"&Smooth Solid");
    shadingMenu->AppendRadioItem(IdShadingSmoothShadows,"Smooth Solid + &Shadows");
    shadingMenu->AppendSeparator();
    shadingMenu->AppendCheckItem(IdToggleStudioSpecular,"Subtle &Specular");
    shadingMenu->AppendCheckItem(IdKeyLightFollowsCamera,"Key Light Follows &Camera");
    viewMenu->AppendSubMenu(shadingMenu,"&Shading");
    auto* shadingDebugMenu=new wxMenu();
    shadingDebugMenu->AppendCheckItem(IdDebugShowNormals,"Show Selected Vertex &Normals");
    shadingDebugMenu->AppendRadioItem(IdDebugNormalRgb,"Normal as &RGB");
    shadingDebugMenu->AppendRadioItem(IdDebugFlatNormals,"&Flat Normals");
    shadingDebugMenu->AppendRadioItem(IdDebugSmoothNormals,"&Smooth Normals");
    shadingDebugMenu->AppendRadioItem(IdDebugLightOnly,"&Light Only");
    shadingDebugMenu->AppendRadioItem(IdDebugAmbientOnly,"&Ambient Only");
    shadingDebugMenu->AppendRadioItem(IdDebugShadowFactor,"Shadow &Factor");
    viewMenu->AppendSubMenu(shadingDebugMenu,"Shading &Debug");
    viewMenu->AppendCheckItem(IdToggleWireframeOverlay, "Wireframe &Overlay");
    viewMenu->AppendCheckItem(IdToggleIsolateSelected, "&Isolate Selected");
    viewMenu->Append(IdFrameSelected, "Frame &Selected");
    viewMenu->AppendCheckItem(IdToggleMoveSnap, "Snap Move To &Grid");
    menuBar->Append(viewMenu, "&View");

    auto* toolsMenu = new wxMenu();
    toolsMenu->AppendRadioItem(IdToolSelect, "&Select Tool");
    toolsMenu->AppendRadioItem(IdToolMove, "&Move Tool");
    toolsMenu->AppendRadioItem(IdToolPlaceObject, "Place &Object Tool");
    toolsMenu->AppendRadioItem(IdToolPlaceLight, "Place &Light Tool");
    toolsMenu->AppendSeparator();
    toolsMenu->Append(IdAddDemoObject, "Add Demo &Object");
    toolsMenu->Append(IdAddDemoGroup, "Add Demo &Group");
    toolsMenu->Append(IdDeleteSelected, "&Delete Selected");
    toolsMenu->Append(IdMoveSelected, "&Move Selected To...");
    toolsMenu->Append(IdFindItem, "&Find Item...");
    toolsMenu->Append(IdShowSelection, "Show Selected &Path");
    toolsMenu->Append(IdClearSelection, "&Clear Selection");
    toolsMenu->AppendSeparator();
    toolsMenu->Append(IdAdapterStatus, "&Adapter Status");
    toolsMenu->Append(IdHistoricalConversionSummary,
        "Historical Conversion &Summary...");
    toolsMenu->Append(IdObjectLibrarySummary, "Object Library &Summary...");
    toolsMenu->Append(IdSdkDataPaths, "SDK &Data Paths...");
    toolsMenu->AppendSeparator();
    toolsMenu->Append(wxID_PREFERENCES, "&Options")->Enable(false);
    menuBar->Append(toolsMenu, "&Tools");

    auto* helpMenu = new wxMenu();
    helpMenu->Append(wxID_ABOUT, "&About");
    menuBar->Append(helpMenu, "&Help");

    SetMenuBar(menuBar);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnExit, this, wxID_EXIT);
    Bind(wxEVT_CLOSE_WINDOW, &wxSDKEditorFrame::OnClose, this);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnNewDocument, this, wxID_NEW);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnOpenDocument, this, wxID_OPEN);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnOpenHistoricalScene,
        this, IdOpenHistoricalScene);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnConvertHistoricalScene,
        this, IdConvertHistoricalScene);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateConvertHistoricalScene,
        this, IdConvertHistoricalScene);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnSaveDocument, this, wxID_SAVE);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnSaveDocumentAs, this, wxID_SAVEAS);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnUndo, this, wxID_UNDO);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnRedo, this, wxID_REDO);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateUndo, this, wxID_UNDO);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateRedo, this, wxID_REDO);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateEditableAction,
        this, wxID_SAVE);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateEditableAction,
        this, wxID_SAVEAS);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateEditableAction,
        this, IdAddDemoObject);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateEditableAction,
        this, IdAddDemoGroup);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateEditableAction,
        this, IdDeleteSelected);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateEditableAction,
        this, IdMoveSelected);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateEditableAction,
        this, IdImportPathList);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleSceneTree,
        this, IdViewSceneTree);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleProperties,
        this, IdViewProperties);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleOutput,
        this, IdViewOutput);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleAssetBrowser,
        this, IdViewAssetBrowser);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleObjectLibrary,
        this, IdViewObjectLibrary);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleSceneInspector,
        this, IdViewSceneInspector);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnResetLayout,
        this, IdResetLayout);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateSceneTree,
        this, IdViewSceneTree);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateProperties,
        this, IdViewProperties);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateOutput,
        this, IdViewOutput);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateAssetBrowser,
        this, IdViewAssetBrowser);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateObjectLibrary,
        this, IdViewObjectLibrary);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateSceneInspector,
        this, IdViewSceneInspector);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        TogglePane(MaterialInspectorPane);
        RefreshMaterialInspector(true);
    }, IdViewMaterialInspector);
    Bind(wxEVT_UPDATE_UI, [this](wxUpdateUIEvent& event) {
        UpdatePaneMenu(event, MaterialInspectorPane);
    }, IdViewMaterialInspector);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleViewportGrid,
        this, IdToggleViewportGrid);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnResetViewportCamera,
        this, IdResetViewportCamera);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnFocusViewport,
        this, IdFocusViewport);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateViewportGrid,
        this, IdToggleViewportGrid);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnRebuildPreview,
        this, IdRebuildPreview);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        const auto policy=event.GetId()==IdLabelsOff?EditorPreviewLabelPolicy::Off:
            (event.GetId()==IdLabelsAll?EditorPreviewLabelPolicy::All:
                EditorPreviewLabelPolicy::SelectedOnly);
        viewport_->SetPreviewLabelPolicy(policy);
    },IdLabelsOff,IdLabelsAll);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        if(!viewport_) return;
        const auto policy=viewport_->PreviewLabelPolicy();
        event.Check((event.GetId()==IdLabelsOff&&policy==EditorPreviewLabelPolicy::Off)||
            (event.GetId()==IdLabelsSelected&&policy==EditorPreviewLabelPolicy::SelectedOnly)||
            (event.GetId()==IdLabelsAll&&policy==EditorPreviewLabelPolicy::All));
    },IdLabelsOff,IdLabelsAll);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleRuntimeMarkers();},IdToggleRuntimeMarkers);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleGlowMarkers();},IdToggleGlowMarkers);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleLightMarkers();},IdToggleLightMarkers);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleUnsupportedBounds();},IdToggleUnsupportedBounds);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleDepthTestRuntimeMarkers();},IdToggleRuntimeMarkerDepth);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        if(!viewport_) return;
        if(event.GetId()==IdToggleRuntimeMarkers) event.Check(viewport_->AreRuntimeMarkersVisible());
        else if(event.GetId()==IdToggleGlowMarkers) event.Check(viewport_->AreGlowMarkersVisible());
        else if(event.GetId()==IdToggleLightMarkers) event.Check(viewport_->AreLightMarkersVisible());
        else if(event.GetId()==IdToggleUnsupportedBounds) event.Check(viewport_->AreUnsupportedBoundsVisible());
        else event.Check(viewport_->IsRuntimeMarkerDepthTestEnabled());
    },IdToggleRuntimeMarkers,IdToggleRuntimeMarkerDepth);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnFrameSelected,
        this, IdFrameSelected);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleObjectBounds,
        this, IdToggleObjectBounds);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleRenderAssetDiagnostics,
        this, IdToggleRenderAssetDiagnostics);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateObjectBounds,
        this, IdToggleObjectBounds);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateRenderAssetDiagnostics,
        this, IdToggleRenderAssetDiagnostics);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleRealMeshWireframe,
        this, IdToggleRealMeshWireframe);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleBackfaceCulling,
        this, IdToggleBackfaceCulling);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateRealMeshWireframe,
        this, IdToggleRealMeshWireframe);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateBackfaceCulling,
        this, IdToggleBackfaceCulling);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnSelectDirect3D11,
        this, IdBackendDirect3D11);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnSelectSoftwareDiagnostic,
        this, IdBackendSoftwareDiagnostic);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateRendererBackend,
        this, IdBackendDirect3D11, IdBackendSoftwareDiagnostic);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleFilledMeshes,
        this, IdToggleFilledMeshes);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleShadedMeshes();},
        IdToggleShadedMeshes);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleShadows();},
        IdToggleShadows);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleWireframeOverlay,
        this, IdToggleWireframeOverlay);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleIsolateSelected,
        this, IdToggleIsolateSelected);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateD3DViewOption,
        this, IdToggleFilledMeshes, IdToggleIsolateSelected);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(event.GetId()==IdToggleShadedMeshes
            ? viewport_->AreShadedMeshesEnabled() : viewport_->AreShadowsEnabled());
    },IdToggleShadedMeshes,IdToggleShadows);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        const auto mode=event.GetId()==IdShadingUnlit?EditorSolidShadingMode::Unlit:
            event.GetId()==IdShadingFlat?EditorSolidShadingMode::Flat:
            event.GetId()==IdShadingSmooth?EditorSolidShadingMode::SmoothSolid:
                EditorSolidShadingMode::SmoothSolidShadows;
        viewport_->SetShadingMode(mode);
        wxConfig config("wxSDKEditor");
        config.Write(ShadingModeKey,static_cast<long>(mode));config.Flush();
    },IdShadingUnlit,IdShadingSmoothShadows);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        const int first=IdShadingUnlit;
        event.Check(event.GetId()-first==static_cast<int>(viewport_->ShadingMode()));
    },IdShadingUnlit,IdShadingSmoothShadows);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        const auto mode=static_cast<EditorViewportPreviewMode>(
            event.GetId()-IdPreviewUnlitTextured);
        viewport_->SetPreviewMode(mode);
        wxConfig config("wxSDKEditor");
        config.Write(PreviewModeKey,static_cast<long>(mode));config.Flush();
        SetStatusText(wxString("Preview: ")+EditorViewportPreviewModeName(mode));
    },IdPreviewUnlitTextured,IdPreviewWireframe);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(event.GetId()-IdPreviewUnlitTextured==
            static_cast<int>(viewport_->PreviewMode()));
    },IdPreviewUnlitTextured,IdPreviewWireframe);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){ ShowSdkDataPathsDialog(); },IdSdkDataPaths);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        wxConfig config("wxSDKEditor");
        if(event.GetId()==IdLightingUnlit) viewport_->SetUnlit();
        else
        {
            const auto rig=event.GetId()==IdLightingLibrary?
                EditorLightingRig::LibraryPreview:EditorLightingRig::Studio;
            viewport_->SetLightingRig(rig);
            config.Write(LightingRigKey,static_cast<long>(rig));
        }
        config.Write(PreviewModeKey,static_cast<long>(viewport_->PreviewMode()));
        config.Flush();
    },IdLightingStudio,IdLightingUnlit);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        const bool unlit=viewport_->IsUnlit();
        event.Check(event.GetId()==IdLightingUnlit?unlit:!unlit&&
            (event.GetId()==IdLightingLibrary)==
                (viewport_->LightingRig()==EditorLightingRig::LibraryPreview));
    },IdLightingStudio,IdLightingUnlit);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        const auto filter=static_cast<EditorTextureFilter>(event.GetId()-IdFilterPoint);
        viewport_->SetTextureFilter(filter);
        wxConfig config("wxSDKEditor");
        config.Write(TextureFilterKey,static_cast<long>(filter));config.Flush();
        SetStatusText(wxString("Texture filtering: ")+ToString(filter));
    },IdFilterPoint,IdFilterAnisotropic16);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(event.GetId()-IdFilterPoint==static_cast<int>(viewport_->TextureFilter()));
    },IdFilterPoint,IdFilterAnisotropic16);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        // The build-1935 editor drew HOM occluders and surfaces whose xrLC
        // shader is not rendered; the game draws neither.  Saved in wxConfig.
        viewport_->SetGameInvisibleVisible(!viewport_->IsGameInvisibleVisible());
        wxConfig config("wxSDKEditor");
        config.Write(GameInvisibleKey,viewport_->IsGameInvisibleVisible());config.Flush();
        SetStatusText(viewport_->IsGameInvisibleVisible() ?
            wxString("Game-invisible geometry shown, as build 1935 drew it") :
            wxString::Format("Game-invisible geometry hidden: %zu HOM occluder instance(s) and "
                "surfaces whose xrLC shader is not rendered", viewport_->HiddenHomOccluders()));
    },IdToggleHomOccluders);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->IsGameInvisibleVisible());
    },IdToggleHomOccluders);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        // Geometry that exists only in gamedata\levels\<level>\level (no
        // source object covers it); the build-1935 editor never read that
        // file.  Saved in wxConfig.
        viewport_->SetCompiledLevelVisible(!viewport_->IsCompiledLevelVisible());
        wxConfig config("wxSDKEditor");
        config.Write(CompiledLevelKey,viewport_->IsCompiledLevelVisible());config.Flush();
        SetStatusText(viewport_->IsCompiledLevelVisible() ?
            wxString("Compiled game level shown where the scene's own objects do not cover it") :
            wxString("Compiled game level hidden: only the scene's own objects are drawn"));
    },IdToggleCompiledLevel);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->IsCompiledLevelVisible());
    },IdToggleCompiledLevel);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        viewport_->SetMipmapsEnabled(!viewport_->AreMipmapsEnabled());
        wxConfig config("wxSDKEditor");
        config.Write(MipmapsKey,viewport_->AreMipmapsEnabled());config.Flush();
    },IdToggleMipmaps);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->AreMipmapsEnabled());
    },IdToggleMipmaps);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        // Normal RGB and Shadow Factor are shading-debug views; the rest
        // are material views.  Only one of the two kinds is active.
        const int id=event.GetId();
        auto material=EditorMaterialDebugMode::Off;
        auto shading=EditorShadingDebugMode::Off;
        if(id==IdMaterialDebugNormalRgb) shading=EditorShadingDebugMode::NormalRgb;
        else if(id==IdMaterialDebugShadowFactor) shading=EditorShadingDebugMode::ShadowFactor;
        else if(id!=IdMaterialDebugOff)
            material=static_cast<EditorMaterialDebugMode>(id-IdMaterialDebugIds+1);
        viewport_->SetMaterialDebugMode(material);
        viewport_->SetShadingDebugMode(shading);
        wxString status="Material debug: ";
        if(shading==EditorShadingDebugMode::NormalRgb) status+="Normal RGB - smooth normal as color";
        else if(shading==EditorShadingDebugMode::ShadowFactor)
            status+="Shadow Factor - white lit, black shadowed (needs Shadows)";
        else if(material==EditorMaterialDebugMode::Off) status+="off (Lit Texture)";
        else status+=wxString(ToString(material))+" - "+EditorMaterialDebugLegend(material);
        if(material!=EditorMaterialDebugMode::Off&&(viewport_->PreviewMode()==EditorViewportPreviewMode::SolidClay||
            viewport_->PreviewMode()==EditorViewportPreviewMode::Wireframe))
            status+="  [needs View > Textured Preview with textures]";
        SetStatusText(status);
    },IdMaterialDebugOff,IdMaterialDebugShadowFactor);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        const int id=event.GetId();
        const auto material=viewport_->MaterialDebugMode();
        const auto shading=viewport_->ShadingDebugMode();
        bool checked=false;
        if(id==IdMaterialDebugNormalRgb) checked=shading==EditorShadingDebugMode::NormalRgb;
        else if(id==IdMaterialDebugShadowFactor) checked=shading==EditorShadingDebugMode::ShadowFactor;
        else if(id==IdMaterialDebugOff)
            checked=material==EditorMaterialDebugMode::Off&&
                shading!=EditorShadingDebugMode::NormalRgb&&
                shading!=EditorShadingDebugMode::ShadowFactor;
        else checked=static_cast<int>(material)==id-IdMaterialDebugIds+1;
        event.Check(checked);
    },IdMaterialDebugOff,IdMaterialDebugShadowFactor);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        viewport_->SetShadowsEnabled(!viewport_->AreShadowsEnabled());
        wxConfig config("wxSDKEditor");
        config.Write(PreviewModeKey,static_cast<long>(viewport_->PreviewMode()));
        config.Flush();
    },IdLightingShadows);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->AreShadowsEnabled()&&
            viewport_->ShadingMode()==EditorSolidShadingMode::SmoothSolidShadows&&
            !viewport_->IsUnlit());
    },IdLightingShadows);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        float azimuth=0.0f,elevation=0.0f;
        viewport_->LightAngles(azimuth,elevation);
        wxDialog dialog(this,wxID_ANY,"Light Direction");
        auto* sizer=new wxBoxSizer(wxVERTICAL);
        auto* grid=new wxFlexGridSizer(2,6,8);
        auto* azimuthControl=new wxSpinCtrl(&dialog,wxID_ANY,wxEmptyString,
            wxDefaultPosition,wxDefaultSize,wxSP_ARROW_KEYS|wxSP_WRAP,0,359,
            static_cast<int>(std::lround(azimuth))%360);
        auto* elevationControl=new wxSpinCtrl(&dialog,wxID_ANY,wxEmptyString,
            wxDefaultPosition,wxDefaultSize,wxSP_ARROW_KEYS,1,89,
            static_cast<int>(std::lround(elevation)));
        grid->Add(new wxStaticText(&dialog,wxID_ANY,"Azimuth (degrees, 0 = +Z, 90 = +X):"),
            0,wxALIGN_CENTER_VERTICAL);
        grid->Add(azimuthControl);
        grid->Add(new wxStaticText(&dialog,wxID_ANY,"Elevation above horizon (degrees):"),
            0,wxALIGN_CENTER_VERTICAL);
        grid->Add(elevationControl);
        sizer->Add(grid,0,wxALL,10);
        sizer->Add(new wxStaticText(&dialog,wxID_ANY,
            "Default 225 / 35: the build-1935 library preview key light (1,-1,1)."),
            0,wxLEFT|wxRIGHT,10);
        sizer->Add(dialog.CreateSeparatedButtonSizer(wxOK|wxCANCEL),0,wxEXPAND|wxALL,10);
        dialog.SetSizerAndFit(sizer);
        if(dialog.ShowModal()!=wxID_OK) return;
        viewport_->SetLightAngles(static_cast<float>(azimuthControl->GetValue()),
            static_cast<float>(elevationControl->GetValue()));
        wxConfig config("wxSDKEditor");
        config.Write(LightAzimuthKey,static_cast<double>(azimuthControl->GetValue()));
        config.Write(LightElevationKey,static_cast<double>(elevationControl->GetValue()));
        config.Flush();
    },IdLightDirection);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        wxNumberEntryDialog dialog(this,
            "Share of the studio exposure supplied by ambient light.\n"
            "The key light supplies the rest; surfaces never exceed unlit brightness.",
            "Ambient (%):","Ambient Strength",
            static_cast<long>(std::lround(viewport_->AmbientStrength()*100.0f)),0,100);
        if(dialog.ShowModal()!=wxID_OK) return;
        viewport_->SetAmbientStrength(static_cast<float>(dialog.GetValue())/100.0f);
        wxConfig config("wxSDKEditor");
        config.Write(AmbientStrengthKey,static_cast<double>(dialog.GetValue())/100.0);
        config.Flush();
    },IdAmbientStrength);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        const auto debug=event.GetId()==IdDebugNormalRgb?EditorShadingDebugMode::NormalRgb:
            event.GetId()==IdDebugFlatNormals?EditorShadingDebugMode::FlatNormals:
            event.GetId()==IdDebugSmoothNormals?EditorShadingDebugMode::SmoothNormals:
            event.GetId()==IdDebugLightOnly?EditorShadingDebugMode::LightOnly:
            event.GetId()==IdDebugAmbientOnly?EditorShadingDebugMode::AmbientOnly:
                EditorShadingDebugMode::ShadowFactor;
        viewport_->SetShadingDebugMode(viewport_->ShadingDebugMode()==debug?
            EditorShadingDebugMode::Off:debug);
    },IdDebugNormalRgb,IdDebugShadowFactor);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        const int offset=event.GetId()-IdDebugNormalRgb+1;
        event.Check(static_cast<int>(viewport_->ShadingDebugMode())==offset);
    },IdDebugNormalRgb,IdDebugShadowFactor);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleSelectedVertexNormals();},
        IdDebugShowNormals);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->AreSelectedVertexNormalsVisible());
    },IdDebugShowNormals);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        viewport_->ToggleSpecular();wxConfig config("wxSDKEditor");
        config.Write(StudioSpecularKey,viewport_->IsSpecularEnabled());config.Flush();
    },IdToggleStudioSpecular);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->IsSpecularEnabled());
    },IdToggleStudioSpecular);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        viewport_->SetKeyLightFollowsCamera(!viewport_->KeyLightFollowsCamera());
        wxConfig config("wxSDKEditor");
        config.Write(KeyLightFollowsCameraKey,viewport_->KeyLightFollowsCamera());config.Flush();
    },IdKeyLightFollowsCamera);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->KeyLightFollowsCamera());
    },IdKeyLightFollowsCamera);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        EditorMouseLookSettings settings=viewport_->MouseLookSettings();
        if(event.GetId()==IdInvertHorizontalLook)
            settings.invertHorizontal=!settings.invertHorizontal;
        else settings.invertVertical=!settings.invertVertical;
        viewport_->SetMouseLookSettings(settings);
        wxConfig config("wxSDKEditor");
        config.Write(InvertHorizontalKey,settings.invertHorizontal);
        config.Write(InvertVerticalKey,settings.invertVertical);
        config.Flush();
    },IdInvertHorizontalLook,IdInvertVerticalLook);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        const auto& settings=viewport_->MouseLookSettings();
        event.Check(event.GetId()==IdInvertHorizontalLook
            ? settings.invertHorizontal : settings.invertVertical);
    },IdInvertHorizontalLook,IdInvertVerticalLook);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        const auto current=viewport_->MouseLookSettings();
        wxTextEntryDialog dialog(this,"Sensitivity in degrees per pixel (0.01 to 5.0):",
            "Mouse Look Sensitivity",wxString::Format("%.3f",current.sensitivity));
        if(dialog.ShowModal()!=wxID_OK) return;
        double value=0.0;
        if(!dialog.GetValue().ToDouble(&value) || value<0.01 || value>5.0)
        { dialogService_.Warning("Invalid sensitivity","Enter a value from 0.01 through 5.0."); return; }
        EditorMouseLookSettings settings=current;
        settings.sensitivity=static_cast<float>(value);
        viewport_->SetMouseLookSettings(settings);
        wxConfig config("wxSDKEditor");config.Write(MouseSensitivityKey,value);config.Flush();
    },IdMouseLookSensitivity);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        wxTextEntryDialog dialog(this,"Movement speed in world units per second (0.5 to 50):",
            "Camera Movement Speed",wxString::Format("%.2f",viewport_->CameraMovementSpeed()));
        if(dialog.ShowModal()!=wxID_OK) return;
        double value=0.0;
        if(!dialog.GetValue().ToDouble(&value)||value<0.5||value>50.0)
        { dialogService_.Warning("Invalid movement speed","Enter a value from 0.5 through 50.");return; }
        viewport_->SetCameraMovementSpeed(static_cast<float>(value));
        SetStatusText(wxString::Format("Camera movement speed: %.2f units/s",value));
    },IdCameraMovementSpeed);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->ToggleSmallObjectCulling();},
        IdSmallObjectCulling);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->IsSmallObjectCullingEnabled());},IdSmallObjectCulling);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        const bool distance=event.GetId()==IdShadowCasterDistance;
        const double current=distance?viewport_->ShadowCasterDistance():
            viewport_->ShadowSmallObjectThreshold();
        wxTextEntryDialog dialog(this,distance?
            "Shadow caster distance (25 to 1000 world units):":
            "Minimum shadow-caster radius (0 to 10 world units):",
            "Shadow Performance",wxString::Format("%.2f",current));
        if(dialog.ShowModal()!=wxID_OK)return;double value=0.0;
        if(!dialog.GetValue().ToDouble(&value)||(distance?(value<25||value>1000):
                (value<0||value>10)))
        {dialogService_.Warning("Invalid shadow setting","Enter a value inside the displayed range.");return;}
        if(distance)viewport_->SetShadowCasterDistance(static_cast<float>(value));
        else viewport_->SetShadowSmallObjectThreshold(static_cast<float>(value));
    },IdShadowCasterDistance,IdShadowSmallObjectThreshold);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){
        wxTextEntryDialog dialog(this,"Maximum shadow caster instances (64 to 4096):",
            "Shadow Performance",wxString::Format("%zu",
                viewport_->MaximumShadowCasterInstances()));
        if(dialog.ShowModal()!=wxID_OK)return;long value=0;
        if(!dialog.GetValue().ToLong(&value)||value<64||value>4096)
        {dialogService_.Warning("Invalid shadow caster limit","Enter a value from 64 through 4096.");return;}
        viewport_->SetMaximumShadowCasterInstances(static_cast<std::size_t>(value));
    },IdMaximumShadowCasters);
    Bind(wxEVT_MENU,[this](wxCommandEvent&){viewport_->TogglePerObjectSubmission();},
        IdPerObjectSubmission);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Check(viewport_->IsPerObjectSubmissionEnabled());},IdPerObjectSubmission);
    Bind(wxEVT_MENU,[this](wxCommandEvent& event){
        if(event.GetId()==IdCameraSweepBenchmark) viewport_->StartCameraSweep(10.0);
        else viewport_->StartFrameCapture(10.0);
        SetStatusText("Capturing viewport frame statistics for 10 seconds...");
    },IdCaptureFrameStatistics,IdCameraSweepBenchmark);
    Bind(wxEVT_UPDATE_UI,[this](wxUpdateUIEvent& event){
        event.Enable(!viewport_->IsFrameCaptureActive());},
        IdCaptureFrameStatistics,IdCameraSweepBenchmark);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnToggleMoveSnap,
        this, IdToggleMoveSnap);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateMoveSnap,
        this, IdToggleMoveSnap);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnAbout, this, wxID_ABOUT);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnAddDemoObject, this, IdAddDemoObject);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnAddDemoGroup, this, IdAddDemoGroup);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnDeleteSelected, this, IdDeleteSelected);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnMoveSelected, this, IdMoveSelected);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnAdapterStatus, this, IdAdapterStatus);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnHistoricalConversionSummary,
        this, IdHistoricalConversionSummary);
    Bind(wxEVT_UPDATE_UI,
        &wxSDKEditorFrame::OnUpdateHistoricalConversionSummary,
        this, IdHistoricalConversionSummary);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnObjectLibrarySummary,
        this, IdObjectLibrarySummary);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnImportPathList, this, IdImportPathList);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnInspectHistoricalScene,
        this, IdInspectHistoricalScene);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnFindItem, this, IdFindItem);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnShowSelection, this, IdShowSelection);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnClearSelection, this, IdClearSelection);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnSelectTool, this, IdToolSelect);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnMoveTool, this, IdToolMove);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnPlaceObjectTool,
        this, IdToolPlaceObject);
    Bind(wxEVT_MENU, &wxSDKEditorFrame::OnPlaceLightTool,
        this, IdToolPlaceLight);
    Bind(wxEVT_UPDATE_UI, &wxSDKEditorFrame::OnUpdateToolMode,
        this, IdToolSelect, IdToolPlaceLight);
}

void wxSDKEditorFrame::CreateEditorToolbar()
{
    wxToolBar* toolbar = CreateToolBar(wxTB_HORIZONTAL | wxTB_FLAT | wxTB_TEXT);
    toolbar->AddTool(IdToolSelect, "Select",
        wxArtProvider::GetBitmap(wxART_TICK_MARK, wxART_TOOLBAR),
        "Select preview objects", wxITEM_RADIO);
    toolbar->AddTool(IdToolMove, "Move",
        wxArtProvider::GetBitmap(wxART_GO_FORWARD, wxART_TOOLBAR),
        "Move selected preview object", wxITEM_RADIO);
    toolbar->AddTool(IdToolPlaceObject, "Object",
        wxArtProvider::GetBitmap(wxART_PLUS, wxART_TOOLBAR),
        "Place synthetic object", wxITEM_RADIO);
    toolbar->AddTool(IdToolPlaceLight, "Light",
        wxArtProvider::GetBitmap(wxART_TIP, wxART_TOOLBAR),
        "Place synthetic light", wxITEM_RADIO);
    toolbar->AddSeparator();
    toolbar->AddTool(wxID_UNDO, "Undo",
        wxArtProvider::GetBitmap(wxART_UNDO, wxART_TOOLBAR));
    toolbar->AddTool(wxID_REDO, "Redo",
        wxArtProvider::GetBitmap(wxART_REDO, wxART_TOOLBAR));
    toolbar->AddSeparator();
    toolbar->AddTool(IdDeleteSelected, "Delete",
        wxArtProvider::GetBitmap(wxART_DELETE, wxART_TOOLBAR));
    toolbar->AddTool(IdFrameSelected, "Frame",
        wxArtProvider::GetBitmap(wxART_FIND, wxART_TOOLBAR));
    toolbar->AddCheckTool(IdToggleMoveSnap, "Snap",
        wxArtProvider::GetBitmap(wxART_LIST_VIEW, wxART_TOOLBAR),
        wxNullBitmap, "Snap placement and move to 1.0-unit grid");
    toolbar->Realize();
    toolbar->ToggleTool(IdToolSelect, true);
}

void wxSDKEditorFrame::SetToolMode(EditorToolMode mode)
{
    if (treePresenter_)
    {
        treePresenter_->SetToolMode(mode);
        mode = treePresenter_->GetToolMode();
    }
    if (viewport_)
    {
        const EditorAssetDescriptor* descriptor = nullptr;
        if (treePresenter_)
        {
            if (mode == EditorToolMode::PlaceObject)
                descriptor = treePresenter_->AssetCatalog().FindById(
                    "demo.physic_object");
            else if (mode == EditorToolMode::PlaceLight)
                descriptor = treePresenter_->AssetCatalog().FindById(
                    "demo.point_light");
            else if (mode == EditorToolMode::PlaceAsset)
                descriptor = treePresenter_->SelectedAsset();
        }
        viewport_->SetPlacementDescriptor(descriptor);
        viewport_->SetToolMode(mode);
    }
}

void wxSDKEditorFrame::CreateWorkspace()
{
    EditorStartupPhaseScope auiTiming(EditorStartupPhase::AuiPaneCreation);
    auiManager_.SetManagedWindow(this);

    auto* treePanel = new wxPanel(this);
    auto* treeSizer = new wxBoxSizer(wxVERTICAL);
    treeSizer->Add(new wxStaticText(treePanel, wxID_ANY, "Scene / Objects"),
        0, wxALL, 8);
    editorTree_ = new wxEditorTree(treePanel);
    editorTree_->Bind(wxEVT_KEY_DOWN,
        &wxSDKEditorFrame::OnTreeKeyDown, this);
    editorTree_->Bind(wxEVT_TREE_END_LABEL_EDIT,
        &wxSDKEditorFrame::OnTreeEndLabelEdit, this);
    editorTree_->Bind(wxEVT_TREE_SEL_CHANGED,
        &wxSDKEditorFrame::OnTreeSelectionChanged, this);
    treeSizer->Add(editorTree_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    treePanel->SetSizer(treeSizer);

    viewport_ = new wxEditorViewport(this);
    {
        wxConfig config("wxSDKEditor");
        EditorMouseLookSettings settings;
        config.Read(InvertHorizontalKey, &settings.invertHorizontal, false);
        config.Read(InvertVerticalKey, &settings.invertVertical, false);
        double sensitivity = settings.sensitivity;
        config.Read(MouseSensitivityKey, &sensitivity,
            static_cast<double>(settings.sensitivity));
        settings.sensitivity = static_cast<float>(sensitivity);
        viewport_->SetMouseLookSettings(settings);
        long shadingMode=static_cast<long>(EditorSolidShadingMode::SmoothSolidShadows);
        config.Read(ShadingModeKey,&shadingMode,shadingMode);
        if(shadingMode<static_cast<long>(EditorSolidShadingMode::Unlit)||
            shadingMode>static_cast<long>(EditorSolidShadingMode::SmoothSolidShadows))
            shadingMode=static_cast<long>(EditorSolidShadingMode::SmoothSolidShadows);
        viewport_->SetShadingMode(static_cast<EditorSolidShadingMode>(shadingMode));
        bool specular=true;config.Read(StudioSpecularKey,&specular,true);
        if(viewport_->IsSpecularEnabled()!=specular) viewport_->ToggleSpecular();
        bool followCamera=false;
        config.Read(KeyLightFollowsCameraKey,&followCamera,false);
        viewport_->SetKeyLightFollowsCamera(followCamera);
        long previewMode=-1;
        config.Read(PreviewModeKey,&previewMode,previewMode);
        if(previewMode>=static_cast<long>(EditorViewportPreviewMode::UnlitTextured)&&
            previewMode<=static_cast<long>(EditorViewportPreviewMode::Wireframe))
            viewport_->SetPreviewMode(static_cast<EditorViewportPreviewMode>(previewMode));
        bool gameInvisible=true;
        config.Read(GameInvisibleKey,&gameInvisible,true);
        viewport_->SetGameInvisibleVisible(gameInvisible);
        bool compiledLevel=true;
        config.Read(CompiledLevelKey,&compiledLevel,true);
        viewport_->SetCompiledLevelVisible(compiledLevel);
        long rig=static_cast<long>(EditorLightingRig::Studio);
        config.Read(LightingRigKey,&rig,rig);
        if(rig==static_cast<long>(EditorLightingRig::LibraryPreview)&&!viewport_->IsUnlit())
            viewport_->SetLightingRig(EditorLightingRig::LibraryPreview);
        double azimuth=0.0,elevation=0.0;
        if(config.Read(LightAzimuthKey,&azimuth)&&config.Read(LightElevationKey,&elevation))
            viewport_->SetLightAngles(static_cast<float>(azimuth),static_cast<float>(elevation));
        double ambient=-1.0;
        if(config.Read(AmbientStrengthKey,&ambient)&&ambient>=0.0&&ambient<=1.0)
            viewport_->SetAmbientStrength(static_cast<float>(ambient));
        long filter=static_cast<long>(EditorTextureFilter::Anisotropic8);
        config.Read(TextureFilterKey,&filter,filter);
        if(filter>=0&&filter<static_cast<long>(EditorTextureFilterCount))
            viewport_->SetTextureFilter(static_cast<EditorTextureFilter>(filter));
        bool mipmaps=true;
        config.Read(MipmapsKey,&mipmaps,true);
        viewport_->SetMipmapsEnabled(mipmaps);
    }
    viewport_->SetGameDataRoot(&gameDataRoot_);
    viewport_->SetSelectionHandler([this](const std::string& logicalPath) {
        const EditorStaticMeshPickResult pick = viewport_->LastMeshPick();
        const bool picked = pick.hit && pick.logicalPath == logicalPath;
        if (picked && logicalPath.rfind("compiled:", 0) == 0)
        {
            treePresenter_->SelectCompiledLevel(logicalPath, pick.meshIndex);
            sceneInspector_->SelectCompiledPart(logicalPath);
        }
        else
            treePresenter_->SelectLogicalPath(logicalPath);
        // The Material Inspector shows the clicked surface.
        const EditorStaticAssetGeometry* geometry =
            picked ? treePresenter_->GeometryCache().Find(pick.assetId) : nullptr;
        if (geometry && pick.meshIndex < geometry->meshes.size() &&
            pick.triangleIndex < geometry->meshes[pick.meshIndex].faceSurfaces.size())
        {
            RefreshMaterialInspector(true);
            if (materialInspector_->AssetId() == pick.assetId)
                materialInspector_->SelectSlot(
                    geometry->meshes[pick.meshIndex].faceSurfaces[pick.triangleIndex]);
        }
    });
    propertyPanel_ = new wxPropertyPanel(this);
    propertyPanel_->ShowPlaceholder("Properties placeholder");

    output_ = new wxTextCtrl(this, wxID_ANY,
        "wxSDKEditor experimental shell ready.", wxDefaultPosition,
        wxDefaultSize, wxTE_MULTILINE | wxTE_READONLY);
    assetBrowser_ = new wxAssetBrowser(this);
    objectLibraryBrowser_ = new wxObjectLibraryBrowser(this);
    objectLibraryBrowser_->SetGameDataRoot(&gameDataRoot_);
    sceneInspector_ = new wxSceneInspector(this);
    materialInspector_ = new wxMaterialInspector(this);

    auiManager_.AddPane(treePanel, wxAuiPaneInfo().Name(SceneTreePane)
        .Caption("Scene / Objects").Left().Layer(1).Position(0)
        .BestSize(260, 600).MinSize(180, 180).CloseButton(true)
        .MaximizeButton(true).Resizable(true));
    auiManager_.AddPane(propertyPanel_, wxAuiPaneInfo().Name(PropertiesPane)
        .Caption("Properties").Right().Layer(1).Position(0)
        .BestSize(320, 600).MinSize(220, 180).CloseButton(true)
        .MaximizeButton(true).Resizable(true));
    auiManager_.AddPane(output_, wxAuiPaneInfo().Name(OutputPane)
        .Caption("Output").Bottom().Layer(1).Position(0)
        .BestSize(-1, 170).MinSize(240, 100).CloseButton(true)
        .MaximizeButton(true).Resizable(true));
    auiManager_.AddPane(assetBrowser_, wxAuiPaneInfo().Name(AssetBrowserPane)
        .Caption("Asset Browser").Left().Layer(1).Position(1)
        .BestSize(280, 420).MinSize(220, 220).CloseButton(true)
        .MaximizeButton(true).Resizable(true));
    auiManager_.AddPane(objectLibraryBrowser_,
        wxAuiPaneInfo().Name(ObjectLibraryPane).Caption("Object Library")
        .Left().Layer(2).Position(2).BestSize(310, 500).MinSize(240, 240)
        .CloseButton(true).MaximizeButton(true).Resizable(true));
    auiManager_.AddPane(sceneInspector_,
        wxAuiPaneInfo().Name(SceneInspectorPane).Caption("Scene Inspector")
        .Right().Layer(2).Position(1).BestSize(380, 500)
        .MinSize(260, 220).CloseButton(true).MaximizeButton(true)
        .Resizable(true).Hide());
    auiManager_.AddPane(materialInspector_,
        wxAuiPaneInfo().Name(MaterialInspectorPane).Caption("Material Inspector")
        .Right().Layer(2).Position(2).BestSize(440, 560)
        .MinSize(280, 240).CloseButton(true).MaximizeButton(true)
        .Resizable(true).Hide());
    auiManager_.AddPane(viewport_, wxAuiPaneInfo().Name(ViewportPane)
        .Caption("Viewport").CenterPane().PaneBorder(false)
        .CloseButton(false).Floatable(false).Dockable(false));
    auiManager_.Update();
    defaultPerspective_ = auiManager_.SavePerspective();
    RestoreLayout();

    treePresenter_ = std::make_unique<EditorTreePresenter>(
        document_, *editorTree_, *propertyPanel_, dialogService_,
        [this](const std::string& message) { SetStatusText(message); },
        [this](const std::string& message) {
            output_->AppendText("\n" + wxString::FromUTF8(message) + "\n");
        }, [this](const std::string&) { UpdateDocumentTitle(); },
        [this](const EditorPreviewScene& scene) {
            viewport_->SetPreviewScene(scene);
        }, [this](const EditorRenderScene& scene) {
            std::vector<std::string> sceneAssets;
            for (const auto& instance : scene.Instances())
                if (!instance.assetId.empty()) sceneAssets.push_back(instance.assetId);
            std::sort(sceneAssets.begin(), sceneAssets.end());
            sceneAssets.erase(std::unique(sceneAssets.begin(), sceneAssets.end()),
                sceneAssets.end());
            objectLibraryBrowser_->SetCurrentSceneAssets(sceneAssets);
            viewport_->SetRenderScene(scene,
                &treePresenter_->RenderAssets(),
                &treePresenter_->GeometryCache());
        });
    treePresenter_->AttachHistoricalDocument(historicalDocument_);
    objectLibraryBrowser_->SetLoadHandler([this]() { OnLoadObjectLibrary(); });
    objectLibraryBrowser_->SetClearHandler([this]() { OnClearObjectLibrary(); });
    viewport_->SetTransformHandler(
        [this](const std::string& path, const EditorTransform& transform) {
            return treePresenter_->SetLogicalTransform(path, transform);
        });
    viewport_->SetPlacementHandler(
        [this](EditorToolMode mode, const EditorTransform& transform) {
            if (treePresenter_->GetToolMode() != mode)
                treePresenter_->SetToolMode(mode);
            return treePresenter_->PlaceAt(transform);
        });
    viewport_->SetCancelToolHandler([this]() {
        treePresenter_->CancelActiveTool();
        viewport_->SetToolMode(EditorToolMode::Select);
    });
    assetBrowser_->SetActivateHandler([this](const std::string& assetId) {
        if (treePresenter_->SelectAsset(assetId))
            SetToolMode(EditorToolMode::PlaceAsset);
    });
    assetBrowser_->SetLoadHandler([this]() { OnLoadMetadata(); });
    assetBrowser_->SetClearHandler([this]() { OnClearImportedMetadata(); });
    assetBrowser_->SetStatusHandler([this](const std::string& message) {
        SetStatusText(message);
        output_->AppendText("\n" + wxString::FromUTF8(message) + "\n");
    });
    treePresenter_->InitializeDemo();
    viewport_->SetAssetProgressHandler([this](
        const EditorViewportAssetProgress& progress) {
        geometryQueued_ = progress.geometryQueued;
        geometryDecoded_ = progress.geometryDecoded;
        gpuResident_ = progress.gpuResident;
        texturesRequested_ = progress.texturesRequested;
        texturesPending_ = progress.texturesPending;
        texturesLoaded_ = progress.texturesLoaded;
        texturesFailed_ = progress.texturesFailed;
        texturesUnavailable_ = progress.texturesUnavailable;
    });
    viewport_->SetPerformanceReportHandler([this](const std::string& summary) {
        SetStatusText("Viewport frame statistics captured (see Output).");
        output_->AppendText("\n" + wxString::FromUTF8(summary) + "\n");
    });
    SetToolMode(EditorToolMode::Select);
}

wxSDKEditorFrame::~wxSDKEditorFrame()
{
    closing_ = true;
    backgroundTimer_.Stop();
    objectLibraryIndexer_.Cancel();
    SaveLayout();
    if (editorTree_)
    {
        editorTree_->Unbind(wxEVT_KEY_DOWN,
            &wxSDKEditorFrame::OnTreeKeyDown, this);
        editorTree_->Unbind(wxEVT_TREE_END_LABEL_EDIT,
            &wxSDKEditorFrame::OnTreeEndLabelEdit, this);
        editorTree_->Unbind(wxEVT_TREE_SEL_CHANGED,
            &wxSDKEditorFrame::OnTreeSelectionChanged, this);
    }
    treePresenter_.reset();
    auiManager_.UnInit();
}

void wxSDKEditorFrame::RestoreLayout()
{
    wxConfig config("wxSDKEditor");
    wxString perspective;
    if (!config.Read(PerspectiveKey, &perspective) || perspective.empty())
        return;

    if (!auiManager_.LoadPerspective(perspective, true))
        auiManager_.LoadPerspective(defaultPerspective_, true);
    auiManager_.Update();
}

void wxSDKEditorFrame::SaveLayout()
{
    wxConfig config("wxSDKEditor");
    config.Write(PerspectiveKey, auiManager_.SavePerspective());
    config.Flush();
}

void wxSDKEditorFrame::ResetLayout()
{
    auiManager_.LoadPerspective(defaultPerspective_, true);
    auiManager_.Update();
    SaveLayout();
    SetStatusText("Editor layout reset.");
}

void wxSDKEditorFrame::TogglePane(const char* paneName)
{
    wxAuiPaneInfo& pane = auiManager_.GetPane(paneName);
    if (!pane.IsOk())
        return;
    pane.Show(!pane.IsShown());
    auiManager_.Update();
}

void wxSDKEditorFrame::UpdatePaneMenu(
    wxUpdateUIEvent& event, const char* paneName)
{
    const wxAuiPaneInfo& pane = auiManager_.GetPane(paneName);
    event.Check(pane.IsOk() && pane.IsShown());
}

void wxSDKEditorFrame::OnExit(wxCommandEvent&)
{
    Close(false);
}

void wxSDKEditorFrame::OnClose(wxCloseEvent& event)
{
    if (ConfirmSaveChanges())
    {
        closing_ = true;
        backgroundTimer_.Stop();
        objectLibraryIndexer_.Cancel();
        event.Skip();
    }
    else
        event.Veto();
}

void wxSDKEditorFrame::OnNewDocument(wxCommandEvent&)
{
    if (!ConfirmSaveChanges())
        return;
    treePresenter_->NewDocument();
    SetToolMode(EditorToolMode::Select);
}

void wxSDKEditorFrame::OnOpenDocument(wxCommandEvent&)
{
    if (!ConfirmSaveChanges())
        return;

    wxFileDialog dialog(this, "Open development tree snapshot", wxEmptyString,
        wxEmptyString, SnapshotWildcard, wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK)
        return;
    if (treePresenter_->LoadSnapshot(
        std::filesystem::path(dialog.GetPath().ToStdWstring())))
        SetToolMode(EditorToolMode::Select);
}

void wxSDKEditorFrame::OnOpenHistoricalScene(wxCommandEvent&)
{
    if (!ConfirmSaveChanges())
        return;
    wxFileDialog dialog(this, "Open historical X-Ray scene read-only",
        wxEmptyString, wxEmptyString,
        "Historical X-Ray scenes (*.level)|*.level|All files (*.*)|*.*",
        wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK)
        return;

    EditorSceneManifest manifest;
    std::string reason;
    EditorHistoricalSceneProbe probe;
    if (!probe.ProbeSceneFile(
        std::filesystem::path(dialog.GetPath().ToStdWstring()),
        manifest, &reason) ||
        !treePresenter_->OpenHistoricalScene(std::move(manifest), &reason))
    {
        dialogService_.Error("Historical scene open failed", reason.c_str());
        SetStatusText("Historical scene open failed: " + reason);
        return;
    }

    EnsureObjectLibraryForScene(historicalDocument_.GetSourcePath());
    EnsureGameDataRootForScene();

    SetToolMode(EditorToolMode::Select);
    const EditorSceneManifest& source = historicalDocument_.GetManifest();
    const std::string summary = "Historical scene opened read-only: file=" +
        historicalDocument_.GetDisplayName() + ", version=" +
        std::to_string(source.version) + ", bytes=" +
        std::to_string(source.totalSize) + ", declared=" +
        (source.hasDeclaredObjectCount
            ? std::to_string(source.declaredObjectCount) : "unknown") +
        ", confirmed=" +
        std::to_string(historicalDocument_.GetConfirmedObjectCount()) +
        ", named=" +
        std::to_string(historicalDocument_.GetNamedObjectCount()) +
        ", transformed=" +
        std::to_string(historicalDocument_.GetTransformedObjectCount()) +
        ", compressed=" + std::to_string(source.compressedChunkCount) +
        ", decompressed=" + std::to_string(source.decompressedChunkCount) +
        ", decompression_failed=" +
        std::to_string(source.decompressionFailureCount) +
        ", bodies_unsupported=" +
        std::to_string(historicalDocument_.GetUnsupportedBodyCount()) +
        ", spawn_models=" + std::to_string(treePresenter_->GameModelCount()) +
        (treePresenter_->CompiledLevelBusy() ? ", compiled_level=building" : "") +
        ", diagnostics=" + std::to_string(source.diagnostics.size()) + ".";
    output_->AppendText("\n" + wxString::FromUTF8(summary) + "\n");
    SetStatusText(summary);
    UpdateDocumentTitle();
}

void wxSDKEditorFrame::OnConvertHistoricalScene(wxCommandEvent&)
{
    if (!treePresenter_ || !treePresenter_->CanConvertHistoricalScene())
        return;

    EditorHistoricalConversionOptions options;
    EditorHistoricalConversionReport preview;
    std::string reason;
    if (!treePresenter_->PreviewHistoricalConversion(options, preview, &reason))
    {
        dialogService_.Error("Historical conversion unavailable", reason.c_str());
        return;
    }

    const wxString message = wxString::Format(
        "Source records: %zu\nFully convertible: %zu\nPartially convertible: %zu\n"
        "Placeholder candidates: %zu\nSkipped: %zu\n\n"
        "Choose which non-full records to include. The result is a separate "
        "editable snapshot and cannot be saved back to .level.",
        preview.totalHistoricalRecords, preview.fullyConverted,
        preview.partiallyConverted, preview.placeholderConverted,
        preview.skipped);
    wxArrayString choices;
    choices.Add("Include partially converted specialized records");
    choices.Add("Include generic unsupported placeholders");
    wxMultiChoiceDialog dialog(this, message,
        "Convert Historical Scene to Editable Copy", choices);
    wxArrayInt defaults;
    defaults.Add(0);
    defaults.Add(1);
    dialog.SetSelections(defaults);
    if (dialog.ShowModal() != wxID_OK)
        return;

    options.includePartial = false;
    options.includeGenericPlaceholders = false;
    for (const int selected : dialog.GetSelections())
    {
        if (selected == 0) options.includePartial = true;
        if (selected == 1) options.includeGenericPlaceholders = true;
    }

    EditorHistoricalConversionReport report;
    if (!treePresenter_->ConvertHistoricalSceneToEditableCopy(
        options, report, &reason))
    {
        dialogService_.Error("Historical conversion failed", reason.c_str());
        return;
    }
    SetToolMode(EditorToolMode::Select);
    auiManager_.GetPane(OutputPane).Show(true);
    auiManager_.Update();
    dialogService_.Info("Historical conversion complete",
        report.BuildSummary().c_str());
    UpdateDocumentTitle();
}

void wxSDKEditorFrame::OnUpdateConvertHistoricalScene(wxUpdateUIEvent& event)
{
    event.Enable(treePresenter_ && treePresenter_->CanConvertHistoricalScene());
}

void wxSDKEditorFrame::OnHistoricalConversionSummary(wxCommandEvent&)
{
    std::string summary;
    std::string reason;
    if (!treePresenter_ ||
        !treePresenter_->GetHistoricalConversionSummary(summary, &reason))
    {
        dialogService_.Warning("Historical Conversion Summary", reason.c_str());
        return;
    }
    output_->AppendText("\nHistorical Conversion Summary\n" +
        wxString::FromUTF8(summary) + "\n");
    dialogService_.Info("Historical Conversion Summary", summary.c_str());
}

void wxSDKEditorFrame::OnUpdateHistoricalConversionSummary(
    wxUpdateUIEvent& event)
{
    event.Enable(treePresenter_ &&
        treePresenter_->HasHistoricalConversionSummary());
}

void wxSDKEditorFrame::OnLoadObjectLibrary()
{
    wxDirDialog dialog(this, "Choose SDK data root containing _objects_ (or objects)",
        wxEmptyString, wxDD_DIR_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK) return;
    ConfigureObjectLibraryRoot(
        std::filesystem::path(dialog.GetPath().ToStdWstring()), true);
}

bool wxSDKEditorFrame::ConfigureObjectLibraryRoot(
    const std::filesystem::path& dataRoot, bool persist, bool reportErrors)
{
    EditorStartupPhaseScope validationTiming(EditorStartupPhase::SdkRootValidation);
    std::error_code error;
    const std::filesystem::path canonical =
        std::filesystem::weakly_canonical(dataRoot, error);
    if (error || !std::filesystem::is_directory(canonical, error))
    {
        if (reportErrors) dialogService_.Error("Object Library configuration failed",
            "The selected SDK data root is not a readable directory.");
        return false;
    }
    std::filesystem::path libraryRoot;
    const std::string leaf = canonical.filename().string();
    if (leaf == "_objects_" || leaf == "objects")
        libraryRoot = canonical;
    else if (std::filesystem::is_directory(canonical / "_objects_", error))
        libraryRoot = canonical / "_objects_";
    else if (std::filesystem::is_directory(canonical / "objects", error))
        libraryRoot = canonical / "objects";
    else
    {
        if (reportErrors) dialogService_.Error("Object Library configuration failed",
            "No canonical _objects_ directory was found under the selected root.");
        return false;
    }
    if (persist)
    {
        wxConfig config("wxSDKEditor");
        config.Write(SdkDataRootKey, wxString(canonical.wstring()));
        config.Flush();
    }
    objectLibraryRoot_ = libraryRoot;
    // Textures follow the Object Library without another question when a
    // game-data folder sits beside it and none was chosen explicitly.
    if (!gameDataRoot_.IsUsable()) AutoDetectGameDataRoot(false);
    const bool started = objectLibraryIndexer_.Request(libraryRoot);
    const auto snapshot = objectLibraryIndexer_.Snapshot();
    SetStatusText(wxString::Format("%s: %zu / %zu files",
        EditorBackgroundStatusName(EditorBackgroundStatus::IndexingLibrary),
        snapshot.filesIndexed, snapshot.totalEstimate));
    if (started) output_->AppendText("\nObject Library indexing started.\n");
    return true;
}

void wxSDKEditorFrame::OnConfigureGameDataRoot()
{
    wxDirDialog dialog(this,
        "Choose the game-data root (folder containing textures and shaders.xr)",
        wxEmptyString, wxDD_DIR_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK) return;
    ConfigureGameDataRoot(std::filesystem::path(dialog.GetPath().ToStdWstring()), true);
}

bool wxSDKEditorFrame::ConfigureGameDataRoot(const std::filesystem::path& selected,
    bool persist, bool reportErrors)
{
    const auto started = std::chrono::steady_clock::now();
    const EditorGameDataRootReport& report = gameDataRoot_.Configure(selected);
    const double milliseconds = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    output_->AppendText(wxString::Format("\nGame-data root %s: %s (%.1f ms)\n",
        wxString(selected.wstring()), wxString::FromUTF8(report.Summary()), milliseconds));
    objectLibraryBrowser_->RefreshDetails();
    // Spawn points draw their game models from <root>\meshes.
    if (treePresenter_) treePresenter_->SetGameDataRoot(report.Usable() ? report.gameDataRoot :
        std::filesystem::path());
    viewport_->Refresh(false);
    if (!report.Usable())
    {
        if (reportErrors) dialogService_.Error("Game-data root configuration failed",
            report.textureReason.c_str());
        SetStatusText("Textures: game-data root unusable");
        return false;
    }
    if (persist)
    {
        wxConfig config("wxSDKEditor");
        config.Write(GameDataRootKey, wxString(selected.wstring()));
        config.Flush();
    }
    SetStatusText(wxString::FromUTF8("Textures: " + report.Summary()));
    return true;
}

void wxSDKEditorFrame::ClearGameDataRoot()
{
    gameDataRoot_.Clear();
    if (treePresenter_) treePresenter_->SetGameDataRoot({});
    wxConfig config("wxSDKEditor");
    config.DeleteEntry(GameDataRootKey);
    config.Flush();
    objectLibraryBrowser_->RefreshDetails();
    viewport_->Refresh(false);
    output_->AppendText("\nGame-data root cleared; surfaces draw as clay.\n");
}

bool wxSDKEditorFrame::AutoDetectGameDataRoot(bool persist)
{
    const auto candidates = FindEditorGameDataRootCandidates(objectLibraryRoot_);
    for (const auto& candidate : candidates)
        if (ConfigureGameDataRoot(candidate, persist, false))
        {
            output_->AppendText("Game-data root detected beside the Object Library "
                "(change it in Tools > SDK Data Paths).\n");
            return true;
        }
    return false;
}

void wxSDKEditorFrame::EnsureGameDataRootForScene()
{
    // The Object Library prompt comes first; once it is configured, a
    // game-data folder beside it is picked up without a second question.
    if (gameDataRoot_.IsUsable() || gameDataRootPrompted_ || objectLibraryRoot_.empty())
        return;
    if (AutoDetectGameDataRoot(false)) return;
    gameDataRootPrompted_ = true;
    if (wxMessageBox("Surfaces of this level reference textures, but no game-data root "
            "(a folder containing textures and shaders.xr) is configured. Without it "
            "surfaces are drawn as clay.\n\nConfigure the game-data root now?",
            "Textures unavailable", wxYES_NO | wxICON_INFORMATION, this) == wxYES)
        OnConfigureGameDataRoot();
}

void wxSDKEditorFrame::ShowSdkDataPathsDialog()
{
    wxDialog dialog(this, wxID_ANY, "SDK Data Paths", wxDefaultPosition,
        wxSize(720, 330), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* root = new wxBoxSizer(wxVERTICAL);
    const auto pathField = [&dialog]()
    {
        return new wxTextCtrl(&dialog, wxID_ANY, wxEmptyString, wxDefaultPosition,
            wxDefaultSize, wxTE_READONLY);
    };
    auto* libraryPath = pathField();
    auto* libraryStatus = new wxStaticText(&dialog, wxID_ANY, wxEmptyString);
    auto* gamePath = pathField();
    auto* gameStatus = new wxStaticText(&dialog, wxID_ANY, wxEmptyString);
    auto* libraryBrowse = new wxButton(&dialog, wxID_ANY, "Browse...");
    auto* gameBrowse = new wxButton(&dialog, wxID_ANY, "Browse...");
    auto* gameDetect = new wxButton(&dialog, wxID_ANY, "Detect");
    auto* gameClear = new wxButton(&dialog, wxID_ANY, "Clear");
    const auto refresh = [&]()
    {
        libraryPath->SetValue(wxString(objectLibraryRoot_.wstring()));
        const auto index = objectLibraryIndexer_.Snapshot();
        libraryStatus->SetLabel(objectLibraryRoot_.empty() ? wxString("Not configured.") :
            treePresenter_->ObjectLibrary().IsLoaded() ? wxString::Format(
                "Indexed: %zu entries.", treePresenter_->ObjectLibrary().Entries().size()) :
            wxString::Format("Indexing: %zu / %zu files.", index.filesIndexed,
                index.totalEstimate));
        const auto& report = gameDataRoot_.Report();
        gamePath->SetValue(wxString(report.selected.wstring()));
        gameStatus->SetLabel(wxString::FromUTF8(report.Summary()));
        gameDetect->Enable(!objectLibraryRoot_.empty());
        dialog.Layout();
    };
    const auto row = [&](const char* label, wxTextCtrl* path,
        std::initializer_list<wxButton*> buttons, wxStaticText* status)
    {
        root->Add(new wxStaticText(&dialog, wxID_ANY, label), 0, wxLEFT | wxRIGHT | wxTOP, 10);
        auto* line = new wxBoxSizer(wxHORIZONTAL);
        line->Add(path, 1, wxALIGN_CENTER_VERTICAL);
        for (wxButton* button : buttons) line->Add(button, 0, wxLEFT, 6);
        root->Add(line, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 6);
        root->Add(status, 0, wxLEFT | wxRIGHT | wxTOP, 8);
    };
    row("Object Library (SDK data root containing objects):", libraryPath,
        {libraryBrowse}, libraryStatus);
    row("Game-data root (textures and shaders.xr; used read-only):", gamePath,
        {gameBrowse, gameDetect, gameClear}, gameStatus);
    root->AddStretchSpacer();
    root->Add(dialog.CreateSeparatedButtonSizer(wxCLOSE), 0, wxEXPAND | wxALL, 10);
    dialog.SetSizer(root);
    libraryBrowse->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { OnLoadObjectLibrary(); refresh(); });
    gameBrowse->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { OnConfigureGameDataRoot(); refresh(); });
    gameDetect->Bind(wxEVT_BUTTON, [&](wxCommandEvent&)
    {
        if (!AutoDetectGameDataRoot(true))
            dialogService_.Warning("Game-data root", "No gamedata or gamedata_unpacked folder "
                "with a textures folder was found beside the Object Library.");
        refresh();
    });
    gameClear->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { ClearGameDataRoot(); refresh(); });
    dialog.Bind(wxEVT_BUTTON, [&dialog](wxCommandEvent&) { dialog.EndModal(wxID_CLOSE); },
        wxID_CLOSE);
    refresh();
    dialog.ShowModal();
}

void wxSDKEditorFrame::RestoreObjectLibraryConfiguration()
{
    EditorStartupPhaseScope configTiming(EditorStartupPhase::WxConfigRestore);
    wxConfig config("wxSDKEditor");
    wxString gameData;
    if (config.Read(GameDataRootKey, &gameData) && !gameData.empty())
        ConfigureGameDataRoot(std::filesystem::path(gameData.ToStdWstring()), false, false);
    wxString root;
    if (!config.Read(SdkDataRootKey, &root) || root.empty() ||
        !ConfigureObjectLibraryRoot(std::filesystem::path(root.ToStdWstring()),
            false, false))
        SetStatusText("Object Library root not configured");
}

void wxSDKEditorFrame::EnsureObjectLibraryForScene(
    const std::filesystem::path& scenePath)
{
    if (treePresenter_->ObjectLibrary().IsLoaded())
        return;
    const auto index = objectLibraryIndexer_.Snapshot();
    if (index.state == EditorObjectLibraryIndexState::ValidatingRoot ||
        index.state == EditorObjectLibraryIndexState::IndexingLibrary)
    {
        SetStatusText("Resolving Scene: waiting for Object Library index");
        return;
    }
    EditorStartupPhaseScope discoveryTiming(
        EditorStartupPhase::ObjectLibraryRootDiscovery);
    std::vector<std::filesystem::path> candidates;
    std::error_code error;
    std::filesystem::path cursor = scenePath.parent_path();
    for (int depth = 0; depth < 5 && !cursor.empty(); ++depth)
    {
        for (const char* name : {"_objects_", "objects"})
        {
            const auto candidate = cursor / name;
            if (std::filesystem::is_directory(candidate, error))
                candidates.push_back(cursor);
            error.clear();
        }
        if (cursor == cursor.parent_path()) break;
        cursor = cursor.parent_path();
    }
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end()),
        candidates.end());
    if (candidates.size() == 1)
    {
        const wxString question = "A nearby Object Library was found at:\n" +
            wxString(candidates.front().wstring()) +
            "\n\nUse this Object Library for future levels?";
        if (wxMessageBox(question, "Configure Object Library",
                wxYES_NO | wxICON_QUESTION, this) == wxYES)
            ConfigureObjectLibraryRoot(candidates.front(), true);
        return;
    }
    if (candidates.empty())
    {
        if (wxMessageBox("This level references Object Library assets, but no SDK data root is configured. Configure it now?",
                "Object Library required", wxYES_NO | wxICON_INFORMATION,
                this) == wxYES)
            OnLoadObjectLibrary();
    }
    else
        dialogService_.Warning("Object Library configuration",
            "More than one nearby Object Library candidate was found. Use Configure to choose the SDK data root.");
}

void wxSDKEditorFrame::OnClearObjectLibrary()
{
    objectLibraryIndexer_.Cancel();
    treePresenter_->ClearObjectLibrary();
    objectLibraryBrowser_->SetLibrary(nullptr);
}

void wxSDKEditorFrame::OnFirstIdle(wxIdleEvent& event)
{
    GetEditorStartupTimeline().RecordOnce(EditorStartupPhase::FirstEventLoopIdle,
        0.0);
    Unbind(wxEVT_IDLE, &wxSDKEditorFrame::OnFirstIdle, this);
    ReportNewStartupTimings();
    event.Skip();
}

void wxSDKEditorFrame::ReportNewStartupTimings()
{
    if (!output_) return;
    const auto timings = GetEditorStartupTimeline().Snapshot();
    while (reportedStartupTimings_ < timings.size())
    {
        const auto& timing = timings[reportedStartupTimings_++];
        output_->AppendText(wxString::Format("\nStartup phase: %s = %.2f ms",
            EditorStartupPhaseName(timing.phase), timing.milliseconds));
    }
}

void wxSDKEditorFrame::UpdateBackgroundStatus()
{
    const auto index = objectLibraryIndexer_.Snapshot();
    if (index.state == EditorObjectLibraryIndexState::ValidatingRoot)
        SetStatusText("Validating Root");
    else if (index.state == EditorObjectLibraryIndexState::IndexingLibrary)
        SetStatusText(wxString::Format("Indexing Library: %zu / %zu files",
            index.filesIndexed, index.totalEstimate));
    else if (geometryDecoded_ < geometryQueued_)
    {
        SetStatusText(wxString::Format(
            "Decoding Geometry: %zu / %zu; GPU resident: %zu",
            geometryDecoded_, geometryQueued_, gpuResident_));
        geometryReadyReported_ = false;
    }
    else if (!geometryReadyReported_ && geometryQueued_ != 0)
    {
        // Report completion once; the in-progress text would otherwise stay.
        SetStatusText(wxString::Format(
            "Geometry decoded: %zu / %zu; GPU resident: %zu",
            geometryDecoded_, geometryQueued_, gpuResident_));
        geometryReadyReported_ = true;
    }
    else if (texturesPending_ != 0)
    {
        SetStatusText(wxString::Format("Loading Textures: %zu / %zu (failed %zu)",
            texturesLoaded_, texturesRequested_, texturesFailed_));
        texturesReadyReported_ = false;
    }
    else if (!texturesReadyReported_)
    {
        SetStatusText(texturesUnavailable_ ?
            wxString("Textures unavailable: configure Tools > SDK Data Paths") :
            wxString::Format("Textures loaded: %zu / %zu (failed %zu)",
                texturesLoaded_, texturesRequested_, texturesFailed_));
        texturesReadyReported_ = true;
    }
}

void wxSDKEditorFrame::OnBackgroundTimer(wxTimerEvent&)
{
    if (closing_) return;
    EditorObjectLibrary library;
    EditorObjectLibraryLoadStatistics statistics;
    std::string reason;
    std::size_t generation = 0;
    if (objectLibraryIndexer_.TakeCompleted(library, statistics, reason,
            generation))
    {
        const auto snapshot = objectLibraryIndexer_.Snapshot();
        if (snapshot.state == EditorObjectLibraryIndexState::Ready &&
            treePresenter_->InstallObjectLibrary(std::move(library),
                statistics, &reason))
        {
            objectLibraryBrowser_->SetLibrary(&treePresenter_->ObjectLibrary());
            output_->AppendText(wxString::Format(
                "\nObject Library indexed: files=%zu entries=%zu supported=%zu partial=%zu malformed=%zu duplicates=%zu bytes_read=%llu generation=%zu\n",
                statistics.filesScanned, statistics.entriesLoaded,
                statistics.supported, statistics.partial, statistics.malformed,
                statistics.duplicateReferences,
                static_cast<unsigned long long>(statistics.bytesRead), generation));
            SetStatusText(wxString::Format("Ready: %zu Object Library entries",
                statistics.entriesLoaded));
        }
        else if (snapshot.state == EditorObjectLibraryIndexState::Failed)
        {
            SetStatusText("Failed: Object Library index");
            output_->AppendText("\nObject Library indexing failed: " +
                wxString::FromUTF8(reason) + "\n");
        }
    }
    if (treePresenter_)
    {
        const std::string compiled = treePresenter_->PollCompiledLevel();
        if (!compiled.empty())
        {
            output_->AppendText("\n" + wxString::FromUTF8(compiled) + "\n");
            SetStatusText(wxString::FromUTF8(compiled));
            ShowCompiledLevelParts();
        }
    }
    UpdateBackgroundStatus();
    ReportNewStartupTimings();
    RefreshMaterialInspector(false);
}

void wxSDKEditorFrame::ShowCompiledLevelParts()
{
    // The Scene Inspector's "Compiled Game Level" branch: one row per part.
    std::vector<wxSceneInspector::CompiledPart> rows;
    for (const EditorRenderObjectAsset* asset : treePresenter_->RenderAssets().CompiledLevelParts())
    {
        if (!asset->compiledPart) continue;
        wxSceneInspector::CompiledPart row;
        row.assetId = asset->assetId;
        row.label = asset->compiledPart->label;
        row.triangles = asset->compiledPart->triangles;
        row.properties = BuildEditorCompiledLevelPartProperties(*asset->compiledPart, asset->assetId,
            treePresenter_->CompiledLevelFile());
        rows.push_back(std::move(row));
    }
    sceneInspector_->SetCompiledParts(treePresenter_->CompiledLevelFile().string(), std::move(rows));
}

void wxSDKEditorFrame::RefreshMaterialInspector(bool force)
{
    if (!materialInspector_ || !treePresenter_ ||
        !auiManager_.GetPane(MaterialInspectorPane).IsShown())
        return;
    // The scene selection wins; otherwise the Object Library selection.
    std::string assetId = viewport_->SelectedAssetId();
    const char* origin = "scene selection";
    if (assetId.empty())
    {
        assetId = objectLibraryBrowser_->SelectedReferenceId();
        origin = "Object Library selection";
    }
    const auto& geometryCache = treePresenter_->GeometryCache();
    const EditorStaticAssetGeometry* geometry =
        assetId.empty() ? nullptr : geometryCache.Find(assetId);
    const auto& textures = viewport_->TextureStatistics();
    const std::string key = assetId + '|' + origin + '|' + (geometry ? "g" : "-") + '|' +
        std::to_string(textures.generation) + '|' + std::to_string(textures.records) + '|' +
        std::to_string(textures.ready + textures.resident) + '|' +
        std::to_string(textures.missing + textures.unsupported + textures.malformed +
            textures.invalid + textures.unavailable) + '|' +
        std::to_string(gameDataRoot_.Generation()) + '|' +
        std::to_string(treePresenter_->ObjectLibrary().Entries().size());
    if (!force && key == materialInspectorKey_) return;
    materialInspectorKey_ = key;
    if (assetId.empty())
    {
        materialInspector_->ShowPlaceholder(
            "Select an object in the scene or an Object Library entry.");
        return;
    }
    const auto entries = treePresenter_->ObjectLibrary().Find(assetId);
    EditorMaterialInspection inspection = InspectEditorMaterials(assetId,
        entries.empty() ? nullptr : entries.front(), geometry, &gameDataRoot_,
        &viewport_->TextureWorkingSet());
    if (const EditorRenderObjectAsset* asset = treePresenter_->RenderAssets().Find(assetId))
    {
        if (asset->source == EditorRenderAssetSource::CompiledLevel)
            inspection.sourceNote = "compiled game level: read-only, no source object in this SDK";
        else if (asset->source == EditorRenderAssetSource::GameModel)
            inspection.sourceNote = "game model from gamedata\\meshes, no .object";
    }
    materialInspector_->SetInspection(std::move(inspection), origin);
}

void wxSDKEditorFrame::OnObjectLibrarySummary(wxCommandEvent&)
{
    if (!treePresenter_->ObjectLibrary().IsLoaded()) {
        dialogService_.Info("Object Library Summary", "No Object Library is loaded."); return;
    }
    const auto s = treePresenter_->ObjectLibraryStatistics();
    const auto r = treePresenter_->RenderAssetStatistics();
    const std::string summary = "Entries: " + std::to_string(s.entries) +
        "\nSupported: " + std::to_string(s.supported) +
        "\nPartial: " + std::to_string(s.partial) +
        "\nMalformed: " + std::to_string(s.malformed) +
        "\nStatic: " + std::to_string(s.staticObjects) +
        "\nSkeletal: " + std::to_string(s.skeletalObjects) +
        "\nUnknown: " + std::to_string(s.unknownObjects) +
        "\nDuplicate references: " + std::to_string(s.duplicateReferences) +
        "\n\nRender assets: " + std::to_string(r.assets) +
        "\nBounds only: " + std::to_string(r.boundsOnly) +
        "\nMetadata ready: " + std::to_string(r.metadataReady) +
        "\nStatic decode candidates: " + std::to_string(r.decodeCandidates) +
        "\nStatic decoded: " + std::to_string(r.decoded) +
        "\nSkeletal deferred: " + std::to_string(r.skeletalDeferred) +
        "\nUnsupported: " + std::to_string(r.unsupported) +
        "\nMalformed: " + std::to_string(r.malformed) +
        "\nMeshes: " + std::to_string(r.meshes) +
        "\nVertices: " + std::to_string(r.vertices) +
        "\nTriangles: " + std::to_string(r.triangles);
    dialogService_.Info("Object Library Summary", summary.c_str());
}

void wxSDKEditorFrame::OnSaveDocument(wxCommandEvent&)
{
    SaveDocument();
}

void wxSDKEditorFrame::OnSaveDocumentAs(wxCommandEvent&)
{
    SaveDocumentAs();
}

bool wxSDKEditorFrame::ConfirmSaveChanges()
{
    if (treePresenter_ && treePresenter_->IsReadOnly())
        return true;
    if (!document_.IsModified())
        return true;

    wxMessageDialog dialog(this,
        "Save changes to '" + document_.GetDisplayName() + "'?",
        "Unsaved development document",
        wxYES_NO | wxCANCEL | wxYES_DEFAULT | wxICON_WARNING);
    const int result = dialog.ShowModal();
    if (result == wxID_CANCEL)
        return false;
    if (result == wxID_NO)
        return true;
    return result == wxID_YES && SaveDocument();
}

bool wxSDKEditorFrame::SaveDocument()
{
    if (treePresenter_ && treePresenter_->IsReadOnly())
    {
        treePresenter_->SaveSnapshot({});
        return false;
    }
    if (!document_.HasFilePath())
        return SaveDocumentAs();
    const bool saved = treePresenter_->SaveSnapshot(document_.GetFilePath());
    if (saved)
        SetToolMode(EditorToolMode::Select);
    return saved;
}

bool wxSDKEditorFrame::SaveDocumentAs()
{
    if (treePresenter_ && treePresenter_->IsReadOnly())
    {
        treePresenter_->SaveSnapshot({});
        return false;
    }
    wxFileDialog dialog(this, "Save development tree snapshot", wxEmptyString,
        document_.GetDisplayName() == "Untitled"
            ? "untitled.wx_tree_snapshot" : document_.GetDisplayName(),
        SnapshotWildcard, wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dialog.ShowModal() != wxID_OK)
        return false;
    const bool saved = treePresenter_->SaveSnapshot(
        std::filesystem::path(dialog.GetPath().ToStdWstring()));
    if (saved)
        SetToolMode(EditorToolMode::Select);
    return saved;
}

void wxSDKEditorFrame::UpdateDocumentTitle()
{
    const bool readOnly = treePresenter_ && treePresenter_->IsReadOnly();
    std::string title = "wxSDKEditor - " + (treePresenter_
        ? treePresenter_->GetActiveDisplayName() : document_.GetDisplayName());
    if (readOnly)
        title += " [Read-Only]";
    else if (document_.IsModified())
        title += " *";
    SetTitle(wxString::FromUTF8(title));
}

void wxSDKEditorFrame::OnUndo(wxCommandEvent&)
{
    treePresenter_->Undo();
}

void wxSDKEditorFrame::OnRedo(wxCommandEvent&)
{
    treePresenter_->Redo();
}

void wxSDKEditorFrame::OnUpdateUndo(wxUpdateUIEvent& event)
{
    event.Enable(treePresenter_ && treePresenter_->CanUndo());
}

void wxSDKEditorFrame::OnUpdateRedo(wxUpdateUIEvent& event)
{
    event.Enable(treePresenter_ && treePresenter_->CanRedo());
}

void wxSDKEditorFrame::OnUpdateEditableAction(wxUpdateUIEvent& event)
{
    event.Enable(!treePresenter_ || !treePresenter_->IsReadOnly());
}

void wxSDKEditorFrame::OnToggleSceneTree(wxCommandEvent&)
{
    TogglePane(SceneTreePane);
}

void wxSDKEditorFrame::OnToggleProperties(wxCommandEvent&)
{
    TogglePane(PropertiesPane);
}

void wxSDKEditorFrame::OnToggleOutput(wxCommandEvent&)
{
    TogglePane(OutputPane);
}

void wxSDKEditorFrame::OnToggleAssetBrowser(wxCommandEvent&)
{
    TogglePane(AssetBrowserPane);
}

void wxSDKEditorFrame::OnToggleObjectLibrary(wxCommandEvent&)
{
    TogglePane(ObjectLibraryPane);
}

void wxSDKEditorFrame::OnToggleSceneInspector(wxCommandEvent&)
{
    TogglePane(SceneInspectorPane);
}

void wxSDKEditorFrame::OnResetLayout(wxCommandEvent&)
{
    ResetLayout();
}

void wxSDKEditorFrame::OnUpdateSceneTree(wxUpdateUIEvent& event)
{
    UpdatePaneMenu(event, SceneTreePane);
}

void wxSDKEditorFrame::OnUpdateProperties(wxUpdateUIEvent& event)
{
    UpdatePaneMenu(event, PropertiesPane);
}

void wxSDKEditorFrame::OnUpdateOutput(wxUpdateUIEvent& event)
{
    UpdatePaneMenu(event, OutputPane);
}

void wxSDKEditorFrame::OnUpdateAssetBrowser(wxUpdateUIEvent& event)
{
    UpdatePaneMenu(event, AssetBrowserPane);
}

void wxSDKEditorFrame::OnUpdateObjectLibrary(wxUpdateUIEvent& event)
{
    UpdatePaneMenu(event, ObjectLibraryPane);
}

void wxSDKEditorFrame::OnUpdateSceneInspector(wxUpdateUIEvent& event)
{
    UpdatePaneMenu(event, SceneInspectorPane);
}

void wxSDKEditorFrame::OnLoadMetadata()
{
    wxDirDialog rootDialog(this, "Choose metadata root", wxEmptyString,
        wxDD_DIR_MUST_EXIST);
    if (rootDialog.ShowModal() != wxID_OK)
        return;
    wxFileDialog entryDialog(this, "Choose entry LTX file",
        rootDialog.GetPath(), "system.ltx",
        "X-Ray metadata (*.ltx)|*.ltx|All files (*.*)|*.*",
        wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (entryDialog.ShowModal() != wxID_OK)
        return;

    EditorImportedMetadata loaded;
    std::string reason;
    EditorMetadataLoader loader;
    if (!loader.LoadMetadataRoot(
        std::filesystem::path(rootDialog.GetPath().ToStdWstring()),
        std::filesystem::path(entryDialog.GetPath().ToStdWstring()),
        loaded, &reason))
    {
        dialogService_.Error("Metadata import failed", reason.c_str());
        SetStatusText("Metadata import failed: " + reason);
        return;
    }

    EditorMetadataCatalogResult catalog = BuildEditorMetadataCatalog(loaded);
    const std::size_t catalogDiagnostics = catalog.diagnostics.size();
    std::vector<EditorMetadataDiagnostic> diagnostics = loaded.diagnostics;
    diagnostics.insert(diagnostics.end(), catalog.diagnostics.begin(),
        catalog.diagnostics.end());
    importedMetadata_ = loaded;
    treePresenter_->SetImportedAssetCatalog(catalog.catalog);
    assetBrowser_->SetImportedMetadata(importedMetadata_, std::move(catalog));
    const std::string summary = "Metadata loaded read-only: files=" +
        std::to_string(loaded.files.size()) + ", sections=" +
        std::to_string(loaded.sections.size()) + ", includes=" +
        std::to_string(loaded.includesFollowed) + ", warnings=" +
        std::to_string(loaded.diagnostics.size() + catalogDiagnostics) + ".";
    output_->AppendText("\n" + wxString::FromUTF8(summary) + "\n");
    constexpr std::size_t DiagnosticPreviewLimit = 20;
    for (std::size_t index = 0;
        index < diagnostics.size() && index < DiagnosticPreviewLimit; ++index)
    {
        const EditorMetadataDiagnostic& diagnostic = diagnostics[index];
        output_->AppendText(wxString::FromUTF8(
            diagnostic.sourceFile + ":" +
            std::to_string(diagnostic.sourceLine) + ": " +
            diagnostic.message + "\n"));
    }
    if (diagnostics.size() > DiagnosticPreviewLimit)
        output_->AppendText(wxString::Format(
            "... %zu additional metadata diagnostics omitted.\n",
            diagnostics.size() - DiagnosticPreviewLimit));
    SetStatusText(summary);
}

void wxSDKEditorFrame::OnClearImportedMetadata()
{
    importedMetadata_ = {};
    treePresenter_->ClearImportedAssetCatalog();
    assetBrowser_->ClearImportedMetadata();
    SetStatusText("Imported metadata cleared; synthetic assets retained.");
}

void wxSDKEditorFrame::OnToggleViewportGrid(wxCommandEvent&)
{
    viewport_->ToggleGrid();
}

void wxSDKEditorFrame::OnResetViewportCamera(wxCommandEvent&)
{
    viewport_->ResetCamera();
    SetStatusText("Placeholder viewport camera reset.");
}

void wxSDKEditorFrame::OnFocusViewport(wxCommandEvent&)
{
    viewport_->FocusViewport();
}

void wxSDKEditorFrame::OnUpdateViewportGrid(wxUpdateUIEvent& event)
{
    event.Check(viewport_ && viewport_->IsGridVisible());
}

void wxSDKEditorFrame::OnRebuildPreview(wxCommandEvent&)
{
    treePresenter_->RefreshPreview();
    SetStatusText("Preview scene rebuilt from the development model.");
}

void wxSDKEditorFrame::OnTogglePreviewLabels(wxCommandEvent&)
{
    viewport_->TogglePreviewLabels();
}

void wxSDKEditorFrame::OnToggleObjectBounds(wxCommandEvent&)
{ viewport_->ToggleObjectBounds(); }
void wxSDKEditorFrame::OnToggleRenderAssetDiagnostics(wxCommandEvent&)
{ viewport_->ToggleRenderAssetDiagnostics(); }
void wxSDKEditorFrame::OnToggleRealMeshWireframe(wxCommandEvent&)
{ viewport_->ToggleRealMeshWireframe(); }
void wxSDKEditorFrame::OnToggleBackfaceCulling(wxCommandEvent&)
{ viewport_->ToggleBackfaceCulling(); }
void wxSDKEditorFrame::OnSelectDirect3D11(wxCommandEvent&)
{ viewport_->SetBackend(EditorViewportBackend::Direct3D11); }
void wxSDKEditorFrame::OnSelectSoftwareDiagnostic(wxCommandEvent&)
{ viewport_->SetBackend(EditorViewportBackend::SoftwareDiagnostic); }
void wxSDKEditorFrame::OnToggleFilledMeshes(wxCommandEvent&)
{ viewport_->ToggleFilledMeshes(); }
void wxSDKEditorFrame::OnToggleWireframeOverlay(wxCommandEvent&)
{ viewport_->ToggleWireframeOverlay(); }
void wxSDKEditorFrame::OnToggleIsolateSelected(wxCommandEvent&)
{ viewport_->ToggleIsolateSelected(); }

void wxSDKEditorFrame::OnFrameSelected(wxCommandEvent&)
{
    if (viewport_->FrameSelected())
        SetStatusText("Placeholder camera framed the selected preview object.");
    else
        SetStatusText("Selected tree item has no renderable preview object.");
}

void wxSDKEditorFrame::OnUpdatePreviewLabels(wxUpdateUIEvent& event)
{
    event.Check(viewport_ && viewport_->ArePreviewLabelsVisible());
}

void wxSDKEditorFrame::OnUpdateObjectBounds(wxUpdateUIEvent& event)
{ event.Check(viewport_ && viewport_->AreObjectBoundsVisible()); }
void wxSDKEditorFrame::OnUpdateRenderAssetDiagnostics(wxUpdateUIEvent& event)
{ event.Check(viewport_ && viewport_->AreRenderAssetDiagnosticsVisible()); }
void wxSDKEditorFrame::OnUpdateRealMeshWireframe(wxUpdateUIEvent& event)
{ event.Check(viewport_ && viewport_->IsRealMeshWireframeVisible()); }
void wxSDKEditorFrame::OnUpdateBackfaceCulling(wxUpdateUIEvent& event)
{ event.Check(viewport_ && viewport_->IsBackfaceCullingEnabled()); }
void wxSDKEditorFrame::OnUpdateRendererBackend(wxUpdateUIEvent& event)
{
    if (!viewport_) return;
    event.Check((event.GetId() == IdBackendDirect3D11) ==
        (viewport_->Backend() == EditorViewportBackend::Direct3D11));
}
void wxSDKEditorFrame::OnUpdateD3DViewOption(wxUpdateUIEvent& event)
{
    if (!viewport_) return;
    event.Enable(viewport_->Backend() == EditorViewportBackend::Direct3D11);
    if (event.GetId() == IdToggleFilledMeshes)
        event.Check(viewport_->AreFilledMeshesVisible());
    else if (event.GetId() == IdToggleWireframeOverlay)
        event.Check(viewport_->IsWireframeOverlayVisible());
    else event.Check(viewport_->IsolateSelected());
}

void wxSDKEditorFrame::OnToggleMoveSnap(wxCommandEvent&)
{
    viewport_->ToggleMoveSnap();
    SetStatusText(viewport_->IsMoveSnapEnabled()
        ? "Move gizmo grid snapping enabled (1.0 unit)."
        : "Move gizmo grid snapping disabled.");
}

void wxSDKEditorFrame::OnUpdateMoveSnap(wxUpdateUIEvent& event)
{
    event.Enable(!treePresenter_ || !treePresenter_->IsReadOnly());
    event.Check(viewport_ && viewport_->IsMoveSnapEnabled());
}

void wxSDKEditorFrame::OnSelectTool(wxCommandEvent&)
{
    SetToolMode(EditorToolMode::Select);
}

void wxSDKEditorFrame::OnMoveTool(wxCommandEvent&)
{
    SetToolMode(EditorToolMode::Move);
}

void wxSDKEditorFrame::OnPlaceObjectTool(wxCommandEvent&)
{
    SetToolMode(EditorToolMode::PlaceObject);
}

void wxSDKEditorFrame::OnPlaceLightTool(wxCommandEvent&)
{
    SetToolMode(EditorToolMode::PlaceLight);
}

void wxSDKEditorFrame::OnUpdateToolMode(wxUpdateUIEvent& event)
{
    if (!treePresenter_)
        return;
    EditorToolMode expected = EditorToolMode::Select;
    if (event.GetId() == IdToolMove)
        expected = EditorToolMode::Move;
    else if (event.GetId() == IdToolPlaceObject)
        expected = EditorToolMode::PlaceObject;
    else if (event.GetId() == IdToolPlaceLight)
        expected = EditorToolMode::PlaceLight;
    event.Enable(expected == EditorToolMode::Select ||
        !treePresenter_->IsReadOnly());
    event.Check(treePresenter_->GetToolMode() == expected);
}

void wxSDKEditorFrame::OnAbout(wxCommandEvent&)
{
    dialogService_.Info("About wxSDKEditor",
        "Experimental wxSDKEditor for gradual X-Ray SDK UI restoration.\n\n"
        "This is the future replacement path for VCL/ElPack GUI dependencies.\n"
        "No real level editing or game-data loading is implemented yet.");
}

void wxSDKEditorFrame::OnAddDemoGroup(wxCommandEvent&)
{
    treePresenter_->AddDemoNode("new_group", "demo group");
}

void wxSDKEditorFrame::OnAddDemoObject(wxCommandEvent&)
{
    treePresenter_->AddDemoNode("new_object", "demo scene object");
}

void wxSDKEditorFrame::OnAdapterStatus(wxCommandEvent&)
{
    dialogService_.Info("Adapter Status",
        "IEditorTree is the first active SDK UI adapter boundary.\n\n"
        "The current scene tree and properties are demo placeholders only.");
}

void wxSDKEditorFrame::OnDeleteSelected(wxCommandEvent&)
{
    treePresenter_->DeleteSelected();
}

void wxSDKEditorFrame::OnMoveSelected(wxCommandEvent&)
{
    const std::vector<std::string> destinations =
        treePresenter_->GetMoveDestinations();
    if (destinations.empty())
    {
        dialogService_.Warning("Move rejected",
            "No valid destination folders are available for the selection.");
        return;
    }

    wxArrayString choices;
    for (const std::string& path : destinations)
        choices.Add(wxString::FromUTF8(path.c_str()));

    wxSingleChoiceDialog dialog(this, "Choose the new parent folder",
        "Move Selected To", choices);
    if (dialog.ShowModal() != wxID_OK)
        return;
    treePresenter_->MoveSelectedTo(
        destinations[static_cast<std::size_t>(dialog.GetSelection())]);
}

void wxSDKEditorFrame::OnImportPathList(wxCommandEvent&)
{
    if (!ConfirmSaveChanges())
        return;
    wxFileDialog dialog(this, "Import demo path list", wxEmptyString,
        wxEmptyString, PathListWildcard, wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK)
        return;

    const std::filesystem::path path(dialog.GetPath().ToStdWstring());
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        dialogService_.Error("Path-list import failed", "Could not open the selected file.");
        SetStatusText("Path-list import failed: could not open file.");
        return;
    }

    const std::string text{
        std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    if (treePresenter_->ImportPathList(text, dialog.GetPath().ToStdString()))
        SetToolMode(EditorToolMode::Select);
}

void wxSDKEditorFrame::OnInspectHistoricalScene(wxCommandEvent&)
{
    wxFileDialog dialog(this, "Inspect historical X-Ray scene", wxEmptyString,
        wxEmptyString,
        "Historical X-Ray scenes (*.level)|*.level|All files (*.*)|*.*",
        wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dialog.ShowModal() != wxID_OK)
        return;

    EditorSceneManifest manifest;
    std::string reason;
    EditorHistoricalSceneProbe probe;
    if (!probe.ProbeSceneFile(
        std::filesystem::path(dialog.GetPath().ToStdWstring()),
        manifest, &reason))
    {
        dialogService_.Error("Historical scene inspection failed",
            reason.c_str());
        SetStatusText("Historical scene inspection failed: " + reason);
        return;
    }

    inspectedScene_ = std::move(manifest);
    sceneInspector_->SetManifest(inspectedScene_);
    wxAuiPaneInfo& pane = auiManager_.GetPane(SceneInspectorPane);
    if (pane.IsOk())
        pane.Show(true);
    auiManager_.Update();

    const std::string summary = "Historical scene inspected read-only: chunks=" +
        std::to_string(inspectedScene_.chunks.size()) + ", objects=" +
        std::to_string(inspectedScene_.objects.size()) + ", warnings=" +
        std::to_string(inspectedScene_.diagnostics.size()) + ".";
    output_->AppendText("\n" + wxString::FromUTF8(summary) + "\n");
    SetStatusText(summary);
}

void wxSDKEditorFrame::OnFindItem(wxCommandEvent&)
{
    wxTextEntryDialog dialog(this, "Search node labels", "Find Item");
    if (dialog.ShowModal() != wxID_OK)
        return;
    treePresenter_->FindFirst(dialog.GetValue().ToStdString());
}

void wxSDKEditorFrame::OnClearSelection(wxCommandEvent&)
{
    treePresenter_->ClearSelection();
}

void wxSDKEditorFrame::OnShowSelection(wxCommandEvent&)
{
    treePresenter_->ReportSelection();
}

void wxSDKEditorFrame::OnTreeEndLabelEdit(wxTreeEvent& event)
{
    if (treePresenter_->IsReadOnly())
    {
        event.Veto();
        SetStatusText("Rename rejected: Historical scene is read-only.");
        return;
    }
    if (event.IsEditCancelled())
    {
        event.Skip();
        return;
    }

    auto* node = reinterpret_cast<EditorTreeNode*>(
        editorTree_->GetItemUserData(event.GetItem()));
    if (!node)
    {
        event.Veto();
        return;
    }

    std::string reason;
    if (!treePresenter_->RenameNode(*node, event.GetLabel().ToStdString(), &reason))
    {
        event.Veto();
        CallAfter([this, reason]() {
            dialogService_.Warning("Rename rejected", reason.c_str());
            treePresenter_->RefreshSelection();
        });
        return;
    }

    event.Skip();
}

void wxSDKEditorFrame::OnTreeKeyDown(wxKeyEvent& event)
{
    if (event.GetKeyCode() == WXK_F2)
    {
        if (treePresenter_->IsReadOnly())
        {
            SetStatusText("Rename rejected: Historical scene is read-only.");
            return;
        }
        editorTree_->BeginEditSelectedLabel();
        return;
    }
    event.Skip();
}

void wxSDKEditorFrame::OnTreeSelectionChanged(wxTreeEvent& event)
{
    treePresenter_->RefreshSelection();
    event.Skip();
}

#ifndef XR_WX_SDK_EDITOR_EDITOR_TREE_PRESENTER_H
#define XR_WX_SDK_EDITOR_EDITOR_TREE_PRESENTER_H

#include "editor_app/EditorDocument.h"
#include "editor_app/EditorDocumentMode.h"
#include "editor_app/EditorToolController.h"
#include "editor_assets/EditorAssetCatalog.h"
#include "editor_assets/EditorAssetSelectionModel.h"
#include "editor_assets/EditorObjectLibraryLoader.h"
#include "editor_assets/EditorObjectLibraryResolver.h"
#include "editor_render/EditorCompiledLevelBuilder.h"
#include "editor_render/EditorRenderAssetRegistry.h"
#include "editor_render/EditorRenderGeometryCache.h"
#include "editor_scene/EditorHistoricalConversionPolicy.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

class IDialogService;
class IEditorTree;
class IPropertyPanel;
class EditorHistoricalSceneDocument;
struct EditorSceneManifest;
struct EditorHistoricalConversionReport;
class EditorPreviewScene;
class EditorRenderScene;

class EditorTreePresenter
{
public:
    using MessageCallback = std::function<void(const std::string&)>;
    using PreviewCallback = std::function<void(const EditorPreviewScene&)>;
    using RenderSceneCallback = std::function<void(const EditorRenderScene&)>;

    EditorTreePresenter(EditorDocument& document, IEditorTree& tree,
        IPropertyPanel& properties,
        IDialogService& dialogs, MessageCallback status,
        MessageCallback output, MessageCallback documentChanged = {},
        PreviewCallback previewChanged = {},
        RenderSceneCallback renderSceneChanged = {});

    void InitializeDemo();
    void AttachHistoricalDocument(EditorHistoricalSceneDocument& document);
    bool OpenHistoricalScene(EditorSceneManifest manifest,
        std::string* reason = nullptr);
    bool CanConvertHistoricalScene() const
    { return IsReadOnly() && historicalDocument_ != nullptr; }
    bool PreviewHistoricalConversion(
        const EditorHistoricalConversionOptions& options,
        EditorHistoricalConversionReport& report,
        std::string* reason = nullptr) const;
    bool ConvertHistoricalSceneToEditableCopy(
        const EditorHistoricalConversionOptions& options,
        EditorHistoricalConversionReport& report,
        std::string* reason = nullptr);
    bool HasHistoricalConversionSummary() const;
    bool GetHistoricalConversionSummary(std::string& summary,
        std::string* reason = nullptr) const;
    EditorDocumentMode GetDocumentMode() const { return mode_; }
    bool IsReadOnly() const
    { return mode_ == EditorDocumentMode::HistoricalSceneReadOnly; }
    std::string GetActiveDisplayName() const;
    void NewDocument();
    void RefreshSelection();
    void AddDemoNode(const char* baseName, const char* category);
    void DeleteSelected();
    std::vector<std::string> GetMoveDestinations() const;
    bool MoveSelectedTo(const std::string& newParentPath);
    bool ApplySelectedProperty(const std::string& key, std::string value);
    bool RenameNode(EditorTreeNode& node, std::string newName,
        std::string* reason = nullptr);
    bool LoadSnapshot(const std::filesystem::path& path);
    bool SaveSnapshot(const std::filesystem::path& path);
    bool ImportPathList(std::string_view text, const std::string& sourceName);
    std::size_t FindFirst(std::string text);
    void ClearSelection();
    void ReportSelection();
    void RefreshPreview() const;
    bool SelectLogicalPath(const std::string& logicalPath);
    // Selects the compiled-level reference geometry (no tree node) and shows
    // what it is; `meshIndex` names the clicked surface when known.
    bool SelectCompiledLevel(const std::string& assetId,
        std::size_t meshIndex = static_cast<std::size_t>(-1));
    bool SetLogicalTransform(const std::string& path,
        const EditorTransform& transform);
    bool SetToolMode(EditorToolMode mode);
    EditorToolMode GetToolMode() const { return tools_.GetMode(); }
    bool CancelActiveTool();
    bool PlaceAt(const EditorTransform& transform);
    bool SelectAsset(const std::string& assetId);
    void SetImportedAssetCatalog(EditorAssetCatalog catalog);
    void ClearImportedAssetCatalog();
    bool LoadObjectLibrary(const std::filesystem::path& root,
        EditorObjectLibraryLoadStatistics& statistics,
        std::string* reason = nullptr);
    bool InstallObjectLibrary(EditorObjectLibrary library,
        const EditorObjectLibraryLoadStatistics& statistics,
        std::string* reason = nullptr);
    void ClearObjectLibrary();
    const EditorObjectLibrary& ObjectLibrary() const { return objectLibrary_; }
    EditorObjectLibraryStatistics ObjectLibraryStatistics() const
    { return BuildEditorObjectLibraryStatistics(objectLibrary_); }
    EditorRenderAssetStatistics RenderAssetStatistics() const
    { return renderAssets_.Statistics(); }
    EditorRenderAssetRegistry& RenderAssets() { return renderAssets_; }
    // The game-data root whose meshes folder holds spawn point models; empty
    // clears them.  Re-registers the open scene's models.
    void SetGameDataRoot(const std::filesystem::path& gameDataRoot);
    std::size_t GameModelCount() const { return gameModels_; }
    // Installs a finished compiled-level build (View > Show Compiled Game
    // Level) and returns an Output line for it; empty while none finished.
    std::string PollCompiledLevel();
    bool CompiledLevelBusy() const { return compiledLevelBuilder_.Busy(); }
    const std::filesystem::path& CompiledLevelFile() const { return compiledLevelFile_; }
    const std::string& SelectedCompiledLevel() const { return selectedCompiledLevel_; }
    EditorRenderGeometryCache& GeometryCache() { return geometryCache_; }
    const EditorAssetCatalog& AssetCatalog() const { return assetCatalog_; }
    const EditorAssetDescriptor* SelectedAsset() const;
    std::string ResolvePlacementParentPath() const;
    bool Undo();
    bool Redo();
    bool CanUndo() const { return !IsReadOnly() && history_.CanUndo(); }
    bool CanRedo() const { return !IsReadOnly() && history_.CanRedo(); }

private:
    EditorTreeNode* SelectedNode() const;
    void Rebuild(EditorTreeNode* selectedNode = nullptr, bool selectFirst = false);
    void RebuildByPath(const std::string& selectedPath, bool selectFirst = false);
    void PopulateNode(const EditorTreeNode& node,
        std::uintptr_t parentItem);
    void SetStatus(const std::string& message) const;
    void NotifyDocumentChanged() const;
    const EditorAssetDescriptor* FindAsset(const std::string& assetId) const;
    EditorTreeModel& ActiveModel();
    const EditorTreeModel& ActiveModel() const;
    EditorSelectionModel& ActiveSelection();
    const EditorSelectionModel& ActiveSelection() const;
    bool RejectReadOnly(const char* operation) const;
    void UseEditableDocument();

    IEditorTree& tree_;
    IPropertyPanel& properties_;
    IDialogService& dialogs_;
    MessageCallback status_;
    MessageCallback output_;
    MessageCallback documentChanged_;
    PreviewCallback previewChanged_;
    RenderSceneCallback renderSceneChanged_;
    EditorDocument& document_;
    EditorTreeModel& model_;
    EditorSelectionModel& selection_;
    EditorCommandHistory& history_;
    EditorHistoricalSceneDocument* historicalDocument_ = nullptr;
    EditorDocumentMode mode_ = EditorDocumentMode::EditableSnapshot;
    EditorToolController tools_;
    EditorAssetCatalog assetCatalog_ = EditorAssetCatalog::CreateBuiltIn();
    EditorAssetCatalog importedAssetCatalog_;
    EditorAssetSelectionModel assetSelection_;
    EditorObjectLibrary objectLibrary_;
    EditorRenderAssetRegistry renderAssets_;
    std::filesystem::path gameMeshesRoot_;
    std::size_t gameModels_ = 0;
    // Registers the open historical scene's spawn point models.
    void RefreshGameModels();
    // Starts building the open historical scene's compiled-level geometry.
    void RefreshCompiledLevel();
    std::filesystem::path gameDataRoot_;
    std::filesystem::path compiledLevelFile_;
    EditorCompiledLevelBuilder compiledLevelBuilder_;
    std::string selectedCompiledLevel_;  // asset ID while it is selected
    EditorRenderGeometryCache geometryCache_;
};

#endif

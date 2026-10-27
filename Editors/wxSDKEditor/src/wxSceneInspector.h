#ifndef XR_WX_SDK_EDITOR_WX_SCENE_INSPECTOR_H
#define XR_WX_SDK_EDITOR_WX_SCENE_INSPECTOR_H

#include "editor_model/EditorPropertySet.h"
#include "editor_scene/EditorSceneManifest.h"

#include <map>
#include <string>
#include <vector>
#include <wx/panel.h>
#include <wx/treebase.h>

class wxStaticText;
class wxTextCtrl;
class wxTreeCtrl;
class wxTreeEvent;

class wxSceneInspector final : public wxPanel
{
public:
    explicit wxSceneInspector(wxWindow* parent);

    void SetManifest(const EditorSceneManifest& manifest);
    void ClearManifest();
    bool HasManifest() const { return hasManifest_; }

    // A read-only part of the compiled game level, listed under "Compiled
    // Game Level" beside an inspected scene.
    struct CompiledPart
    {
        std::string assetId;
        std::string label;
        std::size_t triangles = 0;
        EditorPropertySet properties;
    };
    void SetCompiledParts(std::string levelFile, std::vector<CompiledPart> parts);
    // Selects a part's row (a viewport click on the part).
    void SelectCompiledPart(const std::string& assetId);

private:
    void Rebuild();
    void OnSelectionChanged(wxTreeEvent& event);

    wxStaticText* summary_ = nullptr;
    wxTreeCtrl* tree_ = nullptr;
    wxTextCtrl* details_ = nullptr;
    EditorSceneManifest manifest_;
    bool hasManifest_ = false;
    std::string compiledFile_;
    std::vector<CompiledPart> compiledParts_;
    std::map<std::string, wxTreeItemId> compiledItems_;
};

#endif

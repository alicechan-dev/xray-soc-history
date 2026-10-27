#ifndef XR_WX_SDK_EDITOR_WX_MATERIAL_INSPECTOR_H
#define XR_WX_SDK_EDITOR_WX_MATERIAL_INSPECTOR_H

#include "editor_render/EditorMaterialInspection.h"

#include <string>
#include <wx/panel.h>

class wxCommandEvent;
class wxListBox;
class wxListCtrl;
class wxTextCtrl;

// Read-only Material Inspector pane: the material slots of the selected
// scene object, or of the selected Object Library entry.  Selecting a slot
// shows its properties; nothing here edits the document or its history.
class wxMaterialInspector final : public wxPanel
{
public:
    explicit wxMaterialInspector(wxWindow* parent);
    // `origin` says where the asset came from ("scene selection", ...).  The
    // selected slot is kept while the asset stays the same.
    void SetInspection(EditorMaterialInspection inspection, const std::string& origin);
    void ShowPlaceholder(const wxString& text);
    // Selects the surface slot `index` of the shown asset (a clicked surface).
    void SelectSlot(std::size_t index);
    const std::string& AssetId() const { return inspection_.assetId; }

private:
    void ShowSlot();
    void OnSlot(wxCommandEvent&);

    EditorMaterialInspection inspection_;
    wxTextCtrl* header_ = nullptr;
    wxListBox* slots_ = nullptr;
    wxListCtrl* properties_ = nullptr;
};

#endif

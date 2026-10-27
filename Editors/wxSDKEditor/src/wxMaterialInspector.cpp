#include "wxMaterialInspector.h"

#include <sstream>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>

wxMaterialInspector::wxMaterialInspector(wxWindow* parent) : wxPanel(parent)
{
    auto* root = new wxBoxSizer(wxVERTICAL);
    header_ = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition,
        wxSize(-1, 110), wxTE_MULTILINE | wxTE_READONLY);
    root->Add(header_, 0, wxEXPAND | wxALL, 6);
    slots_ = new wxListBox(this, wxID_ANY);
    root->Add(slots_, 1, wxEXPAND | wxLEFT | wxRIGHT, 6);
    properties_ = new wxListCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
        wxLC_REPORT | wxLC_SINGLE_SEL);
    properties_->AppendColumn("Property", wxLIST_FORMAT_LEFT, 130);
    properties_->AppendColumn("Value", wxLIST_FORMAT_LEFT, 420);
    root->Add(properties_, 2, wxEXPAND | wxALL, 6);
    SetSizer(root);
    slots_->Bind(wxEVT_LISTBOX, &wxMaterialInspector::OnSlot, this);
    ShowPlaceholder("Select an object in the scene or an Object Library entry.");
}

void wxMaterialInspector::ShowPlaceholder(const wxString& text)
{
    inspection_ = {};
    header_->ChangeValue(text + "\nRead-only: historical material editing is not enabled.");
    slots_->Clear();
    properties_->DeleteAllItems();
}

void wxMaterialInspector::SetInspection(EditorMaterialInspection inspection,
    const std::string& origin)
{
    const bool sameAsset = inspection.assetId == inspection_.assetId;
    const int previous = sameAsset ? slots_->GetSelection() : wxNOT_FOUND;
    inspection_ = std::move(inspection);
    const EditorMaterialInspection& i = inspection_;
    std::ostringstream out;
    out << "Asset: " << i.assetId << " (" << origin << ")"
        << "\nSource: " << (i.sourceFile.empty() ? "(unknown)" : i.sourceFile)
        << (i.libraryEntry ? std::string() : "  [" + (i.sourceNote.empty() ?
            std::string("not in the Object Library") : i.sourceNote) + "]")
        << "\nMeshes: " << i.meshes << "  Surfaces: " << i.slots.size();
    if (i.geometryStatus == "decoded")
        out << "  Triangles: " << i.triangles << "  Unassigned faces: " << i.unassignedFaces;
    out << "\nGeometry: " << i.geometryStatus;
    if (!i.uvStatus.empty()) out << "\nUVs: " << i.uvStatus;
    out << "\nGame data: " << i.gameData;
    if (i.homOccluder)
        out << "\nHOM occluder (eoHOM): drawn with editor\\wire as the build-1935 editor did;"
               " exported only to level.hom, never drawn by the game.";
    for (const std::string& warning : i.warnings) out << "\nWarning: " << warning;
    out << "\nRead-only: historical material editing is not enabled.";
    header_->ChangeValue(wxString::FromUTF8(out.str()));

    slots_->Freeze();
    slots_->Clear();
    for (const EditorMaterialSlotInspection& slot : i.slots)
    {
        std::ostringstream line;
        line << (slot.warnings.empty() ? "" : "! ") << "[" << slot.index << "] "
             << slot.surface.name << " - " << slot.surface.shader;
        if (!slot.material.blenderClass.empty()) line << " (" << slot.material.blenderClass << ")";
        line << " - " << slot.textureStatus;
        slots_->Append(wxString::FromUTF8(line.str()));
    }
    if (!i.slots.empty())
        slots_->SetSelection(previous != wxNOT_FOUND &&
            static_cast<std::size_t>(previous) < i.slots.size() ? previous : 0);
    slots_->Thaw();
    ShowSlot();
}

void wxMaterialInspector::SelectSlot(std::size_t index)
{
    if (index >= inspection_.slots.size() || slots_->GetSelection() == static_cast<int>(index)) return;
    slots_->SetSelection(static_cast<int>(index));
    ShowSlot();
}

void wxMaterialInspector::ShowSlot()
{
    properties_->Freeze();
    properties_->DeleteAllItems();
    const int selection = slots_->GetSelection();
    if (selection != wxNOT_FOUND && static_cast<std::size_t>(selection) < inspection_.slots.size())
    {
        long row = 0;
        for (const auto& [key, value] : DescribeEditorMaterialSlot(inspection_.slots[selection]))
        {
            properties_->InsertItem(row, wxString::FromUTF8(key));
            properties_->SetItem(row, 1, wxString::FromUTF8(value));
            ++row;
        }
    }
    properties_->Thaw();
}

void wxMaterialInspector::OnSlot(wxCommandEvent&) { ShowSlot(); }

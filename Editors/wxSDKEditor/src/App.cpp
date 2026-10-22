#include "MainFrame.h"
#include "editor_app/EditorStartupTimeline.h"

#include <chrono>
#include <wx/app.h>

class wxSDKEditorApp final : public wxApp
{
public:
    bool OnInit() override
    {
        const auto appStarted = std::chrono::steady_clock::now();
        const auto frameStarted = std::chrono::steady_clock::now();
        auto* frame = new wxSDKEditorFrame();
        GetEditorStartupTimeline().RecordOnce(
            EditorStartupPhase::MainFrameConstruction,
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - frameStarted).count());
        frame->Show(true);
        GetEditorStartupTimeline().RecordOnce(
            EditorStartupPhase::WxApplicationInitialization,
            std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - appStarted).count());
        return true;
    }
};

wxIMPLEMENT_APP(wxSDKEditorApp);

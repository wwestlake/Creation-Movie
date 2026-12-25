#pragma once
#include <JuceHeader.h>
#include "MoviePlayback.h"
#include "MovieVisualCapture.h"
#include "MovieRecording.h"
#include "MovieVoice.h"
#include <creation/assets/ProjectSession.h>
#include <creation/agent/AgentApi.h>
#include <creation/agent/EngineerChat.h>
#include <creation/agent/SuiteAssistantConversation.h>
#include <creation/agent/CardsPanel.h>
#include <creation/ui/CreationSuiteHeaderBar.h>
#include <creation/ui/SuiteDesktopAuthSession.h>
#include <CreationDock/DockManager.h>

class MainComponent final : public juce::Component,private juce::Timer,private juce::MenuBarModel
{
public:
    MainComponent();~MainComponent() override;
    void paint(juce::Graphics&)override;void resized()override;
    bool keyPressed(const juce::KeyPress&)override;
    void requestQuit();
private:
    void showPhonePairing();
    void disconnectPhone();
    void showCaptureInputs(juce::Component*);
    void monitorCaptureInput(const juce::String&);
    juce::var captureViewerStatus() const;
    using Result=creation::agent::ToolResult;
    class VoicePanel;
    Result executeVoice(const juce::String&,const juce::var&);
    void registerVoiceCommands(const std::function<void(const juce::String&,const juce::String&,const juce::String&,creation::agent::Effect,juce::var)>&);
    juce::var segmentView(const juce::var&) const;
    juce::var upsertNarrationSegment(const juce::var&) const;
    std::map<juce::String,std::shared_ptr<movie::voice::Preview>> previews;std::vector<juce::String> previewOrder;
    class Library;class Monitor;class Timeline;class Inspector;class TrackInspector;class EffectsPanel;class AutomationEditor;class TransitionPanel;
    struct Job
    {
        // Message-thread fields. Workers may access only progress and cancel.
        juce::String id,type,projectId,status{"idle"},error;
        juce::var result,info;   // info: resolved parameters known at start (e.g. render range)
        std::atomic<double> progress{0};std::atomic<bool> cancel{false};
    };
    Result execute(const juce::String&,const juce::var&);
    Result startJob(const juce::String&,std::function<juce::var(Job&)>,std::function<void(const juce::var&)> completed = {});
    void registerCommands();void runUi(const juce::String&,const juce::var& = movie::object({}));
    void confirmProjectChange(const juce::String&, const juce::var&);
    void changed();void refresh();void selectClip(const juce::String&);void selectMedia(const juce::String&, const juce::String& versionId = {});
    void selectTrack(const juce::String&, bool showInspector=true);
    void showTransition(const juce::String&,const juce::String& clip={});
    void selectAutomationPoint(const juce::String& lane,const juce::String& point);
    void addTrackMenu(juce::Component*);
    void trackMenu(const juce::String&, juce::Point<int>);
    void removeTrack(const juce::String&);
    void renameTrack();
    void createTrack(const juce::String&);
#if JUCE_DEBUG
    class TrackUiCheck;
    std::unique_ptr<TrackUiCheck> trackUiCheck;
#endif
    juce::var state()const;juce::var jobs()const;
    void chooseImport();void chooseExport();void chooseExportDestination(const juce::String& mode,const juce::String& startText,const juce::String& endText);void newProjectDialog();void openProjectMenu();void titleDialog();void showSettings();void showHelp();
    void warn(const juce::String&);void timerCallback()override;
    juce::StringArray getMenuBarNames()override;
    juce::PopupMenu getMenuForIndex(int,const juce::String&)override;
    void menuItemSelected(int,int)override;

    movie::Document document;
    movie::Playback playback,sourcePlayback;
    movie::VisualCapture visualCapture;
    movie::RecordingCoordinator recording{visualCapture};
    bool quitAfterRecording=false;
    double recordingStart=0.0;double recordingEnd=0.0;            // timeline position where the active take began
    double transportPosition() const;     // playhead: follows the take while recording, otherwise the playback position
    void pollRecording();void publishRecording(const juce::var&);
    bool liveSourceSelected() const;
    void syncVisualCapture();
    creation::assets::ProjectSession session;
    creation::suite::SuiteSettings settings;
    creation::agent::VirtualEngineer engineer{creation::assets::SuiteAppDomain::movie};
    creation::agent::AgentApi api{engineer};
    // Every connected AI assistant (BYOK, local, remote through the MCP gateway) in its own panel.
    creation::agent::SuiteAssistantConversation assistants{engineer, api};
    creation::ui::SuiteDesktopAuthSession auth{"movie"};
    CreationSuiteHeaderBar header;
    juce::LookAndFeel_V4 look;
    juce::MenuBarComponent menu{this};
    juce::Label status,timecode,phoneStatus;
    juce::TextButton split{"Split"},title{"Title"},fit{"Fit timeline"},cancelJob{"Cancel job"},pairPhone{"Pair Phone"},disconnectPhoneButton{"Disconnect Phone"};
    juce::Slider zoom;
    std::unique_ptr<Library> library;std::unique_ptr<Monitor> monitor,sourceMonitor;
    std::unique_ptr<Timeline> timeline;std::unique_ptr<Inspector> inspector;
    std::unique_ptr<TrackInspector> trackInspector;
    std::unique_ptr<EffectsPanel> effectsPanel;
    std::unique_ptr<TransitionPanel> transitionPanel;
    std::unique_ptr<VoicePanel> voicePanel;
    std::unique_ptr<creation::agent::EngineerChat> chat;
    std::unique_ptr<creation::agent::CardsPanel> cards;
    std::unique_ptr<CreationDock::DockManager> dock;
    std::unique_ptr<juce::FileChooser> chooser;
    std::unique_ptr<juce::DocumentWindow> settingsWindow,helpWindow,phonePairingWindow;
    juce::String selectedClip,selectedMedia,selectedMediaVersion,selectedTrack,selectedTransition,lastStatus;
    juce::String monitoredCaptureTrack;
    bool viewerFollowsInputs=true;
    double visibleStart=0,pixelsPerSecond=35,lastPreviewTime=-1;
    std::shared_ptr<Job> job=std::make_shared<Job>();std::thread worker;
    bool closing=false,quitAfterSave=false;int autosaveTicks=0;
    std::function<void()> afterSave;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};

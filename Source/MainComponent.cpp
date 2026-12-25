#include "MainComponent.h"
#include "MovieProjectMedia.h"
#include "MovieWebCamPairing.h"
#include "MovieCaptureInputs.h"
#if JUCE_DEBUG
#include "MovieRecordingWriter.h"
#endif
#include "Branding.h"
#include "Legal/EulaText.h"
#include <creation/assets/ProjectAssetService.h>
#include <creation/assets/ProjectContainerService.h>
#include <creation/assets/ProjectWorkspaceService.h>
#include <creation/assets/VfsEntryInputStream.h>
#include <creation/suite/SuiteSettings.h>
#include <creation/suite/SuiteStoragePaths.h>
#include <creation/voice/AudioUtil.h>
#include <creation/voice/PronunciationRules.h>
#include <creation/services/SuiteVfsJsonStore.h>
#include <creation/ui/SuiteEulaPanel.h>
#include <creation/ui/SuiteJUCEApplication.h>
#include <creation/ui/SuiteSettingsPanel.h>

namespace
{
constexpr const char* kMovieStateEntry = "Project/movie-state.json";
constexpr const char* kMovieLayoutEntry = "movie/layout.json";

class NonOwningHost final : public juce::Component
{
public:
    explicit NonOwningHost(juce::Component& c) : child(c) { addAndMakeVisible(child); }
    void resized() override { child.setBounds(getLocalBounds()); }
private:
    juce::Component& child;
};

juce::String formatTimecode(double seconds, int fpsNum, int fpsDen)
{
    const double fps = fpsDen > 0 && fpsNum > 0 ? (double) fpsNum / fpsDen : 30.0;
    const int safeFps = std::max(1, (int) std::lround(fps));
    const int64_t totalFrames = std::max<int64_t>(0, std::llround(std::max(0.0, seconds) * fps));
    const int frames = (int) (totalFrames % safeFps);
    const int64_t totalSecs = totalFrames / safeFps;
    const int secs = (int) (totalSecs % 60);
    const int mins = (int) ((totalSecs / 60) % 60);
    const int hours = (int) (totalSecs / 3600);
    return juce::String::formatted("%02d:%02d:%02d:%02d", hours, mins, secs, frames);
}

// Time entry: a number of seconds, "12.5", "mm:ss", "hh:mm:ss" or "hh:mm:ss:ff" (frames of the project rate).
bool parseTimeValue(const juce::var& v, int fpsNum, int fpsDen, double& seconds)
{
    if (v.isInt() || v.isInt64() || v.isDouble()) { seconds = (double) v; return std::isfinite(seconds); }
    const auto text = v.toString().trim();
    if (text.isEmpty()) return false;
    const double fps = fpsDen > 0 && fpsNum > 0 ? (double) fpsNum / fpsDen : 30.0;
    if (! text.containsChar(':')) { if (! text.containsOnly("0123456789.")) return false; seconds = text.getDoubleValue(); return true; }
    juce::StringArray parts; parts.addTokens(text, ":", "");
    if (parts.size() < 2 || parts.size() > 4) return false;
    for (const auto& part : parts) if (part.isEmpty() || ! part.containsOnly("0123456789.")) return false;
    double total = 0.0;
    if (parts.size() == 4) { total = parts[0].getDoubleValue() * 3600 + parts[1].getDoubleValue() * 60 + parts[2].getDoubleValue() + parts[3].getDoubleValue() / fps; }
    else if (parts.size() == 3) total = parts[0].getDoubleValue() * 3600 + parts[1].getDoubleValue() * 60 + parts[2].getDoubleValue();
    else total = parts[0].getDoubleValue() * 60 + parts[1].getDoubleValue();
    seconds = total; return true;
}

// Resolves and validates the range to render. mode: "entire" | "custom". Times snap to whole frames.
bool resolveRenderRange(const juce::String& mode, const juce::var& startIn, const juce::var& endIn, const movie::Sequence& seq,
                        double& start, double& end, juce::String& error)
{
    const double total = seq.duration(), fs = seq.frameSeconds();
    if (mode == "entire" || mode.isEmpty()) { start = 0.0; end = total; return true; }
    if (mode != "custom") { error = "Unknown render range \"" + mode + "\". Available: entire, custom."; return false; }
    start = 0.0; end = total;
    if (! startIn.isVoid() && ! parseTimeValue(startIn, seq.fpsNum, seq.fpsDen, start)) { error = "Start time is not a valid time."; return false; }
    if (! endIn.isVoid() && ! parseTimeValue(endIn, seq.fpsNum, seq.fpsDen, end)) { error = "End time is not a valid time."; return false; }
    start = seq.snap(start); end = seq.snap(end);
    if (start < 0.0) { error = "Start time cannot be before the beginning of the timeline."; return false; }
    if (end > total + fs * 0.5) { error = "End time is past the end of the occupied timeline (" + formatTimecode(total, seq.fpsNum, seq.fpsDen) + ")."; return false; }
    end = std::min(end, total);
    if (end - start < fs * 0.5) { error = "The end time must be at least one frame after the start time."; return false; }
    return true;
}

juce::var schemaObj(std::initializer_list<std::pair<juce::Identifier, juce::var>> props,
                    juce::StringArray required = {})
{
    juce::Array<juce::var> req;
    for (const auto& r : required) req.add(r);
    return movie::object({
        { "type", "object" },
        { "properties", movie::object(props) },
        { "required", req },
        { "additionalProperties", false }
    });
}
} // namespace

// =============================================================================
// Library Panel
// =============================================================================
class MainComponent::Library final : public juce::Component
{
public:
#if JUCE_DEBUG
    friend class MainComponent::TrackUiCheck;
#endif
    explicit Library(MainComponent& o) : owner(o)
    {
        importBtn.onClick = [this] { owner.chooseImport(); };
        placeBtn.onClick = [this]
        {
            if (owner.selectedMedia.isNotEmpty())
                owner.runUi("movie.timeline.place", movie::object({
                    { "assetId", owner.selectedMedia },
                    { "versionId", owner.selectedMediaVersion },
                    { "trackId", owner.selectedTrack },
                    { "start", owner.playback.position() }
                }));
        };
        titleBtn.onClick = [this] { owner.titleDialog(); };
        refreshBtn.onClick = [this] { owner.runUi("movie.media.refresh"); };
        addAndMakeVisible(importBtn);
        addAndMakeVisible(placeBtn);
        addAndMakeVisible(titleBtn);
        addAndMakeVisible(refreshBtn);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(creation_movie::branding::panelColour());
        auto area = getLocalBounds().reduced(10);
        area.removeFromTop(38);

        g.setColour(juce::Colours::white.withAlpha(0.75f));
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText("Project Media (" + juce::String(owner.document.sequence.media.size()) + ")",
                   area.removeFromTop(22), juce::Justification::centredLeft);

        if (owner.document.sequence.media.empty())
        {
            g.setColour(juce::Colours::white.withAlpha(0.45f));
            g.setFont(juce::FontOptions(13.0f));
            g.drawFittedText("No compatible project media yet.\nImport external media or refresh the shared project catalog.",
                             area.reduced(8), juce::Justification::centred, 3);
            return;
        }

        int y = area.getY();
        for (const auto& m : owner.document.sequence.media)
        {
            juce::Rectangle<int> row(area.getX(), y, area.getWidth(), 54);
            if (row.getBottom() > getHeight() - 8)
                break;

            const bool selected = (m.id == owner.selectedMedia && m.versionId == owner.selectedMediaVersion);
            g.setColour(selected ? creation_movie::branding::accentColour().withAlpha(0.28f)
                                 : juce::Colour(0xff182232));
            g.fillRoundedRectangle(row.toFloat(), 6.0f);
            g.setColour(selected ? creation_movie::branding::accentColour()
                                 : juce::Colours::white.withAlpha(0.14f));
            g.drawRoundedRectangle(row.toFloat(), 6.0f, 1.0f);

            g.setColour(juce::Colours::white);
            g.setFont(juce::FontOptions(13.5f, juce::Font::bold));
            g.drawText(m.name, row.reduced(8, 4).removeFromTop(20), juce::Justification::centredLeft, true);

            juce::String meta;
            if (m.info.hasVideo)
                meta << m.info.width << "x" << m.info.height << " " << m.info.videoCodec << " ";
            if (m.info.hasAudio)
                meta << m.info.sampleRate << "Hz " << m.info.channels << "ch " << m.info.audioCodec << " ";
            meta << juce::String(m.info.duration, 2) << "s";

            g.setColour(juce::Colours::white.withAlpha(0.65f));
            g.setFont(juce::FontOptions(11.5f));
            g.drawText(meta, row.reduced(8, 4).withTrimmedTop(22), juce::Justification::centredLeft, true);

            y += 60;
        }
    }

    void resized() override
    {
        auto top = getLocalBounds().reduced(10).removeFromTop(30);
        const int w = std::max(40, (top.getWidth() - 12) / 4);
        importBtn.setBounds(top.removeFromLeft(w));
        top.removeFromLeft(4);
        placeBtn.setBounds(top.removeFromLeft(w));
        top.removeFromLeft(4);
        titleBtn.setBounds(top.removeFromLeft(w));
        top.removeFromLeft(4);
        refreshBtn.setBounds(top);
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        auto area = getLocalBounds().reduced(10);
        area.removeFromTop(60);
        const int idx = (e.y - area.getY()) / 60;
        if (idx >= 0 && idx < (int) owner.document.sequence.media.size())
        {
            const auto& m = owner.document.sequence.media[(size_t) idx];
            owner.selectMedia(m.id, m.versionId);
            if (e.mods.isPopupMenu())
            {
                juce::PopupMenu mMenu;
                mMenu.addItem(1, "Place at Playhead");
                mMenu.addItem(2, "Append to End of Timeline");
                mMenu.showMenuAsync(
                    juce::PopupMenu::Options().withTargetScreenArea({ e.getScreenX(), e.getScreenY(), 1, 1 }),
                    [this, id = m.id, version = m.versionId](int res)
                    {
                        if (res == 1)
                            owner.runUi("movie.timeline.place", movie::object({ { "assetId", id }, { "versionId", version }, { "trackId", owner.selectedTrack }, { "start", owner.playback.position() } }));
                        else if (res == 2)
                            owner.runUi("movie.timeline.place", movie::object({ { "assetId", id }, { "versionId", version }, { "trackId", owner.selectedTrack }, { "start", owner.document.sequence.duration() } }));
                    });
            }
        }
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        mouseDown(e);
        if (owner.selectedMedia.isNotEmpty())
            owner.runUi("movie.timeline.place", movie::object({
                { "assetId", owner.selectedMedia },
                    { "versionId", owner.selectedMediaVersion },
                { "trackId", owner.selectedTrack },
                { "start", owner.playback.position() }
            }));
    }

private:
    MainComponent& owner;
    juce::TextButton importBtn { "Import..." }, placeBtn { "Place" }, titleBtn { "+ Title" }, refreshBtn { "Refresh" };
};

// =============================================================================
// Monitor Panel (Source Monitor & Program Monitor)
// =============================================================================
class MainComponent::Monitor final : public juce::Component
{
public:
    Monitor(MainComponent& o, movie::Playback& p, bool isSourceMonitor)
        : owner(o), player(p), sourceMode(isSourceMonitor)
    {
        if(!sourceMode)
        {
            inputChoice.setName("Central viewer source");
            inputChoice.setTooltip("Monitor one input or review the timeline. This never changes which inputs are recorded.");
            inputChoice.onChange=[this]
            {
                const int index=inputChoice.getSelectedId()-2;
                owner.monitorCaptureInput(juce::isPositiveAndBelow(index,(int)inputTracks.size())?inputTracks[(size_t)index]:juce::String());
            };
            addInput.setName("Add recording input");
            addInput.onClick=[this]{owner.showCaptureInputs(&addInput);};
            recordInputs.onClick=[this]{owner.runUi(owner.recording.active()?"movie.recording.stop":"movie.recording.start");};
            addAndMakeVisible(inputChoice);addAndMakeVisible(addInput);addAndMakeVisible(recordInputs);
        }
        playBtn.onClick = [this]
        {
            if(!sourceMode && owner.monitoredCaptureTrack.isNotEmpty()){owner.monitorCaptureInput({});return;}
            if(sourceMode && owner.liveSourceSelected())
            {owner.monitorCaptureInput(owner.selectedTrack);return;}
            if (sourceMode)
                player.play(! player.playing());
            else
                owner.runUi(player.playing() ? "movie.transport.pause" : "movie.transport.play");
        };
        stopBtn.onClick = [this]
        {
            if(!sourceMode && owner.recording.active()){owner.runUi("movie.recording.stop");return;}
            if(sourceMode && owner.liveSourceSelected())
            {owner.monitorCaptureInput({});return;}
            if (sourceMode)
            {
                player.play(false);
                player.seek(0.0);
            }
            else
            {
                owner.runUi("movie.transport.stop");
            }
        };
        stepBackBtn.onClick = [this]
        {
            if (sourceMode)
            {
                player.play(false);
                player.seek(std::max(0.0, player.position() - owner.document.sequence.frameSeconds()));
            }
            else
            {
                owner.runUi("movie.transport.step", movie::object({ { "frames", -1 } }));
            }
        };
        stepFwdBtn.onClick = [this]
        {
            if (sourceMode)
            {
                player.play(false);
                player.seek(player.position() + owner.document.sequence.frameSeconds());
            }
            else
            {
                owner.runUi("movie.transport.step", movie::object({ { "frames", 1 } }));
            }
        };
        addAndMakeVisible(playBtn);
        addAndMakeVisible(stopBtn);
        addAndMakeVisible(stepBackBtn);
        addAndMakeVisible(stepFwdBtn);
    }

    void refreshInputs()
    {
        if(sourceMode){playBtn.setButtonText(owner.liveSourceSelected()?"View":"Play");return;}
        const auto& sequence=owner.document.sequence;
        if(sequence.findTrack(owner.monitoredCaptureTrack)<0)owner.monitoredCaptureTrack={};
        if(owner.viewerFollowsInputs && owner.monitoredCaptureTrack.isEmpty())
            for(const auto& track:sequence.tracks)if(movie::recordsCaptureInput(track) && track.type=="video"){owner.monitoredCaptureTrack=track.id;break;}
        juce::String stamp=owner.monitoredCaptureTrack;
        int count=0;
        for(const auto& track:sequence.tracks)if(movie::isCaptureInput(track))
        {stamp+=track.id+track.name+(track.enabled?"1":"0");if(track.enabled)++count;}
        if(stamp!=inputStamp)
        {
            inputStamp=stamp;inputTracks.clear();inputChoice.clear(juce::dontSendNotification);
            inputChoice.addItem("Timeline review",1);
            for(const auto& track:sequence.tracks)if(movie::isCaptureInput(track))
            {
                inputTracks.push_back(track.id);
                const int id=(int)inputTracks.size()+1;
                inputChoice.addItem(track.name+(track.enabled?" / record enabled":" / monitor only"),id);
                if(track.id==owner.monitoredCaptureTrack)inputChoice.setSelectedId(id,juce::dontSendNotification);
            }
            if(inputChoice.getSelectedId()==0)inputChoice.setSelectedId(1,juce::dontSendNotification);
        }
        const bool recording=owner.recording.active();
        addInput.setEnabled(!recording && owner.job->status!="running");
        recordInputs.setButtonText(recording?"Stop recording":"Record "+juce::String(count)+" inputs");
        recordInputs.setEnabled(recording || (count>0 && owner.job->status!="running"));
        playBtn.setButtonText(owner.monitoredCaptureTrack.isEmpty()?"Play":"Review");
        stepBackBtn.setEnabled(owner.monitoredCaptureTrack.isEmpty());stepFwdBtn.setEnabled(owner.monitoredCaptureTrack.isEmpty());
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(juce::Colour(0xff0b0f17));
        auto bounds = getLocalBounds().reduced(8);
        if(!sourceMode)bounds.removeFromTop(36);
        auto controls = bounds.removeFromBottom(32);
        auto scrubBar = bounds.removeFromBottom(16).reduced(2, 4);

        const auto trackId=sourceMode?owner.selectedTrack:owner.monitoredCaptureTrack;
        const bool live=sourceMode?owner.liveSourceSelected():trackId.isNotEmpty();
        const auto capture=live?owner.visualCapture.preview(trackId):movie::VisualPreview{};
        const auto frame = live?(capture.state=="live" || capture.state=="starting"?capture.image:juce::Image()):player.preview();
        if (frame.isValid())
        {
            g.drawImageWithin(frame, bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(),
                              juce::RectanglePlacement::centred, false);
        }
        else if(!live || capture.sampleCount==0 || capture.state!="live")
        {
            g.setColour(juce::Colours::white.withAlpha(0.35f));
            g.setFont(juce::FontOptions(14.0f));
            g.drawText(live?"Capture: "+capture.state+" — "+capture.message:sourceMode ? "Source Monitor: Select a media asset or capture track"
                                  : "Add input... to monitor a camera, phone, screen or microphone; Timeline review plays edited media",
                       bounds, juce::Justification::centred);
        }

        if(live && capture.sampleCount>0)
        {
            const float level=juce::jlimit(0.0f,1.0f,capture.peak);
            const float meter=level>0?juce::jlimit(0.0f,1.0f,(20*std::log10(level)+60)/60):0;
            g.setColour(juce::Colours::darkgrey);g.fillRect(bounds.getX()+20,bounds.getCentreY(),bounds.getWidth()-40,24);
            g.setColour(level>0.95f?juce::Colours::orange:juce::Colours::limegreen);g.fillRect(bounds.getX()+20,bounds.getCentreY(),(int)((bounds.getWidth()-40)*meter),24);
            g.setColour(juce::Colours::white);g.drawText("Microphone input / "+juce::String(level>0?20*std::log10(level):-100,1)+" dBFS",bounds.withHeight(70),juce::Justification::centredBottom);
        }
        // Overlay badge
        g.setColour(juce::Colours::black.withAlpha(0.6f));
        const int badgeWidth=juce::jmin(bounds.getWidth()-16,460);
        g.fillRoundedRectangle((float) bounds.getX() + 8.0f, (float) bounds.getY() + 8.0f, (float)badgeWidth, 24.0f, 4.0f);
        g.setColour(juce::Colours::white.withAlpha(0.9f));
        g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
        const auto& seq = owner.document.sequence;
        const auto tc = formatTimecode(player.position(), seq.fpsNum, seq.fpsDen);
        const int trackIndex=seq.findTrack(trackId);
        const auto inputName=trackIndex>=0?seq.tracks[(size_t)trackIndex].name:juce::String();
        g.drawText(live?"MONITOR / "+capture.state+" / "+inputName:(sourceMode ? "SRC  " : "TIMELINE  ") + tc,
                   bounds.getX() + 14, bounds.getY() + 8, badgeWidth-12, 24, juce::Justification::centredLeft);
        if(owner.recording.active())
        {
            const auto recTime=formatTimecode(owner.transportPosition(),seq.fpsNum,seq.fpsDen);
            const bool blink=(juce::Time::getMillisecondCounter()/500)%2==0;
            const int rw=150;juce::Rectangle<float> rec((float)bounds.getRight()-rw-8,(float)bounds.getY()+8,(float)rw,24);
            g.setColour(juce::Colour(0xffd01f2f));g.fillRoundedRectangle(rec,4.0f);
            g.setColour(blink?juce::Colours::white:juce::Colour(0x66ffffff));g.fillEllipse(rec.getX()+8,rec.getY()+7,10,10);
            g.setColour(juce::Colours::white);g.setFont(juce::FontOptions(12.0f,juce::Font::bold));g.drawText("REC  "+recTime,rec.withTrimmedLeft(22),juce::Justification::centredLeft);
        }

        // Scrub bar
        g.setColour(juce::Colour(0xff1e293b));
        g.fillRoundedRectangle(scrubBar.toFloat(), 3.0f);
        double dur = seq.duration();
        if (sourceMode)
        {
            if (const auto* m = seq.findMedia(owner.selectedMedia, owner.selectedMediaVersion))
                dur = m->info.duration;
            else
                dur = 0.0;
        }
        if (dur > 0.0)
        {
            const float ratio = (float) juce::jlimit(0.0, 1.0, player.position() / dur);
            auto filled = scrubBar.withWidth((int) std::lround(scrubBar.getWidth() * ratio));
            g.setColour(creation_movie::branding::accentColour());
            g.fillRoundedRectangle(filled.toFloat(), 3.0f);
        }
        playBtn.setButtonText(live?(sourceMode?"View":"Review"):player.playing() ? "Pause" : "Play");
        stepBackBtn.setEnabled(!live);stepFwdBtn.setEnabled(!live);
        juce::ignoreUnused(controls);
    }

    void resized() override
    {
        if(!sourceMode)
        {
            auto top=getLocalBounds().reduced(8).removeFromTop(28);
            recordInputs.setBounds(top.removeFromRight(140));top.removeFromRight(6);
            addInput.setBounds(top.removeFromRight(126));top.removeFromRight(6);
            inputChoice.setBounds(top);
        }
        auto row = getLocalBounds().reduced(8).removeFromBottom(28);
        stepBackBtn.setBounds(row.removeFromLeft(54));
        row.removeFromLeft(4);
        playBtn.setBounds(row.removeFromLeft(68));
        row.removeFromLeft(4);
        stopBtn.setBounds(row.removeFromLeft(58));
        row.removeFromLeft(4);
        stepFwdBtn.setBounds(row.removeFromLeft(54));
    }

    void mouseDown(const juce::MouseEvent& e) override { scrubAt(e); }
    void mouseDrag(const juce::MouseEvent& e) override { scrubAt(e); }

private:
    void scrubAt(const juce::MouseEvent& e)
    {
        if(!sourceMode && owner.monitoredCaptureTrack.isNotEmpty())return;
        if(sourceMode && owner.liveSourceSelected())return;
        auto bounds = getLocalBounds().reduced(8);
        bounds.removeFromBottom(32);
        auto scrubBar = bounds.removeFromBottom(16);
        if (! scrubBar.expanded(0, 6).contains(e.getPosition()))
            return;

        double dur = owner.document.sequence.duration();
        if (sourceMode)
        {
            if (const auto* m = owner.document.sequence.findMedia(owner.selectedMedia, owner.selectedMediaVersion))
                dur = m->info.duration;
            else
                dur = 0.0;
        }
        if (dur <= 0.0)
            return;

        const double ratio = juce::jlimit(0.0, 1.0, (e.x - scrubBar.getX()) / (double) std::max(1, scrubBar.getWidth()));
        const double t = owner.document.sequence.snap(ratio * dur);
        if (sourceMode)
            player.seek(t);
        else
            owner.runUi("movie.transport.seek", movie::object({ { "time", t } }));
    }

    MainComponent& owner;
    movie::Playback& player;
    bool sourceMode = false;
    juce::ComboBox inputChoice;
    juce::TextButton addInput{"Add input..."},recordInputs{"Record inputs"};
    std::vector<juce::String> inputTracks;
    juce::String inputStamp{"uninitialized"};
    juce::TextButton playBtn { "Play" }, stopBtn { "Stop" }, stepBackBtn { "< 1f" }, stepFwdBtn { "1f >" };
};

// =============================================================================
// Timeline Panel
// =============================================================================
#include "TrackTimeline.inc"

// =============================================================================
// Inspector Panel
// =============================================================================
class MainComponent::Inspector final : public juce::Component
{
public:
    explicit Inspector(MainComponent& o) : owner(o)
    {
        auto setupSlider = [this](juce::Slider& s, double minV, double maxV, double stepV)
        {
            s.setSliderStyle(juce::Slider::LinearHorizontal);
            s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, 22);
            s.setRange(minV, maxV, stepV);
            addAndMakeVisible(s);
        };
        setupSlider(gainSlider, 0.0, 4.0, 0.05);
        setupSlider(opacitySlider, 0.0, 1.0, 0.05);

        gainSlider.onDragEnd = [this] { applyLevels(); };
        opacitySlider.onDragEnd = [this] { applyLevels(); };

        applyTrimBtn.onClick = [this]
        {
            if (owner.selectedClip.isEmpty()) return;
            owner.runUi("movie.timeline.trim", movie::object({
                { "clipId", owner.selectedClip },
                { "sourceIn", sourceInEditor.getText().getDoubleValue() },
                { "duration", durationEditor.getText().getDoubleValue() }
            }));
        };
        deleteBtn.onClick = [this]
        {
            if (owner.selectedClip.isNotEmpty())
                owner.runUi("movie.timeline.remove", movie::object({ { "clipId", owner.selectedClip }, { "ripple", false } }));
        };
        rippleBtn.onClick = [this]
        {
            if (owner.selectedClip.isNotEmpty())
                owner.runUi("movie.timeline.remove", movie::object({ { "clipId", owner.selectedClip }, { "ripple", true } }));
        };

        addAndMakeVisible(sourceInEditor);
        addAndMakeVisible(durationEditor);
        addAndMakeVisible(applyTrimBtn);
        addAndMakeVisible(deleteBtn);
        addAndMakeVisible(rippleBtn);
    }

    void syncFromSelection()
    {
        const int idx = owner.document.sequence.findClip(owner.selectedClip);
        const bool hasClip = idx >= 0;
        gainSlider.setEnabled(hasClip);
        opacitySlider.setEnabled(hasClip);
        sourceInEditor.setEnabled(hasClip);
        durationEditor.setEnabled(hasClip);
        applyTrimBtn.setEnabled(hasClip);
        deleteBtn.setEnabled(hasClip);
        rippleBtn.setEnabled(hasClip);

        if (hasClip)
        {
            const auto& c = owner.document.sequence.clips[(size_t) idx];
            gainSlider.setValue((double) c.videoParams.getWithDefault("gain", 1.0), juce::dontSendNotification);
            opacitySlider.setValue((double) c.videoParams.getWithDefault("opacity", 1.0), juce::dontSendNotification);
            sourceInEditor.setText(juce::String(c.sourceStartSeconds, 3), juce::dontSendNotification);
            durationEditor.setText(juce::String(c.durationSeconds, 3), juce::dontSendNotification);
        }
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(creation_movie::branding::panelColour());
        auto area = getLocalBounds().reduced(12);

        g.setColour(juce::Colours::white);
        g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        g.drawText("Clip & Media Inspector", area.removeFromTop(24), juce::Justification::centredLeft);

        const int idx = owner.document.sequence.findClip(owner.selectedClip);
        if (idx >= 0)
        {
            const auto& c = owner.document.sequence.clips[(size_t) idx];
            g.setColour(juce::Colours::white.withAlpha(0.85f));
            g.setFont(juce::FontOptions(12.5f));
            juce::String info;
            info << "Clip: " << c.displayName << " (Track " << c.trackIndex << ")\n"
                 << "Timeline Start: " << juce::String(c.startSeconds, 3) << "s\n"
                 << "Source Range: " << juce::String(c.sourceStartSeconds, 3) << "s -> "
                 << juce::String(c.sourceStartSeconds + c.durationSeconds, 3) << "s";
            g.drawFittedText(info, area.removeFromTop(62), juce::Justification::topLeft, 4);
        }
        else
        {
            g.setColour(juce::Colours::white.withAlpha(0.45f));
            g.setFont(juce::FontOptions(12.5f));
            g.drawText("No timeline clip selected.", area.removeFromTop(62), juce::Justification::centredLeft);
        }

        g.setColour(juce::Colours::white.withAlpha(0.75f));
        g.setFont(juce::FontOptions(12.0f));
        g.drawText("Gain", 12, 102, 70, 24, juce::Justification::centredLeft);
        g.drawText("Opacity", 12, 132, 70, 24, juce::Justification::centredLeft);
        g.drawText("Source In (s)", 12, 166, 86, 24, juce::Justification::centredLeft);
        g.drawText("Duration (s)", 12, 196, 86, 24, juce::Justification::centredLeft);
    }

    void resized() override
    {
        const int w = std::max(80, getWidth() - 106);
        gainSlider.setBounds(94, 102, w, 24);
        opacitySlider.setBounds(94, 132, w, 24);
        sourceInEditor.setBounds(100, 166, w - 6, 24);
        durationEditor.setBounds(100, 196, w - 6, 24);
        applyTrimBtn.setBounds(12, 228, getWidth() - 24, 26);
        const int half = (getWidth() - 28) / 2;
        deleteBtn.setBounds(12, 260, half, 26);
        rippleBtn.setBounds(16 + half, 260, half, 26);
    }

private:
    void applyLevels()
    {
        if (owner.selectedClip.isEmpty()) return;
        owner.runUi("movie.timeline.levels", movie::object({
            { "clipId", owner.selectedClip },
            { "gain", gainSlider.getValue() },
            { "opacity", opacitySlider.getValue() }
        }));
    }

    MainComponent& owner;
    juce::Slider gainSlider, opacitySlider;
    juce::TextEditor sourceInEditor, durationEditor;
    juce::TextButton applyTrimBtn { "Apply Source In / Duration" };
    juce::TextButton deleteBtn { "Delete Clip" }, rippleBtn { "Ripple Delete" };
};

#include "AutomationEditor.inc"
#include "EffectsPanel.inc"
#include "TrackInspector.inc"
#include "TransitionPanel.inc"
#include "VoicePanel.inc"
#include "MovieTransitionCards.h"
#include "TrackUiCheck.inc"

// =============================================================================
// MainComponent Implementation
// =============================================================================
void MainComponent::showTransition(const juce::String& id,const juce::String& clip)
{
    selectedTransition=id;if(clip.isNotEmpty())selectedClip=clip;else if(id.isNotEmpty())selectedClip={};
    for(const auto& tr:document.sequence.transitions)if(tr.id==id)selectedTrack=tr.trackId;
    transitionPanel->sync();dock->activatePanel("transitions");timeline->repaint();
}
void MainComponent::selectAutomationPoint(const juce::String& lane,const juce::String& point)
{
    selectTrack(lane,false);dock->activatePanel("effects");effectsPanel->selectPoint(point);
}
MainComponent::MainComponent()
{
    setLookAndFeel(&look);
    setWantsKeyboardFocus(true);

    juce::String settingsErr;
    creation::suite::SuiteSettingsStore settingsStore;
    settings = settingsStore.load(settingsErr);

    playback.setCaptureMonitor(&visualCapture);
    const auto audioErr = playback.initialiseAudio();
    sourcePlayback.initialiseAudio();
    if (audioErr.isNotEmpty())
        lastStatus = "Audio output unavailable (" + audioErr + "); using wall-clock preview transport.";

    header.setAppTitle("Djehuti Movie");
    header.setLogoImage(creation::ui::getSuiteLogoImage(creation::ui::SuiteLogoId::movie));
    header.setSelectedLogoId(creation::ui::SuiteLogoId::movie);
    header.setSeparatePauseButtonVisible(true);
    header.setTransportButtonVisible(CreationSuiteHeaderBar::TransportButtonSlot::record, true);
    header.setTransportButtonVisible(CreationSuiteHeaderBar::TransportButtonSlot::click, false);
    header.setTransportButtonVisible(CreationSuiteHeaderBar::TransportButtonSlot::loop, false);
    header.onPlay = [this] { runUi("movie.transport.play"); };
    header.onPause = [this] { runUi("movie.transport.pause"); };
    header.onRecord = [this] { runUi("movie.recording.start"); };
    header.onStop = [this] { runUi(recording.active()?"movie.recording.stop":"movie.transport.stop"); };
    header.onRewind = [this] { runUi("movie.transport.step", movie::object({ { "frames", -1 } })); };
    header.onFastForward = [this] { runUi("movie.transport.step", movie::object({ { "frames", 1 } })); };
    header.onRewindToStart = [this] { runUi("movie.transport.seek", movie::object({ { "time", 0.0 } })); };
    header.onFastForwardToEnd = [this] { runUi("movie.transport.seek", movie::object({ { "time", document.sequence.duration() } })); };
    header.onProjectMenuRequested = [this] { openProjectMenu(); };
    header.onSuiteRequested = [this] { showSettings(); };
    addAndMakeVisible(header);

    addAndMakeVisible(menu);
    addAndMakeVisible(status);
    addAndMakeVisible(timecode);
    addAndMakeVisible(split);
    addAndMakeVisible(title);
    addAndMakeVisible(fit);
    addAndMakeVisible(pairPhone); pairPhone.onClick=[this]{showPhonePairing();};
    addAndMakeVisible(phoneStatus);addAndMakeVisible(disconnectPhoneButton);
    phoneStatus.setColour(juce::Label::textColourId,juce::Colours::white.withAlpha(0.85f));
    disconnectPhoneButton.onClick=[this]{disconnectPhone();};
    addAndMakeVisible(cancelJob);
    addAndMakeVisible(zoom);

    timecode.setFont(juce::FontOptions(14.0f, juce::Font::bold));
    timecode.setColour(juce::Label::textColourId, juce::Colours::white);
    status.setColour(juce::Label::textColourId, juce::Colours::white.withAlpha(0.85f));

    split.onClick = [this]
    {
        if (selectedClip.isEmpty()) { warn("Select a timeline clip first."); return; }
        runUi("movie.timeline.split", movie::object({ { "clipId", selectedClip }, { "time", playback.position() } }));
    };
    title.onClick = [this] { titleDialog(); };
    fit.onClick = [this]
    {
        visibleStart = 0.0;
        const double dur = std::max(5.0, document.sequence.duration());
        const int availW = std::max(200, (timeline ? timeline->getWidth() : 800) - 260);
        pixelsPerSecond = juce::jlimit(5.0, 200.0, availW / dur);
        zoom.setValue(pixelsPerSecond, juce::dontSendNotification);
        if (timeline) timeline->repaint();
    };
    cancelJob.onClick = [this] { runUi("movie.job.cancel"); };

    zoom.setSliderStyle(juce::Slider::LinearHorizontal);
    zoom.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    zoom.setRange(5.0, 200.0, 1.0);
    zoom.setValue(pixelsPerSecond, juce::dontSendNotification);
    zoom.onValueChange = [this]
    {
        pixelsPerSecond = zoom.getValue();
        if (timeline) timeline->repaint();
    };

    library = std::make_unique<Library>(*this);
    monitor = std::make_unique<Monitor>(*this, playback, false);
    sourceMonitor = std::make_unique<Monitor>(*this, sourcePlayback, true);
    timeline = std::make_unique<Timeline>(*this);
    inspector = std::make_unique<Inspector>(*this);
    trackInspector = std::make_unique<TrackInspector>(*this);
    effectsPanel = std::make_unique<EffectsPanel>(*this);
    transitionPanel=std::make_unique<TransitionPanel>(*this);
    voicePanel=std::make_unique<VoicePanel>(*this);
    engineer.setShippedCards(movie::transitionCards());
    chat = std::make_unique<creation::agent::EngineerChat>(engineer);
    cards = std::make_unique<creation::agent::CardsPanel>(engineer);

    dock = std::make_unique<CreationDock::DockManager>(*this);
    using Zone = CreationDock::DockTargetZone;
    dock->registerPanel("library", "Media Library", std::make_unique<NonOwningHost>(*library), Zone::Left);
    dock->registerPanel("source", "Source Monitor", std::make_unique<NonOwningHost>(*sourceMonitor), Zone::CenterTab);
    dock->registerPanel("program", "Central Viewer", std::make_unique<NonOwningHost>(*monitor), Zone::CenterTab);
    dock->registerPanel("timeline", "Timeline", std::make_unique<NonOwningHost>(*timeline), Zone::Bottom);
    dock->registerPanel("track-inspector", "Track Inspector", std::make_unique<NonOwningHost>(*trackInspector), Zone::Right);
    dock->registerPanel("transitions","Transitions",std::make_unique<NonOwningHost>(*transitionPanel),Zone::Right);
    dock->registerPanel("voice","Voice",std::make_unique<NonOwningHost>(*voicePanel),Zone::Right);
    dock->registerPanel("effects", "Effects", std::make_unique<NonOwningHost>(*effectsPanel), Zone::Right);
    dock->registerPanel("inspector", "Inspector", std::make_unique<NonOwningHost>(*inspector), Zone::Right);
    dock->registerPanel("engineer", "Virtual Engineer", std::make_unique<NonOwningHost>(*chat), Zone::Right);
    dock->registerPanel("assistants", "AI Assistants", std::make_unique<NonOwningHost>(assistants.host()), Zone::Right);
    dock->registerPanel("cards", "Cards", std::make_unique<NonOwningHost>(*cards), Zone::Right);
    dock->activatePanel("program");
    dock->activatePanel("inspector");
    addAndMakeVisible(*dock);

    {
        juce::String layoutErr;
        const auto savedLayout = creation::services::SuiteVfsJsonStore::loadJson(kMovieLayoutEntry, layoutErr);
        if (savedLayout.isObject())
            dock->applyLayout(savedLayout);
    }

    document.changed = [this] { changed(); };

    // Ensure an active VFS project is open or created
    {
        juce::String projErr;
        auto projects = creation::assets::ProjectContainerService::listProjects(settings, projErr);
        bool opened = false;
        for (const auto& summary : projects)
        {
            if (creation::assets::ProjectWorkspaceService::openProject(settings, summary.projectId, session, projErr))
            {
                try
                {
                    movie::Sequence loaded;
                    juce::StringArray warnings;
                    movie::loadProjectSequence(session, loaded, warnings);
                    document.replace(std::move(loaded), true);
                    if (!warnings.isEmpty()) lastStatus = warnings.joinIntoString("; ");
                    opened = true;
                    break;
                }
                catch (const std::exception& e) { lastStatus = e.what(); }
            }
        }
        if (! opened)
        {
            if (creation::assets::ProjectWorkspaceService::createProject(
                    settings, creation::assets::SuiteAppDomain::movie,
                    "Untitled Movie", "0.0.1", "0.0.1", session, projErr))
            {
                movie::Sequence fresh;
                fresh.projectId = session.getProjectId();
                fresh.name = "Untitled Movie";
                document.replace(std::move(fresh), true);
            }
            else if (projErr.isNotEmpty())
            {
                lastStatus = "Project init note: " + projErr;
            }
        }
    }

    registerCommands();
    engineer.setProjectId(session.isValid() ? session.getProjectId() : juce::String());
    cards->refresh();

    juce::String apiErr;
    if (! api.start(apiErr))
        lastStatus = "Agent API did not start: " + apiErr;
    else if (lastStatus.isEmpty())
        lastStatus = "Ready (FFmpeg " + movie::codecVersion() + ", API port " + juce::String(api.getPort()) + ")";

    changed();
    setSize(1520, 940);
    startTimerHz(30);
#if JUCE_DEBUG
    const auto arguments=juce::StringArray::fromTokens(juce::JUCEApplication::getCommandLineParameters(),true);
    const int testArgument=arguments.indexOf("--track-ui-check");
    if(testArgument>=0 && testArgument+1<arguments.size())
        trackUiCheck=std::make_unique<TrackUiCheck>(*this,juce::File(arguments[testArgument+1].unquoted()),
            testArgument+2<arguments.size()?juce::File(arguments[testArgument+2].unquoted()):juce::File(),arguments.contains("--effects-ui-check") || arguments.contains("--automation-ui-check") || arguments.contains("--transitions-ui-check"),arguments.contains("--automation-ui-check") || arguments.contains("--transitions-ui-check"),arguments.contains("--transitions-ui-check"));
    const int recordingArgument=arguments.indexOf("--recording-ui-check");
    if(recordingArgument>=0 && recordingArgument+3<arguments.size())
        trackUiCheck=std::make_unique<TrackUiCheck>(*this,juce::File(arguments[recordingArgument+1].unquoted()),juce::File(arguments[recordingArgument+2].unquoted()),false,false,false,false,juce::File(arguments[recordingArgument+3].unquoted()),false,true);
    const int deviceArgument=arguments.indexOf("--device-ui-check");
    if(deviceArgument>=0 && deviceArgument+2<arguments.size())
        trackUiCheck=std::make_unique<TrackUiCheck>(*this,juce::File(arguments[deviceArgument+1].unquoted()),juce::File(arguments[deviceArgument+2].unquoted()),false,false,false,false,juce::File(),true);
    const int captureArgument=arguments.indexOf("--capture-ui-check");
    if(captureArgument>=0 && captureArgument+3<arguments.size())
        trackUiCheck=std::make_unique<TrackUiCheck>(*this,juce::File(arguments[captureArgument+1].unquoted()),juce::File(arguments[captureArgument+2].unquoted()),false,false,false,true,juce::File(arguments[captureArgument+3].unquoted()));
#endif
}

MainComponent::~MainComponent()
{
    playback.setCaptureMonitor(nullptr);
#if JUCE_DEBUG
    trackUiCheck.reset();
#endif
    closing = true;
    stopTimer();
    phonePairingWindow.reset();
    api.stop();
    engineer.cancel();
    if (job)
        job->cancel = true;
    if (worker.joinable())
        worker.join();
    if (dock)
    {
        juce::String layoutErr;
        creation::services::SuiteVfsJsonStore::saveJson(kMovieLayoutEntry, dock->captureLayout(), layoutErr);
    }
    setLookAndFeel(nullptr);
}

void MainComponent::paint(juce::Graphics& g)
{
    g.fillAll(creation_movie::branding::backgroundColour());
}

void MainComponent::resized()
{
    auto area = getLocalBounds();
    header.setBounds(area.removeFromTop(CreationSuiteHeaderBar::preferredHeight));

    auto topBar = area.removeFromTop(30);
    menu.setBounds(topBar.removeFromLeft(300));
    split.setBounds(topBar.removeFromLeft(66).reduced(2));
    title.setBounds(topBar.removeFromLeft(66).reduced(2));
    fit.setBounds(topBar.removeFromLeft(90).reduced(2));
    pairPhone.setBounds(topBar.removeFromLeft(100).reduced(2));
    cancelJob.setBounds(topBar.removeFromLeft(86).reduced(2));
    zoom.setBounds(topBar.removeFromLeft(130).reduced(4));
    timecode.setBounds(topBar.removeFromLeft(130).reduced(4, 0));
    status.setBounds(topBar.reduced(6, 0));

    auto phoneBar=area.removeFromBottom(28);
    disconnectPhoneButton.setBounds(phoneBar.removeFromRight(150).reduced(2));
    phoneStatus.setBounds(phoneBar.reduced(6,0));
    if (dock)
        dock->setBounds(area);
}

bool MainComponent::keyPressed(const juce::KeyPress& key)
{
    if(selectedTransition.isNotEmpty() && key.getKeyCode()==juce::KeyPress::deleteKey){runUi("movie.transition.remove",movie::object({{"transitionId",selectedTransition}}));return true;}
    if(key.getKeyCode()==juce::KeyPress::F2Key){renameTrack();return true;}
    if(key.getModifiers().isAltDown() && (key.getKeyCode()==juce::KeyPress::upKey || key.getKeyCode()==juce::KeyPress::downKey))
    {
        const int index=document.sequence.findTrack(selectedTrack);
        const int dest=index+(key.getKeyCode()==juce::KeyPress::upKey?-1:1);
        if(index>=0 && dest>=0 && dest<(int)document.sequence.tracks.size())
            runUi("movie.track.reorder",movie::object({{"trackId",selectedTrack},{"order",dest}}));
        return true;
    }
    if (key == juce::KeyPress::spaceKey)
    {
        runUi(playback.playing() ? "movie.transport.pause" : "movie.transport.play");
        return true;
    }
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 'z' || key.getKeyCode() == 'Z'))
    {
        runUi(key.getModifiers().isShiftDown() ? "movie.timeline.redo" : "movie.timeline.undo");
        return true;
    }
    if (key.getModifiers().isCommandDown() && (key.getKeyCode() == 's' || key.getKeyCode() == 'S'))
    {
        runUi("movie.project.save");
        return true;
    }
    return false;
}

void MainComponent::requestQuit()
{
    if(recording.active()){quitAfterRecording=true;recording.stop();warn("Finalizing recordings before closing Movie.");return;}
    if (job && job->status == "running")
    {
        warn("A background job is still running. Wait for completion, or cancel it before closing.");
        return;
    }
    if (document.dirty)
    {
        quitAfterSave = true;
        const auto result = execute("movie.project.save", movie::object({}));
        if (! result.ok)
        {
            quitAfterSave = false;
            warn("Movie remains open: " + result.message);
        }
        return;
    }
    juce::JUCEApplication::getInstance()->quit();
}

MainComponent::Result MainComponent::startJob(const juce::String& type,
                                              std::function<juce::var(Job&)> work,
                                              std::function<void(const juce::var&)> completed)
{
    if (job && job->status == "running")
        return Result::failure("job_busy", "A background media job (" + job->type + ") is already running.",
                               "Wait for the active job to complete or cancel it with movie.job.cancel.");

    if (worker.joinable())
        worker.join();

    auto active = std::make_shared<Job>();
    active->id = juce::Uuid().toString();
    active->type = type;
    active->projectId = session.isValid() ? session.getProjectId() : juce::String();
    active->status = "running";
    job = active;
    refresh();

    const juce::Component::SafePointer<MainComponent> safe(this);
    worker = std::thread([safe, active, work = std::move(work), completed = std::move(completed)]
    {
        juce::var out;
        juce::String error;
        try
        {
            out = work(*active);
        }
        catch (const std::exception& e)
        {
            error = e.what();
        }
        catch (...) { error = "Unexpected background job failure."; }
        // Apply the result first, then publish completion. No worker reads UI state
        // or writes strings/vars concurrently with the API and UI timers.
        juce::MessageManager::callAsync([safe, active, out, error, completed]() mutable
        {
            if (! safe || safe->closing || safe->job != active)
                return;
            if (error.isEmpty())
            {
                try { if (completed) completed(out); }
                catch (const std::exception& e) { error = e.what(); }
                catch (...) { error = "Could not apply the background result."; }
            }
            active->result = out;
            active->error = error;
            if (error.isNotEmpty())
            {
                active->status = active->cancel.load() ? "cancelled" : "failed";
                safe->quitAfterSave = false;
                safe->afterSave = {};
                safe->lastStatus = error;
            }
            else
            {
                // A cancellation that arrives after the operation committed does
                // not turn a successful write into a falsely reported cancellation.
                active->status = "completed";
                active->progress = 1.0;
                safe->lastStatus = "Completed " + active->type + " job.";
                if (out["warnings"].toString().isNotEmpty()) safe->lastStatus += " " + out["warnings"].toString();
            }
            safe->refresh();
            if (error.isEmpty() && active->type == "save")
            {
                if (safe->quitAfterSave)
                {
                    safe->quitAfterSave = false;
                    juce::JUCEApplication::getInstance()->quit();
                }
                else if (safe->afterSave)
                {
                    auto next = std::move(safe->afterSave);
                    safe->afterSave = {};
                    next();
                }
            }
        });
    });

    return Result::success(
        movie::object({
            { "jobId", active->id },
            { "type", active->type },
            { "status", "scheduled" }
        }),
        { "Scheduled background " + type + " job " + active->id });
}

MainComponent::Result MainComponent::execute(const juce::String& name, const juce::var& a)
{
#if JUCE_DEBUG
    if(name=="movie.debug.viewer.image")
    {
        if(!monitor || monitor->getWidth()<1 || monitor->getHeight()<1)
            return Result::failure("viewer_hidden","Open Central Viewer before taking its validation snapshot.");
        const double scale=std::min({1.0,1280.0/monitor->getWidth(),720.0/monitor->getHeight()});
        const auto image=monitor->createComponentSnapshot(monitor->getLocalBounds(),false,(float)scale);
        juce::MemoryOutputStream png;
        if(!juce::PNGImageFormat().writeImageToStream(image,png))return Result::failure("snapshot_failed","Could not render Central Viewer.");
        return Result::success(movie::object({{"png",juce::Base64::toBase64(png.getData(),png.getDataSize())},
            {"width",image.getWidth()},{"height",image.getHeight()},{"showing",monitor->isShowing()}}));
    }
#endif
    if(name.startsWith("movie.voice."))return executeVoice(name,a);
    if(name=="movie.capture.monitor.status")return Result::success(captureViewerStatus());
    if(name=="movie.capture.monitor")
    {
        const auto id=a["trackId"].toString();const int index=document.sequence.findTrack(id);
        if(id.isNotEmpty() && (index<0 || !movie::isCaptureInput(document.sequence.tracks[(size_t)index])))
            return Result::failure("unknown_input","Choose a capture track, or an empty trackId for timeline review.");
        monitorCaptureInput(id);return Result::success(captureViewerStatus());
    }
    if (name == "movie.state.get")
        return Result::success(state());
    if (name == "movie.jobs.get")
        return Result::success(jobs());
    if(name=="movie.recording.readiness")return Result::success(recording.readiness(document.sequence));
    if(name=="movie.recording.status" || name=="movie.recording.results")return Result::success(recording.status());
    if(name=="movie.recording.start")
    {if(job->status=="running")return Result::failure("job_busy","Wait for the project/media job before recording.");const double startPosition=a.getProperty("position",playback.position());const auto error=recording.start(document.sequence,startPosition);if(error.isNotEmpty())return Result::failure("recording_rejected",error);recordingStart=startPosition;playback.play(false);return Result::success(recording.status());}
    if(name=="movie.recording.stop"){recording.stop();return Result::success(recording.status());}
    if(name=="movie.recording.recover")
    {
        if(recording.active())return Result::failure("recording_active","Stop the current take before recovery.");const auto id=a["takeId"].toString();if(id.length()<16 || !id.containsOnly("abcdefABCDEF0123456789-"))return Result::failure("invalid_take","Supply a valid take ID.");const auto target=session;
        return startJob("recover-recording",[target,id](Job&)->juce::var{juce::MemoryBlock data;if(!target.readEntry("Project/Capture/"+id+".json",data))throw std::runtime_error("Take journal is unavailable.");return juce::JSON::parse(data.toString());},[this](const juce::var& result){publishRecording(result);});
    }
    if(name=="movie.webcam.status")return Result::success(visualCapture.webcamStatus());
    if(name=="movie.webcam.stop"){visualCapture.stopWebcam();return Result::success(visualCapture.webcamStatus());}
    if(name=="movie.webcam.invite"){
        if(recording.active())return Result::failure("recording_active","Stop recording before replacing the WebCam connection.");
        try{return Result::success(visualCapture.webcamInvite(a["address"].toString(),(int)a.getProperty("port",8765)));}
        catch(const std::exception& e){return Result::failure("webcam_pairing",e.what());}
    }
    if(name=="movie.capture.sources"){juce::Array<juce::var> list;for(const auto& source:visualCapture.sources())list.add(source.toJson());return Result::success(list);}
    if(name=="movie.capture.status")return Result::success(visualCapture.status());
    if(name=="movie.transition.catalog")return Result::success(movie::transitionCatalog());
    if(name=="movie.transition.list"){juce::Array<juce::var> list;for(const auto& tr:document.sequence.transitions)list.add(tr.toJson());return Result::success(list);}
    if(name=="movie.transition.get")
    {for(const auto& tr:document.sequence.transitions)if(tr.id==a["transitionId"].toString())return Result::success(tr.toJson());return Result::failure("unknown_transition","Unknown transition identity.");}
    if(name=="movie.transition.validate")
    {auto draft=document.sequence;juce::String error;if(!movie::editTransition(draft,a["transitionId"].toString().isEmpty()?"create":"update",a,error))return Result::failure("invalid_transition",error);return Result::success(movie::object({{"valid",true}}));}
    if(name.startsWith("movie.transition."))
    {
        juce::String error;if(!document.edit(name.fromFirstOccurrenceOf("movie.",false,false),a,error))return Result::failure("edit_rejected",error);
        if(name.endsWith("create"))return Result::success(document.sequence.transitions.back().toJson());
        for(const auto& tr:document.sequence.transitions)if(tr.id==a["transitionId"].toString())return Result::success(tr.toJson());
        return Result::success(movie::object({{"removed",true}}));
    }
    if(name=="movie.effects.catalog")return Result::success(movie::effectsCatalogJson());
    if (name == "movie.track.list")
        return Result::success(document.sequence.toJson()["tracks"]);
    if (name == "movie.track.get")
    {
        const int index=document.sequence.findTrack(a["trackId"].toString());
        if(index<0) return Result::failure("unknown_track","Unknown track identity.");
        return Result::success(document.sequence.tracks[(size_t)index].toJson());
    }
    if (name == "movie.app.close")
    {
        if (job && job->status == "running")
            return Result::failure("job_busy", "Wait for the current job or cancel it before closing.");
        requestQuit();
        return Result::success(movie::object({ { "savePending", quitAfterSave } }));
    }
    if (name == "movie.job.cancel")
    {
        if (job && job->status == "running")
        {
            job->cancel = true;
            lastStatus = "Cancelling " + job->type + " job...";
            refresh();
            return Result::success(jobs(), { "Signalled cancellation for job " + job->id });
        }
        return Result::success(jobs());
    }

    if(recording.active() && ((name.startsWith("movie.track.") && name!="movie.track.preferences")
        || name=="movie.capture.add" || name=="movie.timeline.undo" || name=="movie.timeline.redo"))
        return Result::failure("recording_active","Finalize this take before changing recording inputs. Central viewer monitoring remains available.");
    const bool transport = name.startsWith("movie.transport.") || name == "movie.select";
    if (job && job->status == "running" && ! transport)
        return Result::failure("job_busy", "Wait for the background job to finish or cancel it. Transport and state inspection remain available.");
    if((name=="movie.project.new" || name=="movie.project.open") && recording.active())return Result::failure("recording_active","Stop and finalize recording before changing projects.");
    if ((name == "movie.project.new" || name == "movie.project.open") && document.dirty
        && ! static_cast<bool>(a.getProperty("discardChanges", false)))
        return Result::failure("unsaved_changes", "Save the current project first, or explicitly set discardChanges to true.");

    if (name == "movie.project.new" || name == "movie.project.open")
    {
        const bool create = name == "movie.project.new";
        auto nextSession = std::make_shared<creation::assets::ProjectSession>();
        auto nextSequence = std::make_shared<movie::Sequence>();
        auto mediaWarnings = std::make_shared<juce::StringArray>();
        const auto config = settings;
        if (create)
        {
            nextSequence->name = a.getProperty("name", "Untitled Movie").toString().trim();
            if (nextSequence->name.isEmpty())
                return Result::failure("invalid_name", "Project name cannot be empty.");
            if (a.hasProperty("width")) nextSequence->width = (int)a["width"];
            if (a.hasProperty("height")) nextSequence->height = (int)a["height"];
            if (a.hasProperty("fpsNum")) nextSequence->fpsNum = (int)a["fpsNum"];
            if (a.hasProperty("fpsDen")) nextSequence->fpsDen = (int)a["fpsDen"];
            movie::Sequence checked;
            juce::String validation;
            if (!movie::Sequence::fromJson(nextSequence->toJson(), checked, validation))
                return Result::failure("invalid_sequence", validation);
        }
        else if (a["projectId"].toString().trim().isEmpty())
            return Result::failure("missing_project_id", "projectId is required.");
        playback.play(false);
        sourcePlayback.play(false);
        return startJob(create ? "new" : "open",
            [create, config, a, nextSession, nextSequence, mediaWarnings](Job& j)
            {
                juce::String error;
                if (j.cancel.load()) throw std::runtime_error("Project operation cancelled.");
                if (create)
                {
                    if (!creation::assets::ProjectWorkspaceService::createProject(config,
                            creation::assets::SuiteAppDomain::movie, nextSequence->name,
                            "0.0.1", "0.0.1", *nextSession, error))
                        throw std::runtime_error(error.toStdString());
                    nextSequence->projectId = nextSession->getProjectId();
                    const auto json = juce::JSON::toString(nextSequence->toJson());
                    if (!nextSession->writeEntry(kMovieStateEntry, juce::MemoryBlock(json.toRawUTF8(), json.getNumBytesAsUTF8())))
                        throw std::runtime_error(nextSession->getLastWriteError().toStdString());
                    if (!nextSession->commit(error)) throw std::runtime_error(error.toStdString());
                }
                else
                {
                    if (!creation::assets::ProjectWorkspaceService::openProject(config, a["projectId"].toString(), *nextSession, error))
                        throw std::runtime_error(error.toStdString());
                    movie::loadProjectSequence(*nextSession, *nextSequence, *mediaWarnings, &j.cancel);
                    if (j.cancel.load()) throw std::runtime_error("Opening project cancelled.");
                }
                return movie::object({{"projectId",nextSession->getProjectId()},{"name",nextSequence->name},
                                      {"warnings",mediaWarnings->joinIntoString("; ")}});
            },
            [this, nextSession, nextSequence, mediaWarnings](const juce::var&)
            {
                // The current session is replaced only after the new one is valid.
                session = *nextSession;
                selectedClip = {}; selectedMedia = {}; selectedMediaVersion = {};
                document.replace(*nextSequence, true);
                playback.seek(0);
                sourcePlayback.setSequence(movie::Sequence{});
                engineer.setProjectId(session.getProjectId());
                cards->refresh();
                if (!mediaWarnings->isEmpty()) lastStatus = mediaWarnings->joinIntoString("; ");
            });
    }

    if (name == "movie.project.save")
    {
        if (!session.isValid())
            return Result::failure("no_project", "No active VFS project session.");
        auto snapshot = document.sequence;
        auto target = session;
        return startJob("save", [snapshot, target](Job& j) mutable
            {
                if (j.cancel.load()) throw std::runtime_error("Save cancelled before writing.");
                juce::String error;
                if (!movie::registerSequenceMedia(target, snapshot, error)) throw std::runtime_error(error.toStdString());
                const auto json = juce::JSON::toString(snapshot.toJson());
                if (!target.writeEntry(kMovieStateEntry, juce::MemoryBlock(json.toRawUTF8(), json.getNumBytesAsUTF8())))
                    throw std::runtime_error(target.getLastWriteError().toStdString());
                if (!target.commit(error)) throw std::runtime_error(error.toStdString());
                return movie::object({{"projectId",target.getProjectId()}});
            },
            [this, snapshot](const juce::var&)
            {
                if (session.getProjectId() != snapshot.projectId)
                    throw std::runtime_error("Save completed for a different project; current edits remain unsaved.");
                if (juce::JSON::toString(document.sequence.toJson()) != juce::JSON::toString(snapshot.toJson()))
                    throw std::runtime_error("The saved snapshot is older than the current edits. Movie remains open; save again.");
                document.dirty = false;
                for (auto& media : document.sequence.media) media.catalogued = true;
            });
    }

    if (name == "movie.media.refresh")
    {
        if (!session.isValid()) return Result::failure("no_project", "Open a shared project first.");
        auto resolved = std::make_shared<movie::Sequence>(document.sequence);
        auto target = std::make_shared<creation::assets::ProjectSession>(session);
        return startJob("refresh-media", [resolved, target](Job& j)
            {
                juce::String error;
                if (!target->refreshManifest(error)) throw std::runtime_error(error.toStdString());
                const auto warnings = movie::resolveProjectMedia(*target, *resolved, &j.cancel);
                return movie::object({{"mediaCount", (int)resolved->media.size()}, {"warnings", warnings.joinIntoString("; ")}});
            }, [this, resolved, target](const juce::var& result)
            {
                session = *target;
                document.sequence.media = resolved->media;
                changed();
                if (result["warnings"].toString().isNotEmpty()) lastStatus = result["warnings"].toString();
            });
    }

    if (name == "movie.media.import")
    {
        if (! session.isValid())
            return Result::failure("no_project", "Create or open a project before importing media.");

        const juce::File file(a["path"].toString());
        if (! file.existsAsFile())
            return Result::failure("file_not_found", "Media file does not exist: " + file.getFullPathName());

        const juce::String projId = session.getProjectId();
        const juce::String mediaId = juce::Uuid().toString();
        const juce::String safeName = file.getFileName().replaceCharacter('\\', '_').replaceCharacter('/', '_');
        const juce::String logicalPath = "Media/" + mediaId + "_" + safeName;

        return startJob("import",
            [file, projId, mediaId, logicalPath](Job& j) -> juce::var
            {
                // 1. Probe external file first
                auto fileStream = file.createInputStream();
                if (! fileStream)
                    throw std::runtime_error("Cannot read source file: " + file.getFullPathName().toStdString());
                movie::MediaReader fileProbe(std::move(fileStream), file.getFileName(), movie::MediaReader::Kind::probe, &j.cancel);

                // 2. Upload directly into VFS container without compression overhead for media streams
                creation::suite::SuiteSettingsStore store;
                juce::String err;
                creation::assets::ProjectSession workerSession;
                if (! creation::assets::ProjectSession::open(store.load(err), projId, workerSession, err))
                    throw std::runtime_error(("Could not open VFS project for import: " + err).toStdString());

                if (! workerSession.writeEntryFromFile(logicalPath, file, err, 0,
                        [&j](double p) { j.progress = p * 0.85; return ! j.cancel.load(); }))
                {
                    throw std::runtime_error((err.isNotEmpty() ? err : "VFS media upload failed.").toStdString());
                }

                // 3. Verify VFS stream demuxing directly through custom AVIO
                auto vfsStream = creation::assets::openVfsEntryStream(projId, logicalPath);
                movie::MediaReader vfsProbe(std::move(vfsStream), file.getFileName(), movie::MediaReader::Kind::probe, &j.cancel);
                movie::Media media{mediaId, mediaId, file.getFileName(), logicalPath, vfsProbe.info()};
                auto asset = movie::describeProjectMedia(media);
                asset.fileSizeBytes = file.getSize();
                asset.externalSourcePath = file.getFullPathName();
                asset.sourceTool = "Media import";
                workerSession.upsertAssetDescriptor(asset);
                if (!workerSession.commit(err)) throw std::runtime_error(err.toStdString());
                j.progress = 1.0;

                return movie::object({
                    { "id", mediaId },
                    { "versionId", mediaId },
                    { "name", file.getFileName() },
                    { "path", logicalPath },
                    { "info", vfsProbe.info().toJson() }
                });
            },
            [this, projId](const juce::var& res)
            {
                if (session.getProjectId() != projId || document.sequence.projectId != projId)
                    throw std::runtime_error("Import belongs to a different project; it was not applied here.");
                movie::Media m;
                m.id = res["id"].toString();
                m.versionId = res["versionId"].toString();
                m.name = res["name"].toString();
                m.path = res["path"].toString();
                m.info = movie::MediaInfo::fromJson(res["info"]);
                m.catalogued = true;

                auto next = document.sequence;
                next.media.push_back(m);
                document.restore(next.toJson());
                selectMedia(m.id);
            });
    }

    if(name=="movie.capture.add")
    {
        const auto id=a["sourceId"].toString();
        for(const auto& track:document.sequence.tracks)if(movie::isCaptureInput(track) && track.source["identity"].toString()==id)
        {monitorCaptureInput(track.id);return Result::success(track.toJson());}
        for(const auto& source:visualCapture.sources())if(source.id==id)
        {
            if(source.kind!="camera" && source.kind!="microphone" && source.kind!="display" && source.kind!="window")
                return Result::failure("unsupported_input","This source cannot be recorded.");
            auto format=a["settings"].isObject()?a["settings"].clone():movie::object({});
            if(!a["settings"].isObject() && !source.formats.isEmpty())
            {
                double best=1.0e30;
                for(const auto& candidate:source.formats)
                {
                    const auto fps=(double)candidate["fpsNum"]/std::max(1,(int)candidate["fpsDen"]);
                    const double score=source.kind=="microphone"
                        ?std::abs((int)candidate["sampleRate"]-48000)/48000.0+std::abs((int)candidate["channels"]-2)
                        :std::abs((double)candidate["width"]*(int)candidate["height"]-1280.0*720)/(1280.0*720)+std::abs(fps-30)/30;
                    if(score<best){best=score;format=candidate.clone();}
                }
            }
            const auto error=visualCapture.validate(source.id,source.kind,format);
            if(error.isNotEmpty())return Result::failure("unavailable_source",error);
            juce::String problem;
            if(!document.edit("track.create",movie::object({{"type",source.kind=="microphone"?"audio":"video"},
                {"name",source.name.substring(0,256)},{"source",movie::object({{"category",source.kind},{"identity",source.id},{"settings",format}})}}),problem))
                return Result::failure("invalid_input",problem);
            const auto track=document.sequence.tracks.back();monitorCaptureInput(track.id);
            return Result::success(track.toJson());
        }
        return Result::failure("unavailable_source","Refresh inputs and select an available source.");
    }

    if(name.startsWith("movie.automation.") || name.startsWith("movie.effect."))
    {
        juce::String error;
        if(!document.edit(name.fromFirstOccurrenceOf("movie.",false,false),a,error))return Result::failure("edit_rejected",error);
        return Result::success(state());
    }
    if(name.startsWith("movie.track."))
    {
        if(name=="movie.track.source")
        {
            const auto category=a["source"]["category"].toString(),id=a["source"]["identity"].toString();
            if(category=="display" || category=="window" || category=="camera" || category=="microphone")
            {
                const auto error=visualCapture.validate(id,category,a["source"]["settings"]);
                if(error.isNotEmpty())return Result::failure("unavailable_source",error);
            }
        }
        juce::String error;
        if(!document.edit(name.fromFirstOccurrenceOf("movie.",false,false),a,error))
            return Result::failure("edit_rejected",error);
        return Result::success(state());
    }

    if (name == "movie.timeline.place" || name == "movie.timeline.title"
        || name == "movie.timeline.split" || name == "movie.timeline.trim"
        || name == "movie.timeline.move" || name == "movie.timeline.remove"
        || name == "movie.timeline.levels")
    {
        const juce::String shortCmd = name.fromLastOccurrenceOf(".", false, false);
        juce::var args = a;
        if (shortCmd != "place" && shortCmd != "title" && args["clipId"].toString().isEmpty() && selectedClip.isNotEmpty())
        {
            auto* cloned = new juce::DynamicObject();
            if (auto* existing = a.getDynamicObject())
                cloned->getProperties() = existing->getProperties();
            cloned->setProperty("clipId", selectedClip);
            if (shortCmd == "split" && ! movie::finiteNumber(cloned->getProperty("time")))
                cloned->setProperty("time", playback.position());
            args = juce::var(cloned);
        }

        juce::String err;
        if (! document.edit(shortCmd, args, err))
            return Result::failure("edit_rejected", err);

        if (! document.sequence.clips.empty() && document.sequence.findClip(selectedClip) < 0)
            selectedClip = document.sequence.clips.back().id;
        changed();
        return Result::success(state(), { "Applied timeline " + shortCmd });
    }

    if (name == "movie.timeline.undo")
    {
        if (! document.undo.canUndo())
            return Result::failure("nothing_to_undo", "There is no timeline action to undo.");
        document.undo.undo();
        changed();
        return Result::success(state(), { "Undid timeline edit" });
    }

    if (name == "movie.timeline.redo")
    {
        if (! document.undo.canRedo())
            return Result::failure("nothing_to_redo", "There is no timeline action to redo.");
        document.undo.redo();
        changed();
        return Result::success(state(), { "Redid timeline edit" });
    }

    if (name == "movie.transport.play")
    {
        if(monitoredCaptureTrack.isNotEmpty() && !recording.active())monitorCaptureInput({});   // play the edited timeline, not the live input
        playback.play(true);
        refresh();
        return Result::success(state(), { "Started playback" });
    }
    if (name == "movie.transport.pause")
    {
        playback.play(false);
        refresh();
        return Result::success(state(), { "Paused playback" });
    }
    if (name == "movie.transport.stop")
    {
        playback.play(false);
        playback.seek(0.0);
        refresh();
        return Result::success(state(), { "Stopped playback" });
    }
    if (name == "movie.transport.seek")
    {
        if (! movie::finiteNumber(a["time"]))
            return Result::failure("invalid_time", "A finite 'time' in seconds is required.");
        playback.seek((double) a["time"]);
        refresh();
        return Result::success(state(), { "Seeked playhead" });
    }
    if (name == "movie.transport.step")
    {
        const int frames = (int) a.getProperty("frames", 1);
        playback.play(false);
        playback.seek(document.sequence.snap(playback.position() + frames * document.sequence.frameSeconds()));
        refresh();
        return Result::success(state(), { "Stepped playhead" });
    }

    if (name == "movie.select")
    {
        if(a["trackId"].toString().isNotEmpty())selectTrack(a["trackId"].toString(),false);
        if (a["clipId"].toString().isNotEmpty())
            selectClip(a["clipId"].toString());
        if (a["assetId"].toString().isNotEmpty())
            selectMedia(a["assetId"].toString(), a["versionId"].toString());
        return Result::success(state());
    }

    if (name == "movie.export")
    {
        if (document.sequence.duration() <= 0.0)
            return Result::failure("empty_timeline", "Cannot export an empty timeline.");

        movie::ExportOptions opts;
        opts.destination = juce::File(a["path"].toString());
        opts.preset = a.getProperty("preset", "mp4").toString();
        opts.width = (int) a.getProperty("width", 0);
        opts.height = (int) a.getProperty("height", 0);
        opts.overwrite = (bool) a.getProperty("overwrite", false);
        juce::String rangeError;
        if (! resolveRenderRange(a.getProperty("range", "entire").toString(), a.getProperty("start", juce::var()), a.getProperty("end", juce::var()),
                                 document.sequence, opts.start, opts.end, rangeError))
            return Result::failure("invalid_range", rangeError);
        const auto rangeInfo = movie::object({ { "range", a.getProperty("range", "entire").toString().isEmpty() ? juce::String("entire") : a.getProperty("range", "entire").toString() },
                                               { "start", opts.start }, { "end", opts.end }, { "duration", opts.end - opts.start },
                                               { "frames", (juce::int64) std::llround((opts.end - opts.start) / document.sequence.frameSeconds()) },
                                               { "startTimecode", formatTimecode(opts.start, document.sequence.fpsNum, document.sequence.fpsDen) },
                                               { "endTimecode", formatTimecode(opts.end, document.sequence.fpsNum, document.sequence.fpsDen) } });

        if (opts.destination.getFullPathName().trim().isEmpty())
            return Result::failure("invalid_destination", "Export destination path is required.");
        if (! opts.destination.getParentDirectory().isDirectory())
            return Result::failure("missing_folder", "Export destination directory does not exist.");
        if (opts.destination.exists() && ! opts.overwrite)
            return Result::failure("destination_exists", "Destination file already exists and overwrite is false.");

        const auto seqSnapshot = document.sequence;
        auto started = startJob("export",
            [seqSnapshot, opts, rangeInfo](Job& j) -> juce::var
            {
                movie::exportSequence(seqSnapshot, opts, j.cancel, [&j](double p) { j.progress = p; });
                auto verifyStream = opts.destination.createInputStream();
                if (! verifyStream)
                    throw std::runtime_error("Exported file could not be reopened for verification.");
                movie::MediaReader verifyProbe(std::move(verifyStream), opts.destination.getFileName(),
                                               movie::MediaReader::Kind::probe, &j.cancel);
                return movie::object({
                    { "path", opts.destination.getFullPathName() },
                    { "preset", opts.preset },
                    { "bytes", (juce::int64) opts.destination.getSize() },
                    { "range", rangeInfo },
                    { "info", verifyProbe.info().toJson() }
                });
            });
        if (started.ok && job) { job->info = rangeInfo; refresh(); }
        return started;
    }

    return Result::failure("unknown_command", "Unknown Movie command: " + name);
}

void MainComponent::registerCommands()
{
    using creation::agent::Effect;
    using creation::agent::ToolDefinition;

    engineer.addStateDomain({
        "movie.sequence",
        [this] { return document.sequence.toJson(); },
        [this](const juce::var& v) { document.restore(v); }
    });

    engineer.appContext = [this](const juce::String&)
    {
        return "Project: " + document.sequence.name
             + " | Media: " + juce::String(document.sequence.media.size())
             + " | Clips: " + juce::String(document.sequence.clips.size())
             + " | Duration: " + juce::String(document.sequence.duration(), 2) + "s"
             + " | Playhead: " + juce::String(playback.position(), 2) + "s"
             + " | Job: " + (job ? (job->type + ":" + job->status) : "idle");
    };

    engineer.approver = [this](const creation::agent::ApprovalRequest& req, std::function<void(bool)> decide)
    {
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::QuestionIcon,
            "Confirm " + req.toolTitle,
            req.description + "\n\nArguments:\n" + req.arguments,
            "Allow", "Cancel", this,
            juce::ModalCallbackFunction::create([decide = std::move(decide)](int r) { decide(r == 1); }));
    };

    auto reg = [this](const juce::String& name, const juce::String& titleText, const juce::String& desc,
                      Effect eff, juce::var schema)
    {
        juce::String err;
        auto handler = [this, name](const juce::var& args, std::function<void(Result)> done)
        {
            done(execute(name, args));
        };
        engineer.addTool({ name, titleText, desc, schema, eff }, handler, err);
        api.addAppCommand(name, desc, schema, handler);
    };

    registerVoiceCommands(reg);
    reg("movie.state.get", "Get Movie State", "Returns sequence, transport, selection, and background job state.",
        Effect::read, schemaObj({}));
    reg("movie.media.refresh", "Refresh Shared Project Media", "Resolve compatible media from the shared project catalog without importing or duplicating it.", Effect::read, schemaObj({}));
    reg("movie.jobs.get", "Get Background Jobs", "Returns the current or most recent background media job status.",
        Effect::read, schemaObj({}));
    reg("movie.track.list", "List Tracks", "Returns tracks in display order.", Effect::read, schemaObj({}));
    for(const auto* action:{"readiness","status","results","start","stop","recover"})
        reg("movie.recording."+juce::String(action),"Recording "+juce::String(action),"Coordinated track-owned recording. Start/stop return immediately; poll status until finalized. Recovery republishes retained finalized assets idempotently.",
            juce::String(action)=="start" || juce::String(action)=="stop" || juce::String(action)=="recover"?Effect::write:Effect::read,
            schemaObj({{"position",movie::object({{"type","number"}})},{"takeId",movie::object({{"type","string"}})}}));
    reg("movie.capture.sources","Capture Sources","Current display/window/camera/microphone catalog with supported device formats. Assign a returned ID through movie.track.source on an existing compatible video/audio track.",Effect::read,schemaObj({}));
    reg("movie.capture.add","Add recording input","Adds a discovered input as its own enabled recording track and monitors it in the central viewer. Existing matching inputs are reused.",Effect::write,
        schemaObj({{"sourceId",movie::object({{"type","string"}})},{"settings",movie::object({{"type","object"}})}},{"sourceId"}));
    reg("movie.capture.monitor","Monitor capture input","Changes only the central viewer. Does not modify source configuration, take membership or recordings. Empty trackId selects timeline review.",Effect::read,
        schemaObj({{"trackId",movie::object({{"type","string"}})}},{"trackId"}));
    reg("movie.capture.monitor.status","Capture viewer status","Reports the central viewer selection, visible frame, source activity and recording participation.",Effect::read,schemaObj({}));
#if JUCE_DEBUG
    reg("movie.debug.viewer.image","Render viewer validation image","Debug-only bounded PNG of the actual Central Viewer component, including its input controls and rendered source.",Effect::read,schemaObj({}));
#endif
    reg("movie.webcam.invite","Pair Djehuti WebCam","Automatically discover active local networks and return a private one-use invitation (120 seconds). Address is an optional diagnostic override. Keep the invitation out of logs and project data.",Effect::external,schemaObj({{"address",movie::object({{"type","string"}})},{"port",movie::object({{"type","integer"}})}}));
    reg("movie.webcam.stop","Disconnect WebCam","Revoke invitation and release remote transport. Active remote recordings retain their usable prefix.",Effect::write,schemaObj({}));
    reg("movie.webcam.status","WebCam Status","Connection, timing readiness and receive activity; never returns invitation credentials.",Effect::read,schemaObj({}));
    reg("movie.capture.status","Capture Preview Status","Shared acquisition state, subscribers, active formats, frame/sample activity, source-clock timestamps and errors. Use movie.recording.status for recording sessions.",Effect::read,schemaObj({}));
    reg("movie.transition.catalog","Transition Catalog","Available transition types, defaults, units and ranges.",Effect::read,schemaObj({}));
    reg("movie.transition.list","List Transitions","All saved transition definitions.",Effect::read,schemaObj({}));
    auto transitionSchema=schemaObj({{"transitionId",movie::object({{"type","string"}})},{"trackId",movie::object({{"type","string"}})},
        {"outgoing",movie::object({{"type","string"}})},{"incoming",movie::object({{"type","string"}})},{"type",movie::object({{"type","string"}})},
        {"start",movie::object({{"type","number"}})},{"duration",movie::object({{"type","number"}})},{"curve",movie::object({{"type","string"}})},
        {"direction",movie::object({{"type","string"}})},{"softness",movie::object({{"type","number"}})},{"midpoint",movie::object({{"type","number"}})},{"tension",movie::object({{"type","number"}})}});
    for(const auto* op:{"get","validate","create","update","remove"})reg("movie.transition."+juce::String(op),"Transition "+juce::String(op),"Same-track clip transition; exact seconds; validates actual source handles without changing clips.",juce::String(op)=="get" || juce::String(op)=="validate"?Effect::read:Effect::write,transitionSchema);
    reg("movie.effects.catalog", "Effects Catalog", "Returns audio/video effect and stable parameter metadata, ranges, units, defaults and automation eligibility.",Effect::read,schemaObj({}));
    auto effectSchema=schemaObj({{"trackId",movie::object({{"type","string"}})},{"effectId",movie::object({{"type","string"}})},
        {"type",movie::object({{"type","string"}})},{"parameterId",movie::object({{"type","string"}})},
        {"value",movie::object({{"type",juce::Array<juce::var>{"number","boolean"}}})},{"order",movie::object({{"type","integer"}})},
        {"gestureId",movie::object({{"type","string"}})}},{"trackId"});
    for(const auto* action:{"add","remove","reorder","parameter","enabled","bypass"})
        reg("movie.effect."+juce::String(action),"Effect "+juce::String(action),"Undoable track effect operation using stable owner/effect/parameter identities.",Effect::write,effectSchema);
    auto automationSchema=schemaObj({{"laneId",movie::object({{"type","string"}})},{"trackId",movie::object({{"type","string"}})},
        {"effectId",movie::object({{"type","string"}})},{"parameterId",movie::object({{"type","string"}})},
        {"pointId",movie::object({{"type","string"}})},{"seconds",movie::object({{"type","number"}})},
        {"value",movie::object({{"type","number"}})},{"shape",movie::object({{"type","string"}})},{"tension",movie::object({{"type","number"}})},{"visible",movie::object({{"type","boolean"}})}});
    for(const auto* action:{"create","bind","point","removePoint","visible"})
        reg("movie.automation."+juce::String(action),"Automation "+juce::String(action),"Undoable effect automation. Keyframe values use the target parameter's units; storage remains normalized.",Effect::write,automationSchema);
    reg("movie.track.get", "Get Track", "Returns a track by stable identity.", Effect::read,
        schemaObj({{"trackId",movie::object({{"type","string"}})}},{"trackId"}));
    auto trackSchema=schemaObj({
        {"trackId",movie::object({{"type","string"}})}, {"name",movie::object({{"type","string"}})},
        {"type",movie::object({{"type","string"},{"enum",juce::var(juce::Array<juce::var>{"video","audio","image","effects","automation"})}})},
        {"order",movie::object({{"type","integer"}})}, {"enabled",movie::object({{"type","boolean"}})},
        {"removePlacements",movie::object({{"type","boolean"}})},
        {"source",movie::object({{"type",juce::var(juce::Array<juce::var>{"object","null"})}})},
        {"armed",movie::object({{"type","boolean"}})}, {"monitoring",movie::object({{"type","boolean"}})},
        {"height",movie::object({{"type","integer"}})}, {"automation",movie::object({{"type","object"}})}
    });
    for(const auto* operation:{"create","remove","rename","reorder","type","enabled","source","preferences","automation"})
        reg("movie.track."+juce::String(operation),"Track "+juce::String(operation),
            "Undoable track document operation. Every enabled capture input records independently; central viewer selection is independent. See docs/TRACK_DOCUMENT.md.",
            juce::String(operation)=="remove"?Effect::destructive:Effect::write,trackSchema);
    reg("movie.app.close", "Close Movie", "Closes Movie after saving dirty edits. Refuses while a job is active; a failed save keeps the app open and the document dirty.",
        Effect::external, schemaObj({}));
    reg("movie.job.cancel", "Cancel Background Job", "Requests cancellation of the active job. Inspect its terminal status: already committed writes remain completed.",
        Effect::write, schemaObj({}));

    reg("movie.project.new", "New Movie Project", "Creates a new VFS Movie project in a background job. Wait for job completion; unsaved edits require saving or explicit discardChanges.",
        Effect::destructive, schemaObj({
            { "name", movie::object({ { "type", "string" } }) },
            { "width", movie::object({ { "type", "integer" } }) },
            { "height", movie::object({ { "type", "integer" } }) },
            { "fpsNum", movie::object({ { "type", "integer" } }) },
            { "fpsDen", movie::object({ { "type", "integer" } }) },
            { "discardChanges", movie::object({ { "type", "boolean" } }) }
        }));
    reg("movie.project.open", "Open Shared Project", "Opens any Suite VFS project and resolves compatible catalog media. An absent Movie sequence starts an empty Movie edit. A failed open preserves the current document. Unsaved edits require saving or explicit discardChanges.",
        Effect::destructive, schemaObj({ { "projectId", movie::object({ { "type", "string" } }) },
            { "discardChanges", movie::object({ { "type", "boolean" } }) } }, { "projectId" }));
    reg("movie.project.save", "Save Movie Project", "Saves the sequence in a background job. Wait for movie.jobs.get to report completed; a failed save keeps the document dirty and the app open.",
        Effect::external, schemaObj({}));

    reg("movie.media.import", "Import Media File",
        "Schedules a background job to probe and import an external media file into the project VFS.",
        Effect::external, schemaObj({ { "path", movie::object({ { "type", "string" } }) } }, { "path" }));

    reg("movie.timeline.place", "Place Media on Timeline", "Places an imported media asset onto the sequence timeline.",
        Effect::write, schemaObj({
            { "assetId", movie::object({ { "type", "string" } }) },
            { "versionId", movie::object({ { "type", "string" } }) },
            { "start", movie::object({ { "type", "number" } }) },
            { "duration", movie::object({ { "type", "number" } }) },
            { "sourceIn", movie::object({ { "type", "number" } }) },
            { "track", movie::object({ { "type", "integer" } }) },
            { "trackId", movie::object({ { "type", "string" } }) }
        }, { "assetId" }));

    reg("movie.timeline.title", "Add Title Clip", "Adds a title overlay clip onto the timeline.",
        Effect::write, schemaObj({
            { "text", movie::object({ { "type", "string" } }) },
            { "start", movie::object({ { "type", "number" } }) },
            { "duration", movie::object({ { "type", "number" } }) },
            { "track", movie::object({ { "type", "integer" } }) },
            { "trackId", movie::object({ { "type", "string" } }) }
        }, { "text" }));

    reg("movie.timeline.split", "Split Timeline Clip",
        "Splits a timeline clip at the specified sequence time while preserving exact source media offsets.",
        Effect::write, schemaObj({
            { "clipId", movie::object({ { "type", "string" } }) },
            { "time", movie::object({ { "type", "number" } }) }
        }, { "clipId", "time" }));

    reg("movie.timeline.trim", "Trim Timeline Clip", "Updates a clip's sourceIn and duration.",
        Effect::write, schemaObj({
            { "clipId", movie::object({ { "type", "string" } }) },
            { "sourceIn", movie::object({ { "type", "number" } }) },
            { "duration", movie::object({ { "type", "number" } }) }
        }, { "clipId" }));

    reg("movie.timeline.move", "Move Timeline Clip", "Moves a clip to a new start time and/or track.",
        Effect::write, schemaObj({
            { "clipId", movie::object({ { "type", "string" } }) },
            { "start", movie::object({ { "type", "number" } }) },
            { "track", movie::object({ { "type", "integer" } }) },
            { "trackId", movie::object({ { "type", "string" } }) }
        }, { "clipId", "start" }));

    reg("movie.timeline.remove", "Remove Timeline Clip", "Removes a clip (with optional ripple delete).",
        Effect::destructive, schemaObj({
            { "clipId", movie::object({ { "type", "string" } }) },
            { "ripple", movie::object({ { "type", "boolean" } }) }
        }, { "clipId" }));

    reg("movie.timeline.levels", "Set Clip Gain and Opacity", "Adjusts audio gain (0..4) and video opacity (0..1).",
        Effect::write, schemaObj({
            { "clipId", movie::object({ { "type", "string" } }) },
            { "gain", movie::object({ { "type", "number" } }) },
            { "opacity", movie::object({ { "type", "number" } }) }
        }, { "clipId" }));

    reg("movie.timeline.undo", "Undo Timeline Edit", "Undoes the last timeline edit.", Effect::write, schemaObj({}));
    reg("movie.timeline.redo", "Redo Timeline Edit", "Redoes the last undone timeline edit.", Effect::write, schemaObj({}));

    reg("movie.transport.play", "Play Transport", "Starts synchronized sequence playback.", Effect::write, schemaObj({}));
    reg("movie.transport.pause", "Pause Transport", "Pauses sequence playback.", Effect::write, schemaObj({}));
    reg("movie.transport.stop", "Stop Transport", "Stops playback and rewinds to 0.", Effect::write, schemaObj({}));
    reg("movie.transport.seek", "Seek Transport", "Moves the playhead to a position in seconds.",
        Effect::write, schemaObj({ { "time", movie::object({ { "type", "number" } }) } }, { "time" }));
    reg("movie.transport.step", "Step Frames", "Steps the playhead by a number of frames.",
        Effect::write, schemaObj({ { "frames", movie::object({ { "type", "integer" } }) } }));

    reg("movie.export", "Export Sequence",
        "Schedules a background job to render and encode the sequence to mp4, prores (.mov), or ffv1 (.mkv).",
        Effect::external, schemaObj({
            { "path", movie::object({ { "type", "string" } }) },
            { "preset", movie::object({ { "type", "string" } }) },
            { "width", movie::object({ { "type", "integer" } }) },
            { "height", movie::object({ { "type", "integer" } }) },
            { "overwrite", movie::object({ { "type", "boolean" } }) },
            { "range", movie::object({ { "type", "string" }, { "enum", juce::Array<juce::var>{ "entire", "custom" } },
                { "description", "entire (default): the whole occupied timeline. custom: render start..end of the timeline; the timeline and media are not modified." } }) },
            { "start", movie::object({ { "description", "Custom range start: seconds, or \"mm:ss\", \"hh:mm:ss\", \"hh:mm:ss:ff\". Default 0." } }) },
            { "end", movie::object({ { "description", "Custom range end, same forms. Default end of timeline. Must be after start and not past the timeline end." } }) }
        }, { "path" }));

    api.addAppEndpoint("state", "Full Movie state including sequence, transport, and active job", [this] { return state(); });
    api.addAppEndpoint("jobs", "Background project/import/export job status; completed means its result has been applied", [this] { return jobs(); });
    api.addAppEndpoint("sequence", "Current Movie sequence JSON", [this] { return document.sequence.toJson(); });
}

void MainComponent::runUi(const juce::String& name, const juce::var& a)
{
    if ((name == "movie.project.new" || name == "movie.project.open") && document.dirty
        && ! static_cast<bool>(a.getProperty("discardChanges", false)) && job->status != "running")
    {
        confirmProjectChange(name, a);
        return;
    }
    const auto res = execute(name, a);
    if (! res.ok)
        warn(res.message);
    else if (! res.changes.isEmpty())
        lastStatus = res.changes[0];
    refresh();
}

void MainComponent::confirmProjectChange(const juce::String& name, const juce::var& a)
{
    const juce::Component::SafePointer<MainComponent> safe(this);
    juce::AlertWindow::showYesNoCancelBox(juce::MessageBoxIconType::QuestionIcon,
        "Unsaved Movie edits", "Save the current project before switching?",
        "Save", "Discard", "Cancel", this,
        juce::ModalCallbackFunction::create([safe, name, a](int choice)
        {
            if (!safe || safe->closing || choice == 0) return;
            if (choice == 1)
            {
                safe->afterSave = [safe, name, a] { if (safe) safe->runUi(name, a); };
                const auto result = safe->execute("movie.project.save", movie::object({}));
                if (!result.ok) { safe->afterSave = {}; safe->warn(result.message); }
            }
            else
            {
                auto* args = new juce::DynamicObject();
                if (auto* original = a.getDynamicObject()) args->getProperties() = original->getProperties();
                args->setProperty("discardChanges", true);
                safe->runUi(name, juce::var(args));
            }
        }));
}

void MainComponent::changed()
{
    if(document.sequence.findTrack(selectedTrack)<0)
        selectedTrack=document.sequence.tracks.empty()?juce::String():document.sequence.tracks.front().id;
    if(std::none_of(document.sequence.transitions.begin(),document.sequence.transitions.end(),[&](const movie::Transition& tr){return tr.id==selectedTransition;}))selectedTransition={};
    if(transitionPanel)transitionPanel->sync();
    if(voicePanel)voicePanel->syncSegments();
    if(trackInspector)trackInspector->sync();
    if(effectsPanel)effectsPanel->sync();
    if(timeline)timeline->sync();
    playback.setSequence(document.sequence);
    lastPreviewTime = -1.0;
    playback.requestPreview(playback.position());
    if (inspector)
        inspector->syncFromSelection();
    refresh();
}

double MainComponent::transportPosition() const
{
    if(!recording.active())return playback.position();
    const auto status=recording.status();const auto state=status["state"].toString();
    return (state=="recording" || state=="stopping")?recordingStart+std::max(0.0,(double)status["elapsed"]):recordingStart;
}

void MainComponent::refresh()
{
    const auto& seq = document.sequence;
    header.setProjectLabel("Project: " + seq.name + (document.dirty ? " *" : ""));
    header.setPlaybackVisualState(playback.playing() || recording.active(), recording.active());
    timecode.setText(formatTimecode(transportPosition(), seq.fpsNum, seq.fpsDen)
                     + " / " + formatTimecode(seq.duration(), seq.fpsNum, seq.fpsDen),
                     juce::dontSendNotification);

    juce::String statusLine = lastStatus;
    if (job && job->status == "running")
        statusLine = "Running " + job->type + " (" + juce::String((int) std::lround(job->progress.load() * 100.0)) + "%)";
    else if (playback.error().isNotEmpty())
        statusLine = "Playback error: " + playback.error();

    status.setText(statusLine, juce::dontSendNotification);
    header.setStatusText(statusLine);
    cancelJob.setEnabled(job && job->status == "running");

    if (library)       library->repaint();
    if (monitor)       monitor->repaint();
    if (sourceMonitor) sourceMonitor->repaint();
    if (timeline)      timeline->repaint();
    if (inspector)     inspector->repaint();
}

void MainComponent::selectClip(const juce::String& id)
{
    selectedTransition={};selectedClip = id;
    const int selectedIndex=document.sequence.findClip(id);
    if(selectedIndex>=0)selectedTrack=document.sequence.owner(document.sequence.clips[(size_t)selectedIndex]);
    if(trackInspector)trackInspector->sync();
    if(effectsPanel)effectsPanel->sync();
    if (inspector)
        inspector->syncFromSelection();
    if (timeline)
        timeline->repaint();
}

void MainComponent::selectMedia(const juce::String& id, const juce::String& version)
{
    selectedMedia = id;
    selectedMediaVersion = version;
    if (const auto* m = document.sequence.findMedia(id, version))
    {
        selectedMediaVersion = m->versionId;
        movie::Sequence single;
        single.projectId = document.sequence.projectId;
        single.name = m->name;
        single.width = m->info.width > 0 ? m->info.width : 1920;
        single.height = m->info.height > 0 ? m->info.height : 1080;
        single.fpsNum = m->info.fpsNum > 0 ? m->info.fpsNum : 30;
        single.fpsDen = m->info.fpsDen > 0 ? m->info.fpsDen : 1;
        single.media.push_back(*m);

        movie::Clip c;
        c.id = "source-preview";
        c.assetId = m->id;
        c.assetVersionId = m->versionId;
        c.displayName = m->name;
        c.trackIndex = 0;
        c.kind = m->info.hasVideo ? creation::timeline::ClipKind::video : creation::timeline::ClipKind::audio;
        c.startSeconds = 0.0;
        c.durationSeconds = m->info.duration;
        c.sourceStartSeconds = 0.0;
        c.sourceDurationSeconds = m->info.duration;
        single.clips.push_back(c);

        sourcePlayback.setSequence(single);
        sourcePlayback.requestPreview(0.0);
    }
    refresh();
}

juce::var MainComponent::state() const
{
    return movie::object({
        { "projectId", session.isValid() ? session.getProjectId() : juce::String() },
        { "dirty", document.dirty },
        { "canUndo", document.undo.canUndo() },
        { "canRedo", document.undo.canRedo() },
        { "selectedClip", selectedClip },
        { "selectedTrack", selectedTrack },
        { "selectedTransition",selectedTransition },
        { "selectedMedia", selectedMedia },
        { "selectedMediaVersion", selectedMediaVersion },
        { "codecVersion", movie::codecVersion() },
        { "transport", movie::object({
            { "playing", playback.playing() },
            { "position", playback.position() },
            { "duration", document.sequence.duration() },
            { "audioReady", playback.audioReady() },
            { "underruns", (juce::int64) playback.underruns() },
            { "error", playback.error() }
        }) },
        { "job", jobs() },
        { "sequence", document.sequence.toJson() }
    });
}

juce::var MainComponent::jobs() const
{
    if (! job)
        return movie::object({ { "status", "idle" } });
    return movie::object({
        { "id", job->id },
        { "type", job->type },
        { "projectId", job->projectId },
        { "status", job->status },
        { "progress", job->progress.load() },
        { "error", job->error },
        { "info", job->info },
        { "result", job->result }
    });
}

void MainComponent::chooseImport()
{
    chooser = std::make_unique<juce::FileChooser>(
        "Import Media Asset into Project VFS",
        juce::File(),
        "*.mp4;*.mov;*.mkv;*.webm;*.avi;*.wav;*.mp3;*.flac;*.ogg;*.aac;*.png;*.jpg;*.jpeg;*.bmp;*.webp");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file.existsAsFile())
                runUi("movie.media.import", movie::object({ { "path", file.getFullPathName() } }));
        });
}

void MainComponent::chooseExport()
{
    // Render range first (mode, start, end, resulting duration), then the destination.
    const auto& seq = document.sequence;
    const double total = seq.duration();
    auto* w = new juce::AlertWindow("Render Movie Sequence", "Choose what part of the timeline to render. The timeline itself is not changed.", juce::MessageBoxIconType::NoIcon);
    w->addComboBox("mode", { "Entire project", "Custom range" }, "Range:");
    w->getComboBoxComponent("mode")->setSelectedItemIndex(0, juce::dontSendNotification);
    w->addTextEditor("start", formatTimecode(0.0, seq.fpsNum, seq.fpsDen), "Start (hh:mm:ss:ff or seconds):");
    w->addTextEditor("end", formatTimecode(total, seq.fpsNum, seq.fpsDen), "End (hh:mm:ss:ff or seconds):");
    struct Tools : public juce::Component
    {
        juce::Label summary; juce::TextButton startHere { "Start = playhead" }, endHere { "End = playhead" };
        Tools() { addAndMakeVisible(summary); addAndMakeVisible(startHere); addAndMakeVisible(endHere); summary.setJustificationType(juce::Justification::centredLeft); setSize(360, 56); }
        void resized() override { auto r = getLocalBounds(); summary.setBounds(r.removeFromTop(26)); startHere.setBounds(r.removeFromLeft(r.getWidth() / 2).reduced(2)); endHere.setBounds(r.reduced(2)); }
    };
    auto* tools = new Tools();
    w->addCustomComponent(tools);
    w->addButton("Choose file...", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    const juce::Component::SafePointer<juce::AlertWindow> win(w);
    const auto modeText = [win]() -> juce::String { return win != nullptr && win->getComboBoxComponent("mode")->getSelectedItemIndex() == 1 ? "custom" : "entire"; };
    auto update = [this, win, tools, modeText]
    {
        if (win == nullptr) return;
        const bool custom = modeText() == "custom";
        win->getTextEditor("start")->setEnabled(custom); win->getTextEditor("end")->setEnabled(custom);
        tools->startHere.setEnabled(custom); tools->endHere.setEnabled(custom);
        double a = 0, b = 0; juce::String error;
        if (resolveRenderRange(modeText(), win->getTextEditor("start")->getText(), win->getTextEditor("end")->getText(), document.sequence, a, b, error))
        {
            tools->summary.setColour(juce::Label::textColourId, juce::Colours::white);
            tools->summary.setText("Output duration: " + formatTimecode(b - a, document.sequence.fpsNum, document.sequence.fpsDen)
                                   + "  (" + juce::String(std::llround((b - a) / document.sequence.frameSeconds())) + " frames)", juce::dontSendNotification);
        }
        else { tools->summary.setColour(juce::Label::textColourId, juce::Colours::orangered); tools->summary.setText(error, juce::dontSendNotification); }
    };
    w->getComboBoxComponent("mode")->onChange = update;
    w->getTextEditor("start")->onTextChange = update; w->getTextEditor("end")->onTextChange = update;
    tools->startHere.onClick = [this, win, update] { if (win != nullptr) { win->getTextEditor("start")->setText(formatTimecode(transportPosition(), document.sequence.fpsNum, document.sequence.fpsDen)); update(); } };
    tools->endHere.onClick = [this, win, update] { if (win != nullptr) { win->getTextEditor("end")->setText(formatTimecode(transportPosition(), document.sequence.fpsNum, document.sequence.fpsDen)); update(); } };
    update();
    w->enterModalState(true, juce::ModalCallbackFunction::create([this, win, modeText](int result)
    {
        if (result != 1 || win == nullptr) return;
        const auto mode = modeText();
        const auto startText = win->getTextEditor("start")->getText(), endText = win->getTextEditor("end")->getText();
        double a = 0, b = 0; juce::String error;
        if (! resolveRenderRange(mode, startText, endText, document.sequence, a, b, error))
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Render range", error);
            return;
        }
        chooseExportDestination(mode, startText, endText);
    }), true);
}

void MainComponent::chooseExportDestination(const juce::String& mode, const juce::String& startText, const juce::String& endText)
{
    chooser = std::make_unique<juce::FileChooser>(
        "Export Movie Sequence",
        juce::File(),
        "*.mp4;*.mov;*.mkv");
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
        [this, mode, startText, endText](const juce::FileChooser& fc)
        {
            auto file = fc.getResult();
            if (file == juce::File())
                return;
            juce::String preset = "mp4";
            if (file.hasFileExtension(".mov")) preset = "prores";
            else if (file.hasFileExtension(".mkv")) preset = "ffv1";
            else if (! file.hasFileExtension(".mp4")) file = file.withFileExtension(".mp4");

            runUi("movie.export", movie::object({
                { "path", file.getFullPathName() },
                { "preset", preset },
                { "overwrite", true },
                { "range", mode },
                { "start", startText },
                { "end", endText }
            }));
        });
}

void MainComponent::newProjectDialog()
{
    auto* w = new juce::AlertWindow("New Movie Project", "Enter a name for the new VFS project:", juce::MessageBoxIconType::NoIcon);
    w->addTextEditor("name", "Untitled Movie", "Project Name:");
    w->addButton("Create", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([this, w](int r)
    {
        if (r == 1)
            runUi("movie.project.new", movie::object({ { "name", w->getTextEditorContents("name") } }));
        delete w;
    }), false);
}

void MainComponent::openProjectMenu()
{
    juce::PopupMenu m;
    m.addItem(1, "New Project...");
    m.addItem(2, "Save Project", session.isValid());
    m.addSeparator();

    juce::String err;
    const auto list = creation::assets::ProjectContainerService::listProjects(settings, err);
    for (int i = 0; i < list.size(); ++i)
    {
        const auto& p = list.getReference(i);
        m.addItem(100 + i, p.manifest.projectName + " (" + p.projectId.substring(0, 8) + ")",
                  true, session.isValid() && session.getProjectId() == p.projectId);
    }

    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(header.projectButton),
        [this, list](int res)
        {
            if (res == 1) newProjectDialog();
            else if (res == 2) runUi("movie.project.save");
            else if (res >= 100 && res - 100 < list.size())
                runUi("movie.project.open", movie::object({ { "projectId", list[res - 100].projectId } }));
        });
}

void MainComponent::titleDialog()
{
    auto* w = new juce::AlertWindow("Add Title Overlay", "Enter title text:", juce::MessageBoxIconType::NoIcon);
    w->addTextEditor("text", "Title Text", "Text:");
    w->addTextEditor("duration", "3.0", "Duration (s):");
    w->addButton("Add", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([this, w](int r)
    {
        if (r == 1)
        {
            runUi("movie.timeline.title", movie::object({
                { "text", w->getTextEditorContents("text") },
                { "trackId", selectedTrack },
                { "duration", w->getTextEditorContents("duration").getDoubleValue() },
                { "start", playback.position() }
            }));
        }
        delete w;
    }), false);
}

void MainComponent::showSettings()
{
    if (settingsWindow != nullptr)
    {
        settingsWindow->toFront(true);
        return;
    }

    class ClosableWindow final : public juce::DocumentWindow
    {
    public:
        ClosableWindow(const juce::String& t, std::function<void()> onClose)
            : juce::DocumentWindow(t, juce::Colour(0xff0f172a), juce::DocumentWindow::closeButton),
              closeFn(std::move(onClose))
        {
            setUsingNativeTitleBar(true);
        }
        void closeButtonPressed() override { closeFn(); }
    private:
        std::function<void()> closeFn;
    };

    auto panel = std::make_unique<SuiteSettingsPanel>();
    panel->setSettings(settings);
    panel->onApplyRequested = [this](const creation::suite::SuiteSettings& updated)
    {
        juce::String err;
        creation::suite::SuiteSettingsStore store;
        if (store.save(updated, err))
            settings = updated;
    };
    panel->onReadEulaRequested = [this] { showHelp(); };

    settingsWindow = std::make_unique<ClosableWindow>("Djehuti Suite Settings", [this] { settingsWindow.reset(); });
    settingsWindow->setContentOwned(panel.release(), true);
    settingsWindow->centreWithSize(760, 560);
    settingsWindow->setResizable(true, true);
    settingsWindow->setVisible(true);
}

void MainComponent::showHelp()
{
    if (helpWindow != nullptr)
    {
        helpWindow->toFront(true);
        return;
    }

    class ClosableWindow final : public juce::DocumentWindow
    {
    public:
        ClosableWindow(const juce::String& t, std::function<void()> onClose)
            : juce::DocumentWindow(t, juce::Colour(0xff0f172a), juce::DocumentWindow::closeButton),
              closeFn(std::move(onClose))
        {
            setUsingNativeTitleBar(true);
        }
        void closeButtonPressed() override { closeFn(); }
    private:
        std::function<void()> closeFn;
    };

    auto panel = std::make_unique<SuiteEulaPanel>();

    helpWindow = std::make_unique<ClosableWindow>("Djehuti Movie EULA & Licensing", [this] { helpWindow.reset(); });
    helpWindow->setContentOwned(panel.release(), true);
    helpWindow->centreWithSize(720, 540);
    helpWindow->setResizable(true, true);
    helpWindow->setVisible(true);
}

void MainComponent::warn(const juce::String& msg)
{
    lastStatus = msg;
    refresh();
}

void MainComponent::timerCallback()
{
    syncVisualCapture();pollRecording();
    if(recording.active() && timeline)
    {
        const double visibleSeconds=std::max(5.0,(timeline->getWidth()-260)/std::max(5.0,pixelsPerSecond)),head=transportPosition();
        if(head<visibleStart || head>visibleStart+visibleSeconds-1.0)visibleStart=std::max(0.0,head-visibleSeconds*0.5);
    }
    const auto connection=visualCapture.webcamStatus();const auto connectionState=connection["state"].toString();
    const auto description=connectionState=="connected"?juce::String("Connected — ready for video/audio source assignment")
        :connectionState=="pairing"?juce::String("Waiting for phone")
        :connectionState=="negotiating"?juce::String("Connecting")
        :connectionState=="stopped"?juce::String("Not connected")
        :connectionState=="disconnected"?juce::String("Disconnected — Pair Phone to reconnect")
        :juce::String("Failed: ")+connection["error"].toString();
    phoneStatus.setText("Phone: "+description,juce::dontSendNotification);phoneStatus.setTooltip(description);
    disconnectPhoneButton.setEnabled(connectionState!="stopped"&&connectionState.isNotEmpty());
    const double pos = playback.position();
    if (std::abs(pos - lastPreviewTime) > 1e-4)
    {
        lastPreviewTime = pos;
        const int w = monitor ? std::max(320, monitor->getWidth() * 2) : 960;
        const int h = monitor ? std::max(180, monitor->getHeight() * 2) : 540;
        playback.requestPreview(pos, w, h);
    }
    if (sourcePlayback.playing())
        sourcePlayback.requestPreview(sourcePlayback.position());

    if (document.dirty && session.isValid() && !playback.playing()
        && job->status != "running" && (++autosaveTicks >= 1800))
    {
        autosaveTicks = 0;
        execute("movie.project.save", movie::object({}));
    }
    refresh();
}

void MainComponent::publishRecording(const juce::var& take)
{
    if(take["projectId"].toString()!=session.getProjectId())throw std::runtime_error("Recording belongs to another project; assets remain retained in its VFS take journal.");
    juce::String error;if(!document.edit("recording.publish",take,error))throw std::runtime_error(error.toStdString());
    lastStatus="Recording "+take["state"].toString()+". Media retained in the project; unavailable target bindings remain unplaced in Media Library.";
    if(take["state"].toString()=="completed" || take["state"].toString()=="partial"){monitorCaptureInput({});playback.seek(std::max(recordingEnd,(double)take["timelinePosition"]));}   // show the recorded footage on the timeline
    if(const auto* tracks=take["tracks"].getArray())for(const auto& track:*tracks)
        if(track["error"].toString().isNotEmpty())lastStatus+=" "+track["trackId"].toString()+": "+track["error"].toString();
}
void MainComponent::pollRecording()
{
    const auto status=recording.status();const auto state=status["state"].toString();
    if(state=="failed" && status["error"].toString().isNotEmpty())lastStatus="Recording failed: "+status["error"].toString();
    if(recording.active()&&(state=="recording"||state=="stopping"))recordingEnd=recordingStart+std::max(0.0,(double)status["elapsed"]);
    if(recording.active())lastStatus=(state=="recording"?juce::String("REC  ")+formatTimecode(transportPosition(),document.sequence.fpsNum,document.sequence.fpsDen)+"  ("+juce::String((double)status["elapsed"],1)+" s)":juce::String("Recording: ")+state)+(status["error"].toString().isNotEmpty()?" / "+status["error"].toString():juce::String());
    if((bool)status["pendingPublication"] && job->status!="running")
    {
        const auto results=recording.takeResults();try{publishRecording(results);execute("movie.project.save",movie::object({}));}catch(const std::exception& e){warn(e.what());}
    }
    if(quitAfterRecording && !recording.active() && job->status!="running"){quitAfterRecording=false;requestQuit();}
}

void MainComponent::monitorCaptureInput(const juce::String& track)
{
    monitoredCaptureTrack=track;viewerFollowsInputs=track.isNotEmpty();
    if(monitoredCaptureTrack.isEmpty())playback.requestPreview(playback.position());
    syncVisualCapture();
    if(dock)dock->activatePanel("program");
}

juce::var MainComponent::captureViewerStatus() const
{
    const int index=document.sequence.findTrack(monitoredCaptureTrack);
    const auto preview=index>=0?visualCapture.preview(monitoredCaptureTrack):movie::VisualPreview{};
    const auto* track=index>=0?&document.sequence.tracks[(size_t)index]:nullptr;
    return movie::object({{"mode",track?"capture":"timeline"},{"trackId",monitoredCaptureTrack},
        {"sourceId",track?track->source["identity"]:juce::var()},{"name",track?track->name:juce::String()},
        {"state",preview.state},{"message",preview.message},
        {"hasImage",preview.image.isValid() && (preview.state=="live" || preview.state=="starting")},
        {"width",preview.image.getWidth()},{"height",preview.image.getHeight()},
        {"frames",preview.frameNumber},{"samples",preview.sampleCount},{"timestamp100ns",preview.timestamp100ns},
        {"recordEnabled",track && movie::recordsCaptureInput(*track)},{"recording",recording.active()}});
}

void MainComponent::showCaptureInputs(juce::Component* anchor)
{
    juce::PopupMenu menu;std::vector<juce::String> ids;
    const auto sources=visualCapture.sources();
    for(const auto* kind:{"camera","display","window","microphone"})
    {
        juce::PopupMenu group;
        for(const auto& source:sources)if(source.kind==kind)
        {ids.push_back(source.id);group.addItem((int)ids.size(),source.name.substring(0,160));}
        if(group.getNumItems()>0)menu.addSubMenu(juce::String(kind).toUpperCase(),group);
    }
    if(ids.empty())menu.addItem(1,"No inputs available — connect a device or Pair Phone",false);
    menu.addSeparator();menu.addItem(10000,"Refresh inputs");
    const juce::Component::SafePointer<MainComponent> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(anchor),[safe,ids](int result)
    {
        if(!safe)return;
        if(result==10000){safe->visualCapture.refresh();return;}
        if(juce::isPositiveAndBelow(result-1,(int)ids.size()))
            safe->runUi("movie.capture.add",movie::object({{"sourceId",ids[(size_t)result-1]}}));
    });
}

bool MainComponent::liveSourceSelected() const
{
    if(selectedMedia.isNotEmpty())return false;
    const int i=document.sequence.findTrack(selectedTrack);if(i<0)return false;
    const auto category=document.sequence.tracks[(size_t)i].source["category"].toString();return category=="display" || category=="window" || category=="camera" || category=="microphone";
}
void MainComponent::syncVisualCapture()
{
    if(monitor)monitor->refreshInputs();
    if(sourceMonitor)sourceMonitor->refreshInputs();
    std::vector<movie::VisualBinding> bindings;
    for(const auto& track:document.sequence.tracks)
        if(movie::isCaptureInput(track))bindings.push_back({track.id,track.source["identity"].toString(),
            track.enabled || track.id==monitoredCaptureTrack,track.source["settings"].clone(),track.monitoring && track.enabled});
    visualCapture.setBindings(std::move(bindings));
    if(trackInspector)trackInspector->refreshCaptureChoices();
    if(liveSourceSelected() && sourceMonitor)sourceMonitor->repaint();
}

juce::StringArray MainComponent::getMenuBarNames()
{
    return { "File", "Edit", "Timeline", "View", "Help" };
}

juce::PopupMenu MainComponent::getMenuForIndex(int, const juce::String& menuName)
{
    juce::PopupMenu m;
    if (menuName == "File")
    {
        m.addItem(1, "New Project...");
        m.addItem(2, "Open Project...");
        m.addItem(3, "Save Project", session.isValid());
        m.addSeparator();
        m.addItem(4, "Import Media...", session.isValid());
        m.addItem(5, "Export Sequence...", document.sequence.duration() > 0.0);
        m.addSeparator();
        m.addItem(6, "Suite Settings...");
        m.addSeparator();
        m.addItem(7, "Quit");
    }
    else if (menuName == "Edit")
    {
        m.addItem(10, "Undo", document.undo.canUndo());
        m.addItem(11, "Redo", document.undo.canRedo());
    }
    else if (menuName == "Timeline")
    {
        m.addItem(20, "Place Selected Media at Playhead", selectedMedia.isNotEmpty());
        m.addItem(21, "Add Title Overlay...");
        m.addItem(22, "Split Selected Clip at Playhead", selectedClip.isNotEmpty());
        m.addItem(23, "Delete Selected Clip", selectedClip.isNotEmpty());
        m.addItem(24, "Ripple Delete Selected Clip", selectedClip.isNotEmpty());
    }
    else if (menuName == "View")
    {
        m.addItem(30, "Media Library");
        m.addItem(31, "Source Monitor");
        m.addItem(32, "Central Viewer");
        m.addItem(33, "Timeline");
        m.addItem(34, "Inspector");
        m.addItem(35, "Virtual Engineer");
        m.addItem(36, "Cards");
        m.addItem(38, "Track Inspector");
        m.addItem(39, "Effects Browser / Inspector");
        m.addItem(42,"Transitions");
        m.addSeparator();
        m.addItem(37, "Reset Workspace Layout");
    }
    else if (menuName == "Help")
    {
        m.addItem(40, "EULA & FFmpeg Licensing...");
        m.addItem(41, "Connect to LagDaemon...");
    }
    return m;
}

void MainComponent::menuItemSelected(int id, int)
{
    switch (id)
    {
        case 1: newProjectDialog(); break;
        case 2: openProjectMenu(); break;
        case 3: runUi("movie.project.save"); break;
        case 4: chooseImport(); break;
        case 5: chooseExport(); break;
        case 6: showSettings(); break;
        case 7: requestQuit(); break;
        case 10: runUi("movie.timeline.undo"); break;
        case 11: runUi("movie.timeline.redo"); break;
        case 20: runUi("movie.timeline.place", movie::object({ { "assetId", selectedMedia }, { "versionId", selectedMediaVersion }, { "trackId", selectedTrack }, { "start", playback.position() } })); break;
        case 21: titleDialog(); break;
        case 22: runUi("movie.timeline.split", movie::object({ { "clipId", selectedClip }, { "time", playback.position() } })); break;
        case 23: runUi("movie.timeline.remove", movie::object({ { "clipId", selectedClip }, { "ripple", false } })); break;
        case 24: runUi("movie.timeline.remove", movie::object({ { "clipId", selectedClip }, { "ripple", true } })); break;
        case 30: if (dock) dock->activatePanel("library"); break;
        case 31: if (dock) dock->activatePanel("source"); break;
        case 32: if (dock) dock->activatePanel("program"); break;
        case 33: if (dock) dock->activatePanel("timeline"); break;
        case 34: if (dock) dock->activatePanel("inspector"); break;
        case 35: if (dock) dock->activatePanel("engineer"); break;
        case 36: if (dock) dock->activatePanel("cards"); break;
        case 38: if (dock) dock->activatePanel("track-inspector"); break;
        case 42: showTransition(selectedTransition,selectedClip);break;
        case 39: if (dock) dock->activatePanel("effects"); break;
        case 37: if (dock) dock->resetLayout(); break;
        case 40: showHelp(); break;
        case 41:
            creation::agent::LagDaemonConnect::connect([this](const juce::String& state) { header.setStatusText(state); });
            break;
        default: break;
    }
}

void MainComponent::showPhonePairing()
{
    if(phonePairingWindow){phonePairingWindow->toFront(true);return;}
    const juce::Component::SafePointer<MainComponent> host(this);
    auto pairing=std::make_unique<MovieWebCamPairing>([host]{
        if(!host)throw std::runtime_error("Movie has closed.");
        const auto result=host->execute("movie.webcam.invite",movie::object({}));
        if(!result.ok)throw std::runtime_error(result.message.toStdString());
        return result.data;
    },[host]{return host?host->visualCapture.webcamStatus():juce::var();},
    [host]{if(host)host->visualCapture.stopWebcam();},
    [host]{if(host){host->phonePairingWindow.reset();if(!host->closing)host->getTopLevelComponent()->toFront(true);}});
    phonePairingWindow=std::make_unique<MovieWebCamPairingWindow>(std::move(pairing),this);
}

void MainComponent::disconnectPhone()
{
    runUi("movie.webcam.stop");
    if(phonePairingWindow)phonePairingWindow->closeButtonPressed();
}

#include "VoiceCommands.inc"

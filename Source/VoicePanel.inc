// Voice (narration) panel: script editing, voice choice, delivery settings, pronunciation, audition with waveform, segments and
// model status. Every action goes through the same movie.voice.* commands the agent uses. Controls appear only for what the
// selected provider really supports (movie.voice.providers capabilities). Included by MainComponent.cpp.
class MainComponent::VoicePanel final : public juce::Component, private juce::Timer
{
public:
    explicit VoicePanel(MainComponent& o) : owner(o), waveform(*this)
    {
        addAndMakeVisible(view); view.setViewedComponent(&form, false); view.setScrollBarsShown(true, false);
        auto label = [&](const char* text, juce::Component& field)
        { auto* l = labels.add(new juce::Label); l->setText(text, juce::dontSendNotification); form.addAndMakeVisible(l); form.addAndMakeVisible(field); fields.push_back(&field); };
        script.setMultiLine(true, true); script.setReturnKeyStartsNewLine(true); script.setTextToShowWhenEmpty("Narration script. Leave a blank line between paragraphs to make separate segments.", juce::Colours::grey);
        lexicon.setMultiLine(true, true); lexicon.setReturnKeyStartsNewLine(true); lexicon.setTextToShowWhenEmpty("word = how it is spoken   (one per line)", juce::Colours::grey);
        label("Script", script);
        label("Model", model); label("Gender", gender); label("Language / accent", language); label("Voice", voice);
        gender.addItem("Any", 1); gender.addItem("Female", 2); gender.addItem("Male", 3); gender.setSelectedId(1, juce::dontSendNotification);
        model.onChange = [this] { if (!syncing) { fillVoices(); fillControls(); } };
        gender.onChange = [this] { if (!syncing) fillVoices(); };
        language.onChange = [this] { if (!syncing) fillVoices(); };
        voice.onChange = [this] { if (!syncing) selectedVoice = voiceIds[(size_t) std::max(0, voice.getSelectedId() - 1)]; };
        form.addAndMakeVisible(controlsHeader); controlsHeader.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        label("Pronunciation overrides (this project)", lexicon);
        label("Voice preset", preset);
        for (auto* b : { &savePreset, &deletePreset, &applyLexicon, &audition, &playStop, &addAtPlayhead, &generateScript, &saveSegment, &regenerate, &removeSegment, &cancel, &install })
            form.addAndMakeVisible(b);
        form.addAndMakeVisible(waveform); form.addAndMakeVisible(status); form.addAndMakeVisible(modelInfo); form.addAndMakeVisible(note);
        label("Segments", segments);
        status.setJustificationType(juce::Justification::topLeft); modelInfo.setJustificationType(juce::Justification::topLeft); note.setJustificationType(juce::Justification::topLeft);
        note.setFont(juce::FontOptions(12.0f));
        savePreset.onClick = [this] { askPresetName(); };
        deletePreset.onClick = [this] { if (preset.getSelectedId() > 1) owner.runUi("movie.voice.presets.remove", movie::object({ { "name", preset.getText() } })); sync(); };
        preset.onChange = [this] { if (!syncing) applyPreset(); };
        applyLexicon.onClick = [this] { writeLexicon(); };
        audition.onClick = [this] { stopPlayback(); owner.runUi("movie.voice.preview", spec(currentText())); };
        playStop.onClick = [this] { if (playing()) stopPlayback(); else startPlayback(); };
        addAtPlayhead.onClick = [this]
        {
            auto a = movie::object({ { "start", owner.playback.position() } });
            if (!currentPreview.isEmpty() && owner.previews.count(currentPreview)) { a.getDynamicObject()->setProperty("previewId", currentPreview); if (selectedSegment().isNotEmpty()) a.getDynamicObject()->setProperty("segmentId", selectedSegment()); owner.runUi("movie.voice.preview.commit", a); }
            else owner.runUi("movie.voice.generate", movie::object({ { "segments", juce::Array<juce::var>{ withStart(spec(currentText()), owner.playback.position()) } } }));
        };
        generateScript.onClick = [this] { generateParagraphs(); };
        saveSegment.onClick = [this] { owner.runUi("movie.voice.segment.set", withSegmentId(spec(currentText()))); sync(); };
        regenerate.onClick = [this]
        {
            if (selectedSegment().isEmpty()) return;
            owner.runUi("movie.voice.generate", movie::object({ { "segmentIds", juce::Array<juce::var>{ selectedSegment() } }, { "scope", "all" }, { "overrides", spec(currentText()) } }));
        };
        removeSegment.onClick = [this] { if (selectedSegment().isNotEmpty()) owner.runUi("movie.voice.segment.remove", movie::object({ { "segmentId", selectedSegment() }, { "removeClip", true } })); sync(); };
        cancel.onClick = [this] { owner.runUi("movie.job.cancel"); };
        install.onClick = [this] { installMissing(); };
        segments.onChange = [this] { if (!syncing) loadSegment(); };
        savePreset.setButtonText("Save preset"); deletePreset.setButtonText("Delete preset"); applyLexicon.setButtonText("Apply pronunciation");
        audition.setButtonText("Audition"); playStop.setButtonText("Play / stop audition"); addAtPlayhead.setButtonText("Add to timeline at playhead");
        generateScript.setButtonText("Generate whole script (paragraphs -> segments)"); saveSegment.setButtonText("Save as segment (no audio yet)");
        regenerate.setButtonText("Regenerate selected segment"); removeSegment.setButtonText("Remove selected segment"); cancel.setButtonText("Cancel"); install.setButtonText("Install missing model");
        startTimerHz(10);
        sync();
    }
    ~VoicePanel() override { stopTimer(); if (deviceReady) deviceManager.removeAudioCallback(&player); player.setSource(nullptr); transport.setSource(nullptr); }

    void previewReady(const juce::String& id) { currentPreview = id; waveform.repaint(); status.setText("Audition ready (" + juce::String(previewSeconds(), 1) + " s). Play it, or add it to the timeline.", juce::dontSendNotification); startPlayback(); }

    void sync()
    {
        syncing = true;
        namespace mv = movie::voice;
        const auto discovery = mv::discovery();
        // models (installed first)
        const auto prevModel = selectedModel;
        model.clear(juce::dontSendNotification); modelIds.clear(); juce::StringArray missing;
        provider = {}; capabilities = juce::var();
        if (const auto* ps = discovery["providers"].getArray(); ps && ps->size() > 0)
        {
            provider = (*ps)[0]["providerId"].toString(); capabilities = (*ps)[0]["capabilities"];
            juce::String info = (*ps)[0]["runtimeStatus"].toString();
            if (const auto* ms = (*ps)[0]["models"].getArray())
                for (const auto& m : *ms)
                {
                    info += (info.isEmpty() ? "" : "\n") + m["name"].toString() + ": " + m["status"].toString();
                    if (m["status"].toString() == "installed") { modelIds.push_back(m["modelId"].toString()); model.addItem(m["name"].toString() + " v" + m["version"].toString(), (int) modelIds.size()); }
                    else missing.add(m["modelId"].toString());
                }
            modelInfo.setText(info + "\nShared models folder: " + discovery["modelsRoot"].toString(), juce::dontSendNotification);
        }
        missingModel = missing.isEmpty() ? juce::String() : missing[0];
        install.setVisible(missingModel.isNotEmpty()); install.setButtonText("Install " + missingModel);
        int pick = 1; for (size_t i = 0; i < modelIds.size(); ++i) if (modelIds[i] == prevModel || (prevModel.isEmpty() && modelIds[i] == "kokoro-multi-lang-v1_0")) pick = (int) i + 1;
        model.setSelectedId(modelIds.empty() ? 0 : pick, juce::dontSendNotification);
        selectedModel = modelIds.empty() ? juce::String() : modelIds[(size_t) pick - 1];
        // languages
        language.clear(juce::dontSendNotification); language.addItem("Any", 1); langKeys.clear(); langKeys.add("");
        if (selectedModel.isNotEmpty())
        {
            const auto langVoices = mv::voices(movie::object({ { "modelId", selectedModel } }));
            for (const auto& v : *langVoices.getArray())
            {
                const auto key = v["language"].toString() + "|" + v["accent"].toString();
                if (!langKeys.contains(key)) { langKeys.add(key); language.addItem(v["accent"].toString() + " (" + v["language"].toString() + ")", langKeys.size()); }
            }
        }
        language.setSelectedId(1, juce::dontSendNotification);
        // presets
        preset.clear(juce::dontSendNotification); preset.addItem("(none)", 1);
        if (const auto* ps = mv::presets().getArray()) for (int i = 0; i < ps->size(); ++i) preset.addItem((*ps)[i]["name"].toString(), i + 2);
        preset.setSelectedId(1, juce::dontSendNotification);
        syncing = false;
        syncSegments();
        fillVoices(); fillControls();
    }

    // Quick refresh after any document edit: the segment list and the project pronunciation text.
    void syncSegments()
    {
        syncing = true;
        const auto prevSeg = selectedSegment();
        segments.clear(juce::dontSendNotification); segmentIds.clear();
        if (const auto* list = owner.document.sequence.narration.getArray())
            for (const auto& s : *list)
            {
                const auto v = owner.segmentView(s);
                segmentIds.push_back(s["id"].toString());
                segments.addItem("[" + v["state"].toString() + "] " + s["text"].toString().replaceCharacters("\r\n", "  ").substring(0, 38) + (v["placed"] ? "  @ " + juce::String((double) v["start"], 1) + "s" : juce::String()), (int) segmentIds.size());
            }
        for (size_t i = 0; i < segmentIds.size(); ++i) if (segmentIds[i] == prevSeg) segments.setSelectedId((int) i + 1, juce::dontSendNotification);
        // lexicon text
        juce::String lex;
        if (const auto* e = owner.document.sequence.narrationLexicon.getArray()) for (const auto& it : *e) lex += it["word"].toString() + " = " + it["spoken"].toString() + "\n";
        if (!lexicon.hasKeyboardFocus(true)) lexicon.setText(lex, false);
        syncing = false;
    }

    void resized() override
    {
        view.setBounds(getLocalBounds());
        const int w = std::max(220, getWidth() - view.getScrollBarThickness() - 20); int y = 8;
        auto place = [&](juce::Component& c, int h) { c.setBounds(10, y, w, h); y += h + 5; };
        size_t f = 0;
        auto labelled = [&](int h) { labels[(int) f]->setBounds(10, y, w, 20); y += 20; fields[f]->setBounds(10, y, w, h); y += h + 6; ++f; };
        labelled(150);                                     // script
        labelled(26); labelled(26); labelled(26); labelled(26);   // model, gender, language, voice
        place(controlsHeader, 20);
        for (auto& c : controls) { c.label->setBounds(10, y, w, 18); y += 18; c.slider->setBounds(10, y, w, 24); y += 28; }
        place(note, 32);
        labelled(80);                                      // lexicon
        place(applyLexicon, 26);
        labelled(26);                                      // preset
        { const int half = (w - 6) / 2; savePreset.setBounds(10, y, half, 26); deletePreset.setBounds(16 + half, y, half, 26); y += 32; }
        place(audition, 30); place(playStop, 26); place(waveform, 70); place(addAtPlayhead, 28); place(generateScript, 28); place(saveSegment, 26);
        labelled(26);                                      // segments
        place(regenerate, 26); place(removeSegment, 26); place(cancel, 26); place(status, 48); place(modelInfo, 62);
        if (install.isVisible()) place(install, 26);
        form.setSize(w + 20, y + 10);
    }

private:
    struct Control { std::unique_ptr<juce::Label> label; std::unique_ptr<juce::Slider> slider; juce::String id; };
    class Waveform final : public juce::Component
    {
    public:
        explicit Waveform(VoicePanel& p) : panel(p) {}
        void paint(juce::Graphics& g) override
        {
            g.fillAll(juce::Colour(0xff15181c)); g.setColour(juce::Colour(0xff3d8bff));
            const auto it = panel.owner.previews.find(panel.currentPreview);
            if (it == panel.owner.previews.end()) { g.setColour(juce::Colours::grey); g.drawText("No audition yet", getLocalBounds(), juce::Justification::centred); return; }
            const auto peaks = creation::voice::waveformPeaks(it->second->result.samples, std::max(1, getWidth()));
            const float mid = getHeight() * 0.5f;
            for (size_t i = 0; i + 1 < peaks.size(); i += 2) g.drawVerticalLine((int) (i / 2), mid - peaks[i + 1] * mid, mid - peaks[i] * mid);
            if (panel.playing()) { g.setColour(juce::Colours::white); const int x = (int) (getWidth() * panel.transport.getCurrentPosition() / std::max(0.01, panel.transport.getLengthInSeconds())); g.drawVerticalLine(x, 0.0f, (float) getHeight()); }
        }
    private:
        VoicePanel& panel;
    };

    bool playing() const { return transport.isPlaying(); }
    double previewSeconds() const { auto it = owner.previews.find(currentPreview); return it == owner.previews.end() ? 0.0 : it->second->result.durationSeconds; }
    juce::String currentText() const { auto t = script.getText().trim(); return t; }
    juce::String selectedSegment() const { const int i = segments.getSelectedId() - 1; return juce::isPositiveAndBelow(i, (int) segmentIds.size()) ? segmentIds[(size_t) i] : juce::String(); }

    void fillVoices()
    {
        syncing = true;
        voice.clear(juce::dontSendNotification); voiceIds.clear();
        if (selectedModel.isNotEmpty())
        {
            auto f = movie::object({ { "modelId", selectedModel } });
            if (gender.getSelectedId() == 2) f.getDynamicObject()->setProperty("gender", "female"); else if (gender.getSelectedId() == 3) f.getDynamicObject()->setProperty("gender", "male");
            const auto key = langKeys[std::max(0, language.getSelectedId() - 1)];
            if (key.isNotEmpty()) { f.getDynamicObject()->setProperty("language", key.upToFirstOccurrenceOf("|", false, false)); f.getDynamicObject()->setProperty("accent", key.fromFirstOccurrenceOf("|", false, false)); }
            int pick = 0;
            const auto voiceList = movie::voice::voices(f);
            for (const auto& v : *voiceList.getArray())
            {
                voiceIds.push_back(v["id"].toString());
                voice.addItem(v["name"].toString() + "  (" + v["gender"].toString() + ", " + v["accent"].toString() + ")", (int) voiceIds.size());
                if (v["id"].toString() == selectedVoice || (pick == 0 && selectedVoice.isEmpty() && v["id"].toString() == "am_michael")) pick = (int) voiceIds.size();
            }
            if (pick == 0 && !voiceIds.empty()) pick = 1;
            voice.setSelectedId(pick, juce::dontSendNotification);
            selectedVoice = pick > 0 ? voiceIds[(size_t) pick - 1] : juce::String();
        }
        syncing = false;
    }
    void fillControls()
    {
        for (auto& c : controls) { form.removeChildComponent(c.label.get()); form.removeChildComponent(c.slider.get()); }
        controls.clear();
        bool pitch = false, expression = false;
        if (const auto* ps = capabilities["params"].getArray())
            for (const auto& p : *ps)
            {
                Control c; c.id = p["id"].toString(); c.label = std::make_unique<juce::Label>(); c.slider = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
                c.label->setText(p["label"].toString() + (p["unit"].toString().isNotEmpty() ? " (" + p["unit"].toString() + ")" : ""), juce::dontSendNotification);
                c.slider->setRange((double) p["minimum"], (double) p["maximum"], (double) p["step"]); c.slider->setValue((double) p["default"], juce::dontSendNotification);
                c.slider->setTooltip(p["description"].toString());
                form.addAndMakeVisible(*c.label); form.addAndMakeVisible(*c.slider); controls.push_back(std::move(c));
            }
        pitch = (bool) capabilities["pitch"]; expression = (bool) capabilities["expression"];
        controlsHeader.setText("Delivery", juce::dontSendNotification);
        juce::String unsupported;
        if (!pitch) unsupported += "pitch"; if (!expression) unsupported += (unsupported.isEmpty() ? "" : " and ") + juce::String("expression");
        note.setText(unsupported.isEmpty() ? juce::String() : "This voice engine has no " + unsupported + " control, so none is offered.", juce::dontSendNotification);
        resized();
    }

    juce::var spec(const juce::String& text) const
    {
        auto params = movie::object({});
        for (const auto& c : controls) params.getDynamicObject()->setProperty(c.id, c.slider->getValue());
        auto s = movie::object({ { "text", text }, { "providerId", provider }, { "modelId", selectedModel }, { "voiceId", selectedVoice }, { "params", params } });
        return s;
    }
    juce::var withStart(juce::var s, double start) const { s.getDynamicObject()->setProperty("start", start); return s; }
    juce::var withSegmentId(juce::var s) const { if (selectedSegment().isNotEmpty()) s.getDynamicObject()->setProperty("segmentId", selectedSegment()); return s; }

    void applyPreset()
    {
        if (preset.getSelectedId() <= 1) return;
        const auto* ps = movie::voice::presets().getArray();
        const int i = preset.getSelectedId() - 2;
        if (!ps || i >= ps->size()) return;
        const auto& p = (*ps)[i];
        if (p["modelId"].toString().isNotEmpty()) for (size_t k = 0; k < modelIds.size(); ++k) if (modelIds[k] == p["modelId"].toString()) { model.setSelectedId((int) k + 1, juce::dontSendNotification); selectedModel = modelIds[k]; }
        selectedVoice = p["voiceId"].toString(); fillVoices();
        for (auto& c : controls) if (p["params"].hasProperty(c.id)) c.slider->setValue((double) p["params"].getProperty(c.id, 0.0), juce::dontSendNotification);
        if (const auto* l = p["pronunciation"].getArray(); l && l->size() > 0)
        { juce::String t = lexicon.getText(); for (const auto& e : *l) t += e["word"].toString() + " = " + e["spoken"].toString() + "\n"; lexicon.setText(t, false); }
    }
    void askPresetName()
    {
        auto* w = new juce::AlertWindow("Save voice preset", "Name for this voice, delivery and pronunciation set:", juce::MessageBoxIconType::NoIcon, this);
        w->addTextEditor("name", ""); w->addButton("Save", 1); w->addButton("Cancel", 0);
        w->enterModalState(true, juce::ModalCallbackFunction::create([this, w](int r)
        {
            if (r == 1) { auto s = spec(""); s.getDynamicObject()->removeProperty("text"); s.getDynamicObject()->setProperty("name", w->getTextEditorContents("name")); owner.runUi("movie.voice.presets.save", s); sync(); }
        }), true);
    }
    void writeLexicon()
    {
        for (const auto& line : juce::StringArray::fromLines(lexicon.getText()))
        {
            const auto eq = line.indexOfChar('=');
            if (eq > 0 && line.substring(eq + 1).trim().isNotEmpty())
                owner.runUi("movie.voice.pronunciation.set", movie::object({ { "word", line.substring(0, eq).trim() }, { "spoken", line.substring(eq + 1).trim() } }));
        }
        // remove entries no longer listed
        if (const auto* e = owner.document.sequence.narrationLexicon.getArray())
            for (const auto& it : *e)
            {
                bool listed = false;
                for (const auto& line : juce::StringArray::fromLines(lexicon.getText())) if (line.upToFirstOccurrenceOf("=", false, false).trim().equalsIgnoreCase(it["word"].toString())) listed = true;
                if (!listed) owner.runUi("movie.voice.pronunciation.remove", movie::object({ { "word", it["word"] } }));
            }
        sync();
    }
    void generateParagraphs()
    {
        juce::Array<juce::var> segs;
        for (const auto& para : juce::StringArray::fromTokens(currentText().replace("\r\n", "\n"), "\n\n", ""))
            if (para.trim().isNotEmpty()) segs.add(spec(para.trim()));
        if (!segs.isEmpty()) owner.runUi("movie.voice.generate", movie::object({ { "segments", juce::var(segs) }, { "startAt", owner.playback.position() } }));
    }
    void installMissing() { if (missingModel.isNotEmpty()) owner.runUi("movie.voice.models.install", movie::object({ { "modelId", missingModel } })); }
    void loadSegment()
    {
        const int i = segments.getSelectedId() - 1; if (!juce::isPositiveAndBelow(i, (int) segmentIds.size())) return;
        const int ni = owner.document.sequence.findNarration(segmentIds[(size_t) i]); if (ni < 0) return;
        const auto s = owner.document.sequence.narration[ni];
        script.setText(s["text"].toString(), false);
        for (size_t k = 0; k < modelIds.size(); ++k) if (modelIds[k] == s["modelId"].toString()) { model.setSelectedId((int) k + 1, juce::dontSendNotification); selectedModel = modelIds[k]; }
        selectedVoice = s["voiceId"].toString(); fillVoices();
        for (auto& c : controls) if (s["params"].hasProperty(c.id)) c.slider->setValue((double) s["params"].getProperty(c.id, 0.0), juce::dontSendNotification);
    }

    void startPlayback()
    {
        auto it = owner.previews.find(currentPreview); if (it == owner.previews.end()) return;
        stopPlayback();
        if (!deviceReady) { deviceManager.initialiseWithDefaultDevices(0, 2); player.setSource(&transport); deviceManager.addAudioCallback(&player); deviceReady = true; }
        juce::MemoryBlock wav; { std::string err; const auto tmp = creation::suite::getCurrentScratchDirectory().getChildFile("audition.wav");
            if (creation::suite::getCurrentScratchDirectory() == juce::File() || !creation::voice::writeWav16(tmp.getFullPathName().toStdString(), it->second->result.samples, it->second->result.sampleRate, err)) return;
            tmp.loadFileAsData(wav); tmp.deleteFile(); }
        juce::WavAudioFormat fmt;
        auto* reader = fmt.createReaderFor(new juce::MemoryInputStream(wav, true), true);
        if (!reader) return;
        readerSource = std::make_unique<juce::AudioFormatReaderSource>(reader, true);
        transport.setSource(readerSource.get(), 0, nullptr, reader->sampleRate);
        transport.start();
    }
    void stopPlayback() { transport.stop(); transport.setSource(nullptr); readerSource.reset(); }

    void timerCallback() override
    {
        const bool running = owner.job && owner.job->status == "running" && owner.job->type.startsWith("voice");
        const bool busy = owner.job && owner.job->status == "running";
        cancel.setEnabled(running);
        for (auto* b : { &audition, &addAtPlayhead, &generateScript, &saveSegment, &regenerate, &removeSegment, &applyLexicon, &savePreset, &deletePreset, &install }) b->setEnabled(!busy);
        if (running) status.setText(owner.job->type + "  " + juce::String((int) std::lround(owner.job->progress.load() * 100.0)) + "%", juce::dontSendNotification);
        else if (owner.job && owner.job->status == "failed" && owner.job->type.startsWith("voice")) status.setText("Failed: " + owner.job->error, juce::dontSendNotification);
        if (playing()) waveform.repaint();
        else if (wasPlaying) { waveform.repaint(); }
        wasPlaying = playing();
    }

    MainComponent& owner;
    juce::Viewport view; juce::Component form;
    juce::OwnedArray<juce::Label> labels; std::vector<juce::Component*> fields;
    juce::TextEditor script, lexicon; juce::ComboBox model, gender, language, voice, preset, segments;
    juce::Label controlsHeader, status, modelInfo, note;
    juce::TextButton savePreset, deletePreset, applyLexicon, audition, playStop, addAtPlayhead, generateScript, saveSegment, regenerate, removeSegment, cancel, install;
    Waveform waveform;
    std::vector<Control> controls; std::vector<juce::String> modelIds, voiceIds, segmentIds; juce::StringArray langKeys;
    juce::String provider, selectedModel, selectedVoice, currentPreview, missingModel; juce::var capabilities; bool syncing = false, wasPlaying = false, deviceReady = false;
    juce::AudioDeviceManager deviceManager; juce::AudioSourcePlayer player; juce::AudioTransportSource transport; std::unique_ptr<juce::AudioFormatReaderSource> readerSource;
};

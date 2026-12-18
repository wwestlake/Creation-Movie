// Movie voice synthesis commands (agent API + UI actions). Included by MainComponent.cpp. See docs/VOICE_SYNTHESIS.md.
namespace
{
juce::var arrayOf(const juce::var& v) { return v.isArray() ? v : juce::var(juce::Array<juce::var>()); }
juce::String nowIso() { return juce::Time::getCurrentTime().toISO8601(true); }
movie::voice::Resolved resolvedFromSegment(const juce::var& seg)
{
    movie::voice::Resolved r;
    r.providerId = seg["providerId"].toString().toStdString(); r.modelId = seg["modelId"].toString().toStdString(); r.voiceId = seg["voiceId"].toString().toStdString();
    if (auto* o = seg["params"].getDynamicObject()) for (const auto& p : o->getProperties()) r.params[p.name.toString().toStdString()] = (double) p.value;
    return r;
}
// Preset, then explicit fields, merged into one spec; `extraLexicon` collects the preset's and the request's pronunciation entries.
juce::var mergedSpec(const juce::var& a, juce::var& extraLexicon)
{
    auto out = movie::object({});
    auto* o = out.getDynamicObject();
    juce::Array<juce::var> lex;
    juce::var params = movie::object({});
    auto take = [&](const juce::var& src)
    {
        for (const char* k : { "providerId", "modelId", "voiceId" }) if (src[k].toString().isNotEmpty()) o->setProperty(k, src[k]);
        if (auto* p = src["params"].getDynamicObject()) for (const auto& e : p->getProperties()) params.getDynamicObject()->setProperty(e.name, e.value);
        if (const auto* l = src["pronunciation"].getArray()) for (const auto& e : *l) lex.add(e);
    };
    if (a["presetName"].toString().isNotEmpty())
    {
        bool found = false;
        if (const auto* list = movie::voice::presets().getArray())
            for (const auto& p : *list) if (p["name"].toString() == a["presetName"].toString()) { take(p); found = true; }
        if (!found) throw std::runtime_error(("No voice preset named '" + a["presetName"].toString() + "'. Use movie.voice.presets.list.").toStdString());
    }
    take(a);
    o->setProperty("params", params);
    extraLexicon = juce::var(lex);
    return out;
}
}

juce::var MainComponent::segmentView(const juce::var& seg) const
{
    auto v = seg.clone();
    auto* o = v.getDynamicObject();
    const int clipIndex = document.sequence.findClip(seg["clipId"].toString());
    juce::String state = "draft";
    if (seg["mediaId"].toString().isNotEmpty())
    {
        const auto fp = movie::voice::fingerprint(seg["text"].toString(), resolvedFromSegment(seg), document.sequence.narrationLexicon, arrayOf(seg["pronunciation"]));
        state = fp != seg["fingerprint"].toString() ? "stale" : clipIndex < 0 ? "unplaced" : "ready";
    }
    o->setProperty("state", state);
    o->setProperty("placed", clipIndex >= 0);
    if (clipIndex >= 0)
    {
        const auto& c = document.sequence.clips[(size_t) clipIndex];
        o->setProperty("start", c.startSeconds); o->setProperty("clipDurationSeconds", c.durationSeconds); o->setProperty("trackId", document.sequence.owner(c));
    }
    return v;
}

// Draft or update one segment: resolves and stores the exact provider/model/voice/settings so a later generation, and a later
// reading of the project, know precisely what was asked for.
juce::var MainComponent::upsertNarrationSegment(const juce::var& spec) const
{
    using movie::object;
    namespace mv = movie::voice;
    const juce::String existingId = spec["segmentId"].toString().isNotEmpty() ? spec["segmentId"].toString() : spec["id"].toString();
    const int ei = existingId.isNotEmpty() ? document.sequence.findNarration(existingId) : -1;
    juce::var base = ei >= 0 ? document.sequence.narration[ei] : object({});
    const juce::String text = spec.hasProperty("text") ? spec["text"].toString() : base["text"].toString();
    if (text.trim().isEmpty() || text.length() > 20000) throw std::runtime_error("Narration text is required (up to 20000 characters).");
    auto merged = object({}); juce::var extra;
    {
        auto* m = merged.getDynamicObject();
        for (const char* k : { "providerId", "modelId", "voiceId", "params", "presetName", "pronunciation" }) if (base.hasProperty(k)) m->setProperty(k, base[k]);
        auto over = mergedSpec(spec, extra);
        for (const char* k : { "providerId", "modelId", "voiceId" }) if (over[k].toString().isNotEmpty()) m->setProperty(k, over[k]);
        auto params = base["params"].isObject() ? base["params"].clone() : object({});
        if (auto* p = over["params"].getDynamicObject()) for (const auto& e : p->getProperties()) params.getDynamicObject()->setProperty(e.name, e.value);
        m->setProperty("params", params);
        juce::Array<juce::var> lex; if (const auto* l = base["pronunciation"].getArray()) for (const auto& e : *l) lex.add(e);
        if (const auto* l = extra.getArray()) for (const auto& e : *l) lex.add(e);
        m->setProperty("pronunciation", juce::var(lex));
    }
    const auto resolved = mv::resolve(merged);
    auto seg = base.isObject() ? base.clone() : object({});
    auto* s = seg.getDynamicObject();
    s->setProperty("id", ei >= 0 ? existingId : (existingId.isNotEmpty() ? existingId : "seg-" + juce::Uuid().toString().substring(0, 8)));
    s->setProperty("text", text);
    const auto rj = mv::resolvedJson(resolved);
    for (const char* k : { "providerId", "modelId", "modelVersion", "voiceId", "params" }) s->setProperty(k, rj[k]);
    s->setProperty("pronunciation", merged["pronunciation"]);
    if (spec["presetName"].toString().isNotEmpty()) s->setProperty("presetName", spec["presetName"]);
    for (const char* k : { "trackId", "trackName", "start", "label" }) if (spec.hasProperty(k)) s->setProperty(k, spec[k]);
    return seg;
}

MainComponent::Result MainComponent::executeVoice(const juce::String& name, const juce::var& a)
{
    using movie::object;
    namespace mv = movie::voice;
    try
    {
        // ---- read-only discovery: always available, even while a job runs -------------------------------------------
        if (name == "movie.voice.providers") return Result::success(mv::discovery());
        if (name == "movie.voice.voices") return Result::success(mv::voices(a));
        if (name == "movie.voice.presets.list") return Result::success(object({ { "presets", mv::presets() } }));
        if (name == "movie.voice.pronunciation.list")
        {
            juce::Array<juce::var> glossary;
            for (const auto& e : creation::voice::builtInPronunciations()) glossary.add(object({ { "word", juce::String(e.word) }, { "spoken", juce::String(e.spoken) } }));
            return Result::success(object({ { "project", document.sequence.narrationLexicon }, { "builtIn", glossary } }));
        }
        if (name == "movie.voice.segments")
        {
            juce::Array<juce::var> list;
            if (const auto* s = document.sequence.narration.getArray()) for (const auto& seg : *s) list.add(segmentView(seg));
            return Result::success(object({ { "segments", list } }));
        }
        if (name == "movie.voice.segment.get")
        {
            const int i = document.sequence.findNarration(a["segmentId"].toString());
            if (i < 0) return Result::failure("unknown_segment", "No narration segment with that id.", "Use movie.voice.segments to list them.");
            return Result::success(segmentView(document.sequence.narration[i]));
        }
        if (name == "movie.voice.preview.list")
        {
            juce::Array<juce::var> list;
            for (const auto& id : previewOrder)
                if (auto it = previews.find(id); it != previews.end())
                    list.add(object({ { "previewId", id }, { "text", it->second->text }, { "voiceId", juce::String(it->second->spec.voiceId) }, { "durationSeconds", it->second->result.durationSeconds } }));
            return Result::success(object({ { "previews", list } }));
        }
        if (name == "movie.voice.preview.get")
        {
            auto it = previews.find(a["previewId"].toString());
            if (it == previews.end()) return Result::failure("unknown_preview", "That preview is no longer held (only the last 8 are kept).", "Generate it again with movie.voice.preview.");
            auto r = mv::resultJson(it->second->result, 400);
            r.getDynamicObject()->setProperty("previewId", it->second->id);
            r.getDynamicObject()->setProperty("spokenText", it->second->spoken);
            r.getDynamicObject()->setProperty("spec", mv::resolvedJson(it->second->spec));
            return Result::success(r);
        }
        if (name == "movie.voice.analyze")
        {
            juce::var extra; const auto spec = mergedSpec(a, extra);
            return Result::success(mv::analyze(mv::resolve(spec), a["text"].toString(), document.sequence.narrationLexicon, extra));
        }

        // Everything below changes things: not while another job is running or a recording is active.
        if (job && job->status == "running") return Result::failure("job_busy", "Wait for the background job to finish or cancel it (movie.job.cancel).");
        if (recording.active()) return Result::failure("recording_active", "Finalize the recording first.");

        if (name == "movie.voice.pronunciation.set" || name == "movie.voice.pronunciation.remove")
        {
            const auto word = a["word"].toString().trim();
            if (word.isEmpty()) return Result::failure("bad_arguments", "word is required.");
            juce::Array<juce::var> list;
            if (const auto* cur = document.sequence.narrationLexicon.getArray()) for (const auto& e : *cur) if (e["word"].toString().compareIgnoreCase(word) != 0) list.add(e);
            if (name == "movie.voice.pronunciation.set")
            {
                if (a["spoken"].toString().trim().isEmpty()) return Result::failure("bad_arguments", "spoken is required: plain respelling, or exact phonemes in [[...]] for Kokoro.");
                list.add(object({ { "word", word }, { "spoken", a["spoken"].toString() }, { "caseSensitive", (bool) a.getProperty("caseSensitive", false) } }));
            }
            juce::String err;
            if (!document.edit("narration.lexicon", object({ { "entries", juce::var(list) } }), err)) return Result::failure("edit_rejected", err);
            changed();
            return Result::success(object({ { "project", document.sequence.narrationLexicon } }));
        }
        if (name == "movie.voice.presets.save")
        {
            juce::var extra; const auto spec = mergedSpec(a, extra);
            const auto resolved = mv::resolve(spec);
            auto preset = mv::resolvedJson(resolved);
            preset.getDynamicObject()->setProperty("pronunciation", extra);
            juce::String err;
            if (!mv::savePreset(a["name"].toString(), preset, err)) return Result::failure("preset_failed", err);
            return Result::success(object({ { "presets", mv::presets() } }), { "Saved voice preset " + a["name"].toString() });
        }
        if (name == "movie.voice.presets.remove")
        {
            juce::String err;
            if (!mv::removePreset(a["name"].toString(), err)) return Result::failure("preset_failed", err);
            return Result::success(object({ { "presets", mv::presets() } }));
        }
        if (name == "movie.voice.segment.remove")
        {
            juce::String err;
            if (!document.edit("narration.remove", a, err)) return Result::failure("edit_rejected", err);
            changed();
            return Result::success(object({ { "removed", true } }));
        }
        if (name == "movie.voice.models.remove")
        {
            auto p = mv::registry().findByModel(a["modelId"].toString().toStdString());
            if (!p) return Result::failure("unknown_model", "No such model.");
            std::string err;
            if (!p->removeModel(a["modelId"].toString().toStdString(), err)) return Result::failure("remove_failed", err);
            return Result::success(mv::discovery());
        }
        if (name == "movie.voice.models.install")
        {
            const auto modelId = a["modelId"].toString().toStdString();
            auto p = mv::registry().findByModel(modelId);
            if (!p) return Result::failure("unknown_model", "No such model package. Use movie.voice.providers.");
            return startJob("voice-model-install", [p, modelId](Job& j) -> juce::var
            {
                std::string err;
                if (!p->installModel(modelId, [&j](double f) { j.progress = f; return !j.cancel.load(); }, err)) throw std::runtime_error(err);
                return object({ { "modelId", juce::String(modelId) }, { "installed", true } });
            }, [this](const juce::var&) { movie::voice::refresh(); if (voicePanel) voicePanel->sync(); });
        }

        if (name == "movie.voice.segment.set")
        {
            auto seg = upsertNarrationSegment(a);
            juce::String err;
            if (!document.edit("narration.apply", object({ { "segment", seg } }), err)) return Result::failure("edit_rejected", err);
            changed();
            return Result::success(segmentView(document.sequence.narration[document.sequence.findNarration(seg["id"].toString())]));
        }

        // ---- audition ---------------------------------------------------------------------------------------------------
        if (name == "movie.voice.preview")
        {
            juce::var extra; const auto spec = mergedSpec(a, extra);
            const auto resolved = mv::resolve(spec);
            const auto text = a["text"].toString();
            if (text.trim().isEmpty()) return Result::failure("bad_arguments", "text is required.");
            const auto lexicon = document.sequence.narrationLexicon.clone();
            auto holder = std::make_shared<std::shared_ptr<mv::Preview>>();
            return startJob("voice-preview", [resolved, text, lexicon, extra, holder](Job& j) -> juce::var
            {
                auto p = std::make_shared<mv::Preview>();
                p->id = juce::Uuid().toString().substring(0, 8); p->text = text; p->spec = resolved;
                p->result = mv::synthesize(resolved, text, lexicon, extra, [&j](double f) { j.progress = f; return !j.cancel.load(); }, &p->spoken);
                if (p->result.cancelled) throw std::runtime_error("Preview cancelled.");
                if (!p->result.ok) throw std::runtime_error(p->result.error.c_str());
                auto out = mv::resultJson(p->result, 400);
                out.getDynamicObject()->setProperty("previewId", p->id);
                out.getDynamicObject()->setProperty("spokenText", p->spoken);
                out.getDynamicObject()->setProperty("spec", mv::resolvedJson(resolved));
                *holder = p;   // handed to the message thread by the completion callback below (the job queue orders them)
                return out;
            }, [this, holder](const juce::var& out)
            {
                if (auto p = *holder)
                {
                    previews[p->id] = p; previewOrder.push_back(p->id);
                    while (previewOrder.size() > 8) { previews.erase(previewOrder.front()); previewOrder.erase(previewOrder.begin()); }
                }
                if (voicePanel) voicePanel->previewReady(out["previewId"].toString());
            });
        }

        // ---- generation: one job synthesises every target in memory, and only then writes media and places clips, so a
        //      cancel or failure can never leave half a narration in the project ------------------------------------------
        if (name == "movie.voice.generate" || name == "movie.voice.preview.commit")
        {
            if (!session.isValid()) return Result::failure("no_project", "Create or open a project first.");
            struct Target { juce::var segment, extra; mv::Resolved spec; juce::String text; std::shared_ptr<mv::Preview> preview; };
            std::vector<Target> targets;
            if (name == "movie.voice.preview.commit")
            {
                auto it = previews.find(a["previewId"].toString());
                if (it == previews.end()) return Result::failure("unknown_preview", "That preview is no longer held.", "Generate it again with movie.voice.preview.");
                auto spec = object({ { "text", it->second->text }, { "voiceId", juce::String(it->second->spec.voiceId) }, { "modelId", juce::String(it->second->spec.modelId) },
                    { "providerId", juce::String(it->second->spec.providerId) }, { "params", mv::resolvedJson(it->second->spec)["params"] } });
                for (const char* k : { "segmentId", "start", "trackId", "trackName" }) if (a.hasProperty(k)) spec.getDynamicObject()->setProperty(k, a[k]);
                auto seg = upsertNarrationSegment(spec);
                targets.push_back({ seg, arrayOf(seg["pronunciation"]), it->second->spec, it->second->text, it->second });
            }
            else
            {
                std::vector<juce::String> ids;
                if (const auto* specs = a["segments"].getArray())
                    for (const auto& spec : *specs)
                    {
                        auto seg = upsertNarrationSegment(spec);
                        juce::String err;
                        if (!document.edit("narration.apply", object({ { "segment", seg } }), err)) return Result::failure("edit_rejected", err);
                        ids.push_back(seg["id"].toString());
                    }
                if (const auto* sel = a["segmentIds"].getArray()) for (const auto& id : *sel) ids.push_back(id.toString());
                if (ids.empty())
                {
                    const bool all = a["scope"].toString() == "all";
                    if (const auto* list = document.sequence.narration.getArray())
                        for (const auto& seg : *list) { const auto st = segmentView(seg)["state"].toString(); if (all || st != "ready") ids.push_back(seg["id"].toString()); }
                }
                if (ids.empty()) return Result::failure("nothing_to_generate", "Every narration segment is already generated and current.", "Pass scope \"all\" or segmentIds to regenerate.");
                for (const auto& id : ids)
                {
                    const int i = document.sequence.findNarration(id);
                    if (i < 0) return Result::failure("unknown_segment", "Unknown narration segment " + id + ".");
                    auto seg = document.sequence.narration[i];
                    if (a["overrides"].isObject()) { auto over = a["overrides"].clone(); over.getDynamicObject()->setProperty("segmentId", id); seg = upsertNarrationSegment(over); }
                    targets.push_back({ seg, arrayOf(seg["pronunciation"]), resolvedFromSegment(seg), seg["text"].toString(), nullptr });
                }
            }
            const auto lexicon = document.sequence.narrationLexicon.clone();
            const double gap = (double) a.getProperty("gap", 0.6);
            const double cursorStart = a.hasProperty("startAt") ? (double) a["startAt"] : playback.position();
            const juce::String projectId = session.getProjectId();
            const juce::String defaultTrackName = a["trackName"].toString().isNotEmpty() ? a["trackName"].toString() : "Narration";
            return startJob("voice-generate", [targets, lexicon, projectId, cursorStart, gap, defaultTrackName](Job& j) -> juce::var
            {
                const size_t n = targets.size();
                size_t totalChars = 0; for (const auto& t : targets) totalChars += (size_t) std::max(1, t.text.length());
                std::vector<std::shared_ptr<creation::voice::SynthesisResult>> results;
                std::vector<juce::String> spokenTexts;
                double done = 0;
                for (size_t i = 0; i < n; ++i)
                {
                    const auto& t = targets[i];
                    if (t.preview) { results.push_back(std::make_shared<creation::voice::SynthesisResult>(t.preview->result)); spokenTexts.push_back(t.preview->spoken); }
                    else
                    {
                        const double w = (double) std::max(1, t.text.length()) / (double) totalChars;
                        juce::String spoken;
                        auto r = mv::synthesize(t.spec, t.text, lexicon, t.extra, [&](double f) { j.progress = 0.85 * (done + w * f); return !j.cancel.load(); }, &spoken);
                        if (r.cancelled) throw std::runtime_error("Voice generation cancelled. Nothing was written to the project.");
                        if (!r.ok) throw std::runtime_error(("Segment " + t.segment["id"].toString() + " failed: " + juce::String(r.error)).toStdString());
                        results.push_back(std::make_shared<creation::voice::SynthesisResult>(std::move(r)));
                        spokenTexts.push_back(spoken);
                        done += w;
                    }
                    j.progress = 0.85 * (double) (i + 1) / (double) n;
                }
                juce::Array<juce::var> items; double cursor = cursorStart;
                for (size_t i = 0; i < n; ++i)
                {
                    const auto& t = targets[i]; const auto& r = *results[i];
                    auto meta = object({ { "kind", "narration" }, { "segmentId", t.segment["id"] }, { "text", t.text }, { "providerId", t.segment["providerId"] }, { "modelId", t.segment["modelId"] },
                        { "modelVersion", t.segment["modelVersion"] }, { "voiceId", t.segment["voiceId"] }, { "params", t.segment["params"] }, { "pronunciation", t.extra },
                        { "durationSeconds", r.durationSeconds }, { "sampleRate", r.sampleRate }, { "generatedAt", nowIso() } });
                    const auto label = "Narration " + t.segment["id"].toString();
                    const auto media = mv::storeNarrationMedia(projectId, label, r.samples, r.sampleRate, meta, j.cancel, [&](double p) { j.progress = 0.85 + 0.15 * ((double) i + p) / (double) n; });
                    // Timeline position: explicit start, else an existing clip keeps its place (decided when applied), else the running cursor.
                    const bool hasStart = t.segment.hasProperty("start") && movie::finiteNumber(t.segment["start"]);
                    const double start = hasStart ? (double) t.segment["start"] : cursor;
                    cursor = std::max(cursor, start + r.durationSeconds + gap);
                    const auto rj = mv::resultJson(r, 0);
                    auto seg = t.segment.clone(); auto* so = seg.getDynamicObject();
                    so->setProperty("fingerprint", mv::fingerprint(t.text, t.spec, lexicon, t.extra));
                    so->setProperty("spokenText", spokenTexts[i]);
                    so->setProperty("timings", mv::timingsJson(r, 0)); so->setProperty("warnings", rj["warnings"]); so->setProperty("unknownWords", rj["unknownWords"]);
                    so->setProperty("generatedAt", nowIso()); so->setProperty("synthesisSeconds", r.elapsedSeconds); so->setProperty("sampleRate", r.sampleRate);
                    items.add(object({ { "segment", seg }, { "media", media }, { "start", start }, { "hasStart", hasStart }, { "durationSeconds", r.durationSeconds },
                        { "synthesisSeconds", r.elapsedSeconds }, { "realtimeFactor", r.durationSeconds > 0 ? r.elapsedSeconds / r.durationSeconds : 0.0 },
                        { "warnings", rj["warnings"] }, { "unknownWords", rj["unknownWords"] }, { "timings", mv::timingsJson(r, start) } }));
                }
                return object({ { "projectId", projectId }, { "defaultTrackName", defaultTrackName }, { "items", juce::var(items) } });
            }, [this, projectId](const juce::var& result)
            {
                if (session.getProjectId() != projectId || document.sequence.projectId != projectId)
                    throw std::runtime_error("Generation belongs to a different project; it was not applied here.");
                auto next = document.sequence;
                if (const auto* items = result["items"].getArray())
                    for (const auto& it : *items)
                    {
                        movie::Media m; const auto& mj = it["media"];
                        m.id = mj["id"].toString(); m.versionId = mj["versionId"].toString(); m.name = mj["name"].toString(); m.path = mj["path"].toString();
                        m.info = movie::MediaInfo::fromJson(mj["info"]); m.catalogued = true;
                        next.media.push_back(m);
                    }
                document.restore(next.toJson());
                if (const auto* items = result["items"].getArray())
                    for (const auto& it : *items)
                    {
                        auto args = object({ { "segment", it["segment"] }, { "mediaId", it["media"]["id"] }, { "versionId", it["media"]["versionId"] } });
                        const auto& seg = it["segment"];
                        if (seg["trackId"].toString().isNotEmpty()) args.getDynamicObject()->setProperty("trackId", seg["trackId"]);
                        args.getDynamicObject()->setProperty("trackName", seg["trackName"].toString().isNotEmpty() ? seg["trackName"] : result["defaultTrackName"]);
                        const bool hasClip = document.sequence.findClip(seg["clipId"].toString()) >= 0;
                        if (!hasClip || (bool) it["hasStart"]) args.getDynamicObject()->setProperty("start", it["start"]);
                        juce::String err;
                        if (!document.edit("narration.apply", args, err)) throw std::runtime_error(("Could not place narration: " + err).toStdString());
                    }
                changed();
                if (voicePanel) voicePanel->sync();
            });
        }
        return Result::failure("unknown_command", "Unknown voice command " + name + ".");
    }
    catch (const std::exception& e) { return Result::failure("voice_error", e.what()); }
}

void MainComponent::registerVoiceCommands(const std::function<void(const juce::String&, const juce::String&, const juce::String&, creation::agent::Effect, juce::var)>& reg)
{
    using creation::agent::Effect;
    auto str = [](const char* d = "") { return movie::object({ { "type", "string" }, { "description", d } }); };
    auto num = [](const char* d = "") { return movie::object({ { "type", "number" }, { "description", d } }); };
    auto obj = [](const char* d = "") { return movie::object({ { "type", "object" }, { "description", d } }); };
    auto arr = [](const char* d = "") { return movie::object({ { "type", "array" }, { "description", d } }); };
    auto specProps = [&](std::initializer_list<std::pair<juce::Identifier, juce::var>> extra)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty("providerId", str("Provider id (default: first provider)."));
        o->setProperty("modelId", str("Model id (default: an installed model; kokoro-multi-lang-v1_0 preferred for English narration)."));
        o->setProperty("voiceId", str("Voice id from movie.voice.voices (default am_michael)."));
        o->setProperty("params", obj("Provider parameters; names and ranges come from movie.voice.providers (capabilities.params). Only supported ones are accepted."));
        o->setProperty("presetName", str("Start from a saved preset; explicit fields override it."));
        o->setProperty("pronunciation", arr("Extra pronunciation overrides [{word, spoken}] for this request only."));
        for (const auto& e : extra) o->setProperty(e.first, e.second);
        return juce::var(o);
    };
    auto schemaWith = [&](std::initializer_list<std::pair<juce::Identifier, juce::var>> extra, juce::StringArray required = {})
    {
        juce::Array<juce::var> req; for (const auto& r : required) req.add(r);
        return movie::object({ { "type", "object" }, { "properties", specProps(extra) }, { "required", req }, { "additionalProperties", false } });
    };
    reg("movie.voice.providers", "Voice providers and models", "Lists installed voice synthesis providers, their models (install status, version, license), supported parameters and capabilities (pitch/expression/word timings only when really supported), plus the shared models folder.", Effect::read, schemaObj({}));
    reg("movie.voice.voices", "List voices", "Voices of installed models. Filter by gender (female|male), language (en, zh), accent (American, British...). Unavailable voices are hidden unless availableOnly is false.", Effect::read,
        schemaObj({ { "providerId", str() }, { "modelId", str() }, { "gender", str() }, { "language", str() }, { "accent", str() }, { "availableOnly", movie::object({ { "type", "boolean" } }) } }));
    reg("movie.voice.analyze", "Check narration text", "Returns the text the model will actually receive after pronunciation rules and the words it cannot pronounce (add movie.voice.pronunciation.set overrides for those).", Effect::read, schemaWith({ { "text", str("Narration text.") } }, { "text" }));
    reg("movie.voice.preview", "Audition a voice", "Background job: synthesises text with a voice and settings WITHOUT touching the project. Result has previewId, duration, sentence timings, waveform peaks, synthesis speed and warnings. Commit it with movie.voice.preview.commit.", Effect::write, schemaWith({ { "text", str("Text to audition.") } }, { "text" }));
    reg("movie.voice.preview.get", "Get a preview", "Duration, timings and waveform peaks of an audition held in memory.", Effect::read, schemaObj({ { "previewId", str() } }, { "previewId" }));
    reg("movie.voice.preview.list", "List previews", "Auditions currently held (the last 8).", Effect::read, schemaObj({}));
    reg("movie.voice.preview.commit", "Commit a preview to the timeline", "Background job: stores an audition as ordinary audio media and places it. Does not re-synthesise.", Effect::write,
        schemaObj({ { "previewId", str() }, { "segmentId", str("Replace this existing segment's audio instead of creating a new one.") }, { "start", num("Timeline seconds; default after the last narration.") },
                    { "trackId", str() }, { "trackName", str("Dedicated narration track name; created if missing. Default \"Narration\".") } }, { "previewId" }));
    reg("movie.voice.segment.set", "Create or edit a narration segment", "Creates (or updates, with segmentId) a segment of the narration script: text, voice and settings, optional start/track. Saved in the project; no audio is generated until movie.voice.generate. A generated segment whose text or settings change becomes 'stale'.", Effect::write,
        schemaWith({ { "segmentId", str("Existing id to update; omit to create.") }, { "text", str() }, { "start", num("Timeline seconds.") }, { "trackId", str() }, { "trackName", str() }, { "label", str() } }));
    reg("movie.voice.segments", "List narration segments", "All segments with state (draft | ready | stale | unplaced), voice settings, original text, timings, clip placement and warnings.", Effect::read, schemaObj({}));
    reg("movie.voice.segment.get", "Get a narration segment", "One segment with its full metadata.", Effect::read, schemaObj({ { "segmentId", str() } }, { "segmentId" }));
    reg("movie.voice.segment.remove", "Remove a narration segment", "Removes the segment record; removeClip also deletes its audio clip from the timeline.", Effect::destructive,
        schemaObj({ { "segmentId", str() }, { "removeClip", movie::object({ { "type", "boolean" } }) } }, { "segmentId" }));
    reg("movie.voice.generate", "Generate narration", "Background job (poll movie.jobs.get): synthesises segments and, only when all succeed, stores them as audio media and places/refreshes their clips in one undoable step. Without ids it generates every draft or stale segment. "
        "segments[] creates segments inline (same fields as movie.voice.segment.set). Segments without a start are laid out one after another from startAt (default playhead) with `gap` seconds between. Regenerating a segment keeps its clip, position, track and effects; only the audio changes. overrides{text,voiceId,params...} changes the targeted segment first.", Effect::write,
        schemaObj({ { "segmentIds", arr() }, { "segments", arr("Inline segments.") }, { "scope", movie::object({ { "type", "string" }, { "enum", juce::Array<juce::var>{ "pending", "all" } } }) },
                    { "overrides", obj() }, { "startAt", num() }, { "gap", num("Seconds between auto-placed segments; default 0.6.") }, { "trackName", str("Dedicated narration track; default \"Narration\".") } }));
    reg("movie.voice.pronunciation.list", "List pronunciation overrides", "Project overrides plus the built-in glossary.", Effect::read, schemaObj({}));
    reg("movie.voice.pronunciation.set", "Set a pronunciation override", "Makes `word` be spoken as `spoken` (plain respelling; for Kokoro exact phonemes may be written [[...]]). Applies to every generation in this project; existing audio becomes stale.", Effect::write,
        schemaObj({ { "word", str() }, { "spoken", str() }, { "caseSensitive", movie::object({ { "type", "boolean" } }) } }, { "word", "spoken" }));
    reg("movie.voice.pronunciation.remove", "Remove a pronunciation override", "Removes a project pronunciation override.", Effect::write, schemaObj({ { "word", str() } }, { "word" }));
    reg("movie.voice.presets.list", "List voice presets", "Reusable voice configurations shared by the whole suite.", Effect::read, schemaObj({}));
    reg("movie.voice.presets.save", "Save a voice preset", "Saves provider, model, voice, settings and pronunciation entries under a name (suite-wide; Station can use it too).", Effect::write, schemaWith({ { "name", str() } }, { "name" }));
    reg("movie.voice.presets.remove", "Delete a voice preset", "Deletes a saved voice preset.", Effect::destructive, schemaObj({ { "name", str() } }, { "name" }));
    reg("movie.voice.models.install", "Install a voice model", "Background job: downloads a model package into the shared models folder, verifies its checksum and validates it. Offline use afterwards.", Effect::external, schemaObj({ { "modelId", str() } }, { "modelId" }));
    reg("movie.voice.models.remove", "Remove a voice model", "Deletes an installed model package from the shared models folder (shared by every app).", Effect::destructive, schemaObj({ { "modelId", str() } }, { "modelId" }));
}

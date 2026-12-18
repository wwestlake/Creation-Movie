#include "MovieVoice.h"
#include "MovieMedia.h"
#include "MovieProjectMedia.h"
#include <creation/assets/ProjectSession.h>
#include <creation/assets/VfsEntryInputStream.h>
#include <creation/services/SuiteVfsJsonStore.h>
#include <creation/suite/SuiteSettings.h>
#include <creation/suite/SuiteStoragePaths.h>
#include <creation/voice/AudioUtil.h>
#include <creation/voice/SherpaKokoroProvider.h>
#include <mutex>

namespace movie::voice
{
namespace
{
std::mutex registryMutex;
std::unique_ptr<creation::voice::VoiceRegistry> theRegistry;

juce::File computeModelsRoot()
{
    creation::suite::SuiteSettingsStore store;
    juce::String err;
    return creation::suite::getModelsDirectory(store.load(err));
}

std::string str(const juce::var& v) { return v.toString().toStdString(); }

juce::var paramSpecJson(const creation::voice::ParamSpec& p)
{
    return object({ { "id", juce::String(p.id) }, { "label", juce::String(p.label) }, { "unit", juce::String(p.unit) }, { "minimum", p.minimum },
                    { "maximum", p.maximum }, { "default", p.defaultValue }, { "step", p.step }, { "description", juce::String(p.description) } });
}

juce::var voiceJson(const creation::voice::VoiceInfo& v)
{
    return object({ { "id", juce::String(v.id) }, { "name", juce::String(v.name) }, { "gender", juce::String(v.gender) },
                    { "language", juce::String(v.language) }, { "accent", juce::String(v.accent) }, { "locale", juce::String(v.locale) },
                    { "available", v.available }, { "reason", juce::String(v.reason) } });
}
}

juce::File modelsRoot() { return computeModelsRoot(); }

creation::voice::VoiceRegistry& registry()
{
    std::lock_guard<std::mutex> lock(registryMutex);
    if (!theRegistry)
    {
        theRegistry = std::make_unique<creation::voice::VoiceRegistry>();
        theRegistry->add(std::make_shared<creation::voice::SherpaKokoroProvider>(computeModelsRoot()));
    }
    return *theRegistry;
}

void refresh()
{
    std::lock_guard<std::mutex> lock(registryMutex);
    if (theRegistry) for (auto& p : theRegistry->providers()) p->unload();
    theRegistry.reset();
}

juce::var discovery()
{
    juce::Array<juce::var> providers;
    for (const auto& p : registry().providers())
    {
        const auto caps = p->capabilities();
        juce::Array<juce::var> params, models, devices;
        for (const auto& s : caps.params) params.add(paramSpecJson(s));
        for (const auto& d : caps.devices) devices.add(juce::String(d));
        for (const auto& m : p->models())
        {
            juce::Array<juce::var> langs; for (const auto& l : m.languages) langs.add(juce::String(l));
            models.add(object({ { "modelId", juce::String(m.modelId) }, { "name", juce::String(m.displayName) }, { "version", juce::String(m.version) },
                { "status", juce::String(m.status) }, { "statusDetail", juce::String(m.statusDetail) }, { "voiceCount", m.voiceCount },
                { "languages", langs }, { "license", juce::String(m.license) }, { "upstream", juce::String(m.upstream) },
                { "path", juce::String(m.path) }, { "downloadBytes", (juce::int64) m.sizeBytes } }));
        }
        providers.add(object({ { "providerId", juce::String(p->id()) }, { "name", juce::String(p->displayName()) }, { "description", juce::String(p->description()) },
            { "runtimeStatus", juce::String(p->runtimeStatus()) }, { "usable", p->runtimeStatus().empty() },
            { "capabilities", object({ { "params", params }, { "pitch", caps.pitch }, { "expression", caps.expression }, { "wordTimings", caps.wordTimings },
                { "sentenceTimings", caps.sentenceTimings }, { "pronunciationRules", caps.pronunciationRules }, { "cancellable", caps.cancellable },
                { "offline", caps.offline }, { "devices", devices } }) },
            { "models", models } }));
    }
    return object({ { "providers", providers }, { "modelsRoot", modelsRoot().getFullPathName() } });
}

juce::var voices(const juce::var& f)
{
    juce::Array<juce::var> out;
    const auto wantProvider = f["providerId"].toString(), wantModel = f["modelId"].toString(), gender = f["gender"].toString().toLowerCase(),
               language = f["language"].toString().toLowerCase(), accent = f["accent"].toString().toLowerCase();
    const bool availableOnly = f.hasProperty("availableOnly") ? (bool) f["availableOnly"] : true;
    for (const auto& p : registry().providers())
    {
        if (wantProvider.isNotEmpty() && juce::String(p->id()) != wantProvider) continue;
        for (const auto& m : p->models())
        {
            if (m.status != "installed" || (wantModel.isNotEmpty() && juce::String(m.modelId) != wantModel)) continue;
            for (const auto& v : p->voices(m.modelId))
            {
                if (availableOnly && !v.available) continue;
                if (gender.isNotEmpty() && juce::String(v.gender) != gender) continue;
                if (language.isNotEmpty() && juce::String(v.language).toLowerCase() != language) continue;
                if (accent.isNotEmpty() && !juce::String(v.accent).toLowerCase().contains(accent)) continue;
                auto j = voiceJson(v);
                j.getDynamicObject()->setProperty("providerId", juce::String(p->id()));
                j.getDynamicObject()->setProperty("modelId", juce::String(m.modelId));
                out.add(j);
            }
        }
    }
    return juce::var(out);
}

Resolved resolve(const juce::var& spec)
{
    Resolved r;
    r.providerId = str(spec["providerId"]);
    r.modelId = str(spec["modelId"]);
    r.voiceId = str(spec["voiceId"]);
    auto& reg = registry();
    std::shared_ptr<creation::voice::VoiceProvider> provider;
    if (!r.providerId.empty()) { provider = reg.find(r.providerId); if (!provider) throw std::runtime_error("Unknown voice provider '" + r.providerId + "'. Use movie.voice.providers to list them."); }
    else if (!r.modelId.empty()) provider = reg.findByModel(r.modelId);
    else for (const auto& p : reg.providers()) { provider = p; break; }
    if (!provider) throw std::runtime_error("No voice provider is available.");
    r.providerId = provider->id();
    if (!provider->runtimeStatus().empty()) throw std::runtime_error("Voice provider '" + r.providerId + "' is not usable: " + provider->runtimeStatus());
    const auto models = provider->models();
    if (r.modelId.empty())
    {   // Prefer the English-rich 1.0 package for narration when installed; otherwise any installed model.
        for (const auto& pref : { std::string("kokoro-multi-lang-v1_0"), std::string("kokoro-multi-lang-v1_1") })
            for (const auto& m : models) if (m.modelId == pref && m.status == "installed") { r.modelId = pref; break; }
        if (r.modelId.empty()) for (const auto& m : models) if (m.status == "installed") { r.modelId = m.modelId; break; }
        if (r.modelId.empty()) throw std::runtime_error("No voice model is installed. Use movie.voice.models.install.");
    }
    const creation::voice::ModelInfo* model = nullptr;
    for (const auto& m : models) if (m.modelId == r.modelId) model = &m;
    if (!model) throw std::runtime_error("Unknown model '" + r.modelId + "'.");
    if (model->status != "installed") throw std::runtime_error("Model '" + r.modelId + "' is " + model->status + ": " + model->statusDetail);
    const auto vlist = provider->voices(r.modelId);
    if (r.voiceId.empty())
    {
        for (const auto& pref : { std::string("am_michael"), std::string("af_heart"), std::string("af_maple") })
            for (const auto& v : vlist) if (v.id == pref && v.available) { r.voiceId = pref; break; }
        if (r.voiceId.empty()) for (const auto& v : vlist) if (v.available && v.language == "en") { r.voiceId = v.id; break; }
        if (r.voiceId.empty()) throw std::runtime_error("The model has no usable voice.");
    }
    const creation::voice::VoiceInfo* voice = nullptr;
    for (const auto& v : vlist) if (v.id == r.voiceId) voice = &v;
    if (!voice) throw std::runtime_error("Unknown voice '" + r.voiceId + "' in model '" + r.modelId + "'. Use movie.voice.voices.");
    if (!voice->available) throw std::runtime_error("Voice '" + r.voiceId + "' is unavailable: " + voice->reason);
    // Parameters: only ones the provider supports; unknown names are rejected so an agent never believes a control worked.
    const auto caps = provider->capabilities();
    for (const auto& s : caps.params) r.params[s.id] = s.defaultValue;
    if (auto* o = spec["params"].getDynamicObject())
        for (const auto& p : o->getProperties())
        {
            const auto name = p.name.toString().toStdString();
            const auto it = std::find_if(caps.params.begin(), caps.params.end(), [&](const auto& s) { return s.id == name; });
            if (it == caps.params.end())
                throw std::runtime_error("The selected provider does not support '" + name + "'. Supported: " + [&] { std::string l; for (auto& s : caps.params) l += (l.empty() ? "" : ", ") + s.id; return l; }());
            if (!movie::finiteNumber(p.value) || (double) p.value < it->minimum || (double) p.value > it->maximum)
                throw std::runtime_error("Parameter '" + name + "' must be between " + std::to_string(it->minimum) + " and " + std::to_string(it->maximum) + ".");
            r.params[name] = (double) p.value;
        }
    return r;
}

juce::var resolvedJson(const Resolved& r)
{
    auto params = object({});
    for (const auto& [k, v] : r.params) params.getDynamicObject()->setProperty(juce::Identifier(juce::String(k)), v);
    juce::String modelVersion;
    if (auto p = registry().find(r.providerId)) for (const auto& m : p->models()) if (m.modelId == r.modelId) modelVersion = m.version;
    return object({ { "providerId", juce::String(r.providerId) }, { "modelId", juce::String(r.modelId) }, { "modelVersion", modelVersion },
                    { "voiceId", juce::String(r.voiceId) }, { "params", params } });
}

std::vector<creation::voice::PronunciationEntry> lexiconFrom(const juce::var& entries)
{
    std::vector<creation::voice::PronunciationEntry> out;
    if (const auto* a = entries.getArray())
        for (const auto& e : *a)
            if (e["word"].toString().isNotEmpty())
                out.push_back({ str(e["word"]), str(e["spoken"]), (bool) e.getProperty("caseSensitive", false) });
    return out;
}

creation::voice::SynthesisResult synthesize(const Resolved& r, const juce::String& text, const juce::var& projectLexicon, const juce::var& extraLexicon,
                                            const creation::voice::ProgressFn& progress, juce::String* spokenOut)
{
    auto entries = lexiconFrom(extraLexicon);                     // request entries win over project entries
    for (auto& e : lexiconFrom(projectLexicon)) entries.push_back(std::move(e));
    creation::voice::SynthesisRequest req{ text.toStdString(), r.modelId, r.voiceId, r.params };
    creation::voice::PronunciationOptions options;
    if (spokenOut) *spokenOut = juce::String(registry().spokenText(r.providerId, req, entries, options));
    return registry().synthesize(r.providerId, req, entries, options, progress);
}

juce::var timingsJson(const creation::voice::SynthesisResult& res, double offset)
{
    juce::Array<juce::var> a;
    for (const auto& t : res.timings)
        a.add(object({ { "start", offset + t.startSeconds }, { "end", offset + t.endSeconds }, { "text", juce::String(t.text) } }));
    return juce::var(a);
}

juce::var resultJson(const creation::voice::SynthesisResult& res, int peakBuckets)
{
    juce::Array<juce::var> warnings, unknown, peaks;
    for (const auto& w : res.warnings) warnings.add(juce::String(w));
    for (const auto& w : res.unknownWords) unknown.add(juce::String(w));
    if (peakBuckets > 0) for (float p : creation::voice::waveformPeaks(res.samples, peakBuckets)) peaks.add((double) p);
    return object({ { "durationSeconds", res.durationSeconds }, { "sampleRate", res.sampleRate }, { "timings", timingsJson(res, 0) },
        { "warnings", warnings }, { "unknownWords", unknown }, { "synthesisSeconds", res.elapsedSeconds },
        { "realtimeFactor", res.durationSeconds > 0 ? res.elapsedSeconds / res.durationSeconds : 0.0 }, { "peaks", peaks } });
}

juce::var analyze(const Resolved& r, const juce::String& text, const juce::var& projectLexicon, const juce::var& extraLexicon)
{
    auto entries = lexiconFrom(extraLexicon);
    for (auto& e : lexiconFrom(projectLexicon)) entries.push_back(std::move(e));
    creation::voice::SynthesisRequest req{ text.toStdString(), r.modelId, r.voiceId, r.params };
    const auto spoken = registry().spokenText(r.providerId, req, entries, {});
    juce::Array<juce::var> unknown;
    if (auto p = registry().find(r.providerId)) for (const auto& w : p->unknownWords(r.modelId, r.voiceId, spoken)) unknown.add(juce::String(w));
    return object({ { "spokenText", juce::String(spoken) }, { "unknownWords", unknown } });
}

juce::var presets()
{
    juce::String err;
    auto v = creation::services::SuiteVfsJsonStore::loadJson("voice-presets.json", err);
    if (v["presets"].isArray()) return v["presets"];
    return juce::var(juce::Array<juce::var>());
}

bool savePreset(const juce::String& name, const juce::var& preset, juce::String& error)
{
    if (name.trim().isEmpty() || name.length() > 80) { error = "A preset needs a name (up to 80 characters)."; return false; }
    juce::Array<juce::var> list;
    if (const auto* a = presets().getArray()) for (const auto& p : *a) if (p["name"].toString() != name) list.add(p);
    auto entry = preset.clone();
    entry.getDynamicObject()->setProperty("name", name);
    list.add(entry);
    return creation::services::SuiteVfsJsonStore::saveJson("voice-presets.json", object({ { "schema", "djehuti-voice-presets" }, { "version", 1 }, { "presets", juce::var(list) } }), error);
}

bool removePreset(const juce::String& name, juce::String& error)
{
    juce::Array<juce::var> list; bool found = false;
    if (const auto* a = presets().getArray()) for (const auto& p : *a) { if (p["name"].toString() == name) found = true; else list.add(p); }
    if (!found) { error = "No preset named '" + name + "'."; return false; }
    return creation::services::SuiteVfsJsonStore::saveJson("voice-presets.json", object({ { "schema", "djehuti-voice-presets" }, { "version", 1 }, { "presets", juce::var(list) } }), error);
}

// Only entries whose word occurs in the text affect how it sounds; unrelated overrides must not make audio stale.
static juce::var relevantEntries(const juce::String& text, const juce::var& entries)
{
    juce::Array<juce::var> out;
    if (const auto* a = entries.getArray())
        for (const auto& e : *a) if (e["word"].toString().isNotEmpty() && text.containsIgnoreCase(e["word"].toString())) out.add(e);
    return juce::var(out);
}

juce::String fingerprint(const juce::String& text, const Resolved& r, const juce::var& projectLexiconAll, const juce::var& extraLexiconAll)
{
    const auto projectLexicon = relevantEntries(text, projectLexiconAll), extraLexicon = relevantEntries(text, extraLexiconAll);
    return juce::String::toHexString(juce::String(text + "|" + juce::String(r.providerId) + "|" + juce::String(r.modelId) + "|" + juce::String(r.voiceId) + "|"
        + juce::JSON::toString(resolvedJson(r)["params"], true) + "|" + juce::JSON::toString(projectLexicon, true) + "|" + juce::JSON::toString(extraLexicon, true)).hashCode64());
}

juce::var storeNarrationMedia(const juce::String& projectId, const juce::String& displayName, const std::vector<float>& samples, int sampleRate,
                              const juce::var& meta, std::atomic<bool>& cancel, const std::function<void(double)>& progress)
{
    const auto scratch = creation::suite::getCurrentScratchDirectory();
    if (scratch == juce::File()) throw std::runtime_error("The suite storage root is not configured; cannot stage generated speech.");
    scratch.createDirectory();
    const juce::String mediaId = juce::Uuid().toString();
    const auto safe = displayName.replaceCharacters("\\/:*?\"<>|", "_________");
    const auto wav = scratch.getChildFile("narration-" + mediaId + ".wav");
    std::string err;
    if (!creation::voice::writeWav16(wav.getFullPathName().toStdString(), samples, sampleRate, err)) throw std::runtime_error(err);
    struct Cleanup { juce::File f; ~Cleanup() { f.deleteFile(); } } cleanup{ wav };
    const juce::String logicalPath = "Media/" + mediaId + "_" + safe + ".wav";

    creation::suite::SuiteSettingsStore store;
    juce::String error;
    creation::assets::ProjectSession workerSession;
    if (!creation::assets::ProjectSession::open(store.load(error), projectId, workerSession, error))
        throw std::runtime_error(("Could not open the project to store narration: " + error).toStdString());
    if (!workerSession.writeEntryFromFile(logicalPath, wav, error, 0, [&](double p) { if (progress) progress(p * 0.8); return !cancel.load(); }))
        throw std::runtime_error((error.isNotEmpty() ? error : "VFS upload of narration failed.").toStdString());
    auto stream = creation::assets::openVfsEntryStream(projectId, logicalPath);
    movie::MediaReader probe(std::move(stream), safe + ".wav", movie::MediaReader::Kind::probe, &cancel);
    movie::Media media{ mediaId, mediaId, displayName + ".wav", logicalPath, probe.info() };
    auto asset = movie::describeProjectMedia(media);
    asset.fileSizeBytes = wav.getSize();
    asset.sourceTool = "Voice synthesis";
    asset.details.set("narration", juce::JSON::toString(meta, true));
    workerSession.upsertAssetDescriptor(asset);
    if (!workerSession.commit(error)) throw std::runtime_error(error.toStdString());
    if (progress) progress(1.0);
    return object({ { "id", mediaId }, { "versionId", mediaId }, { "name", media.name }, { "path", logicalPath }, { "info", probe.info().toJson() } });
}
}

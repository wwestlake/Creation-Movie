#pragma once
// Movie's narration layer over the suite's shared voice synthesis (shared/VoiceSynthesis). Everything here is app glue:
// spec resolution, JSON for the agent API, presets, previews and writing generated speech into the project as ordinary
// audio media. The synthesis engines themselves live in the shared library. See docs/VOICE_SYNTHESIS.md.
#include "MovieDocument.h"
#include <creation/voice/VoiceRegistry.h>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace movie::voice
{
// A fully resolved synthesis request: provider, model, voice and the parameter values actually used.
struct Resolved
{
    std::string providerId, modelId, voiceId;
    std::map<std::string, double> params;
};

// A generated-but-not-yet-committed clip of speech (audition). Lives in memory only; commit places it in the project.
struct Preview
{
    juce::String id, text, spoken;
    Resolved spec;
    creation::voice::SynthesisResult result;
};

// Process-wide registry with the providers this app ships. Re-reads the shared models location from suite settings.
creation::voice::VoiceRegistry& registry();
void refresh();                                   // call after the models folder or installed models change
juce::File modelsRoot();                          // the shared models folder (outside the app and every project)

juce::var discovery();                            // providers, capabilities, models, runtime status
juce::var voices(const juce::var& filter);        // {providerId?, modelId?, gender?, language?, accent?, availableOnly?}

// Fill defaults and validate. Throws std::runtime_error with a plain-language message (unknown voice, model not installed...).
Resolved resolve(const juce::var& spec);
juce::var resolvedJson(const Resolved&);

std::vector<creation::voice::PronunciationEntry> lexiconFrom(const juce::var& entries);
// Synthesise with project pronunciation entries + the entries given inline in the request.
creation::voice::SynthesisResult synthesize(const Resolved&, const juce::String& text, const juce::var& projectLexicon,
                                            const juce::var& extraLexicon, const creation::voice::ProgressFn&, juce::String* spokenOut = nullptr);
juce::var resultJson(const creation::voice::SynthesisResult&, int peakBuckets);
juce::var timingsJson(const creation::voice::SynthesisResult&, double offsetSeconds);

// Words the model cannot pronounce / the text it will actually receive.
juce::var analyze(const Resolved&, const juce::String& text, const juce::var& projectLexicon, const juce::var& extraLexicon);

// Reusable presets (voice + settings + pronunciation), stored once for the whole suite in the VFS (voice-presets.json).
juce::var presets();
bool savePreset(const juce::String& name, const juce::var& preset, juce::String& error);
bool removePreset(const juce::String& name, juce::String& error);

// Stable fingerprint of what a segment would sound like; stored at generation and compared later to flag stale audio.
juce::String fingerprint(const juce::String& text, const Resolved&, const juce::var& projectLexicon, const juce::var& extraLexicon);

// Write generated speech into the project as ordinary audio media (16-bit WAV in the VFS, catalogued with its narration
// metadata). Runs on a worker thread. Returns {id, versionId, name, path, info}.
juce::var storeNarrationMedia(const juce::String& projectId, const juce::String& displayName, const std::vector<float>& samples,
                              int sampleRate, const juce::var& narrationMetadata, std::atomic<bool>& cancel,
                              const std::function<void(double)>& progress);
}

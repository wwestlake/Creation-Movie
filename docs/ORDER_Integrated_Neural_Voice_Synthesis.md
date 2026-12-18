# Djehuti Movie: Engineering Order. Integrated Neural Voice Synthesis

Recorded 2026-12-04 from the owner's order. Status: **implemented and verified 2026-12-04** (see VOICE_NARRATION.md and docs/architecture/Voice-Synthesis.md). Panel UI not visually verified.

## 1. Objective

Integrate high-quality, locally executed neural voice synthesis into Djehuti Movie, enabling both human users and autonomous agents to produce professional narration directly within a Movie project.

The system must operate without external subscription services, API charges or mandatory internet connectivity after installation of the required models.

The immediate production requirement is narration for the Djehuti Suite showcase video library.

## 2. Selected technology

Use Kokoro-82M through the Sherpa-ONNX native inference runtime as the initial voice synthesis provider.

Reference resources:

- Sherpa-ONNX: https://github.com/k2-fsa/sherpa-onnx
- Kokoro model and voice samples: https://huggingface.co/onnx-community/Kokoro-82M-ONNX
- Native API documentation: https://k2-fsa.github.io/sherpa/onnx/c-api/html/tts.html

Investigate and verify the current compatible runtime and model packages before integration.

Prefer native C/C++ integration without requiring a separate Python environment or externally hosted inference service.

## 3. Shared voice synthesis architecture

Implement voice synthesis as a shared suite capability rather than embedding the inference implementation exclusively within Movie.

The architecture must accommodate additional synthesis providers in the future, including more expressive models such as Qwen3-TTS.

Station must be able to consume the same underlying synthesis capability when its integration is undertaken.

Provider-specific capabilities must be discoverable so applications can expose the controls supported by the selected provider.

Do not implement Station integration under this order.

## 4. Movie voice synthesis interface

Provide an integrated voice synthesis interface supporting:

- Multiline narration script entry and editing.
- Available voice enumeration and selection.
- Male and female voices.
- Available languages and regional accents.
- Adjustable speaking rate.
- Pitch, expression and other delivery controls where supported by the selected provider.
- Pronunciation overrides for technical terminology, product names and acronyms.
- Voice preview and audition.
- Generation progress and cancellation.
- Audio waveform preview.
- Generation of complete scripts or individual narration segments.
- Reusable voice configuration presets.

Allow users to audition different voices and delivery settings before committing generated audio to the project.

Do not present unsupported provider capabilities as functional controls.

## 5. Timeline and media integration

Generated speech must become ordinary Movie audio media, compatible with the existing editing and production architecture.

Support:

- Insertion at the current playhead position.
- Placement on a selected audio track.
- Creation of a dedicated narration track.
- Generation of multiple narration segments at specified timeline positions.
- Normal audio editing, trimming, splitting, movement, fades, effects and mixing.
- Regeneration of individual narration segments without requiring regeneration of the entire narration track.

Preserve the original narration text, selected provider, model, voice and synthesis settings as associated project metadata.

Generated audio and associated project data must use the established Movie media and VFS persistence mechanisms.

Generated narration must remain playable and editable without requiring the synthesis model to be loaded.

## 6. Autonomous agent interface

Expose the voice synthesis functionality through the existing Movie agent command architecture.

Agents must be able to:

- Discover installed synthesis providers and models.
- Enumerate available voices and their capabilities.
- Query supported synthesis parameters.
- Create and modify narration scripts.
- Generate preview audio.
- Generate narration asynchronously.
- Monitor generation progress and completion.
- Cancel generation jobs.
- Retrieve generated audio duration and media references.
- Place generated narration at specified timeline positions.
- Regenerate individual narration segments.
- Save and reuse voice presets.

Expose timing information where supported by the synthesis provider.

An autonomous production agent must be able to create, position, edit and mix a complete narration track without requiring human interaction with the Movie interface.

## 7. Model installation and management

Provide a practical mechanism for installing and managing supported voice models.

Requirements include:

- Downloadable model packages.
- Installed model discovery.
- Model version identification.
- Installation status and validation.
- Clear reporting of missing or incompatible model files.
- Shared model storage accessible to participating suite applications.
- Offline operation following installation.

Avoid duplicating large model files between applications.

Preserve applicable upstream license notices and document the dependencies.

## 8. Performance and reliability

Voice synthesis must not block the Movie user interface.

Use asynchronous generation with appropriate progress reporting, cancellation and error recovery.

Support CPU execution as the baseline. Hardware acceleration may be supported where available and technically appropriate.

Handle long narration scripts reliably, including segmentation and assembly of generated speech where necessary.

A failed synthesis operation must not damage the Movie project or prevent normal project saving and application exit.

## 9. Production verification

Use the existing DCAD robotic dune buggy showcase as the initial practical verification project.

Demonstrate:

1. Selection and audition of several available voices.
2. Generation of professional technical narration.
3. Placement of narration segments at appropriate scene positions.
4. Regeneration of an individual segment using modified text or delivery settings.
5. Mixing narration with other audio tracks.
6. Saving and reopening the Movie project.
7. Rendering a completed narrated video.
8. Execution of the same production workflow through the autonomous agent interface.

Preserve the existing annotated and clean showcase videos. Produce the narrated demonstration as an additional version.

Evaluate actual speech quality, technical pronunciation, generation performance and audio integration.

## 10. Documentation

Document:

- Shared synthesis architecture.
- Provider interface.
- Kokoro and Sherpa-ONNX integration.
- Model installation and management.
- Movie user interface.
- Agent commands and schemas.
- Narration persistence and regeneration.
- Future provider integration procedures.
- Future Station integration requirements.

## 11. Scope and engineering authority

The engineering agent retains discretion over implementation details, interface layout, dependency management and internal architecture consistent with the existing suite.

Kokoro through Sherpa-ONNX is the initial selected implementation. If investigation identifies a materially superior technical alternative, report the findings before changing providers.

Do not expand this order into unrelated Movie enhancements, Station integration, voice cloning, character dialogue systems or general-purpose conversational agents.

## 12. Completion

Complete the implementation, build and practical production verification.

Report:

- Implemented capabilities.
- Installed models and available voices.
- Measured synthesis performance.
- Agent interface additions.
- Demonstration video location.
- Known limitations.
- Documentation locations.

The intended outcome is a production-ready local narration capability that autonomous agents can immediately use to produce Djehuti Suite showcase videos.

---

## Investigation findings (2026-12-04, section 2)

Sources: GitHub release API for k2-fsa/sherpa-onnx, the sherpa-onnx docs (Kokoro page, C API structs).

**Runtime.** Latest Sherpa-ONNX is v2.0.3 (2026-11-22). Prebuilt Windows x64 shared-library packages with TTS exist for Debug
(`sherpa-onnx-v2.0.3-win-x64-shared-MD-Debug-lib.tar.bz2`, 17 MB), Release (`...-MD-Release-lib.tar.bz2`, 7 MB) and
MinSizeRel; `-no-tts` variants must not be used. Native C API, no Python needed. License terms and the exact contents of
the `-lib` packages are to be confirmed from the package itself after download.

**Models** (release tag `tts-models`): `kokoro-multi-lang-v1_1.tar.bz2` 347 MB (103 speakers, Chinese + English),
`kokoro-multi-lang-v1_0.tar.bz2` 333 MB (54 speakers: 20 US English, 8 UK English, plus Spanish, French, Hindi, Italian, Japanese,
Portuguese, Chinese), int8 variants 140 MB / 126 MB, `kokoro-en-v0_19` 304 MB (11 English speakers). 24 kHz mono output.
Speaker gender/accent are not labelled by the docs; they are inferred from the name prefix (af/am US, bf/bm UK; f/m gender).

**What the C API supports for Kokoro.** Speaker id, speed (`length_scale` / `GenerationConfig.speed`), silence scale between
sentences, a progress callback and a generated-audio callback (cancel-by-return-value semantics still to verify in the header),
`lexicon` file plus `rule_fsts`/`rule_fars` text rules, and pre-phonemized input (`phoneme_codepoints`/`tokens`) for exact pronunciation control.
Provider is a string (`cpu`; GPU provider values unverified).

**Not supported (must not appear as controls):** pitch, expression/emotion, and per-word or per-phoneme timestamps (the result is samples,
count and sample rate only). Timing for narration will be segment-level (measured from the generated audio) unless the forced-alignment
API proves usable.

**Alternative technology.** None found that is materially superior for the baseline requirement; Qwen3-TTS remains the future expressive provider.

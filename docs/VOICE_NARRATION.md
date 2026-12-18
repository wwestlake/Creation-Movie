# Djehuti Movie: Voice narration

Movie's use of the suite's shared voice synthesis (architecture, providers, models and licenses:
`docs/architecture/Voice-Synthesis.md`). Written 2026-12-04.

## 1. Model of the feature

Narration is a list of **segments** stored in the project (`Sequence.narration`, saved in `Project/movie-state.json`). A segment is
one piece of script with its voice and settings. Generating a segment produces **ordinary audio media** (16-bit mono WAV, 24 kHz,
in the project's VFS `Media/` folder, catalogued as an audio asset) and an **ordinary audio clip** on a track, so everything
that works on audio works on narration: trim, split, move, gain, track effects, transitions, mixing, render. Playback and render
never load a synthesis model.

Segment fields: `id, text, providerId, modelId, modelVersion, voiceId, params{}, pronunciation[], presetName, start, trackId,
trackName, clipId, mediaId, mediaVersionId, durationSeconds, timings[{start,end,text}], warnings[], unknownWords[], fingerprint,
generatedAt, synthesisSeconds, sampleRate`. The media asset also carries the same narration metadata in its catalog details.
Project pronunciation overrides are `Sequence.narrationLexicon` `[{word, spoken, caseSensitive}]`.

State (computed on read): `draft` (no audio yet), `ready`, `stale` (text, voice, settings or a relevant pronunciation override
changed since generation), `unplaced` (audio exists, clip was deleted). The fingerprint covers text, provider, model, voice,
parameters and only those pronunciation entries whose word occurs in the text.

**Regeneration** replaces the audio of a segment in place: the clip keeps its id, track, position, gain and track effects; its
source becomes the new media (old media stays in the project catalog). It is one undoable step.

**Safety.** A generation job synthesises everything in memory first; media is written and clips are placed only after every
segment succeeded, in one pass. Cancel or failure leaves the project untouched. Failed jobs never block saving or exit.

## 2. Voice panel (UI)

Dock panel "Voice" (right zone). Every button runs the same `movie.voice.*` command an agent would use.

* Script editor (multi-line); blank line separates paragraphs.
* Model, gender, language/accent and voice lists (installed models only; unavailable voices hidden).
* Delivery sliders **generated from the provider's capabilities** (Kokoro: rate, sentence pause, paragraph pause). A note states
  that pitch and expression are not offered because the engine has none.
* Pronunciation overrides for this project: `word = spoken` per line ("Apply pronunciation"). Plain respelling, or exact phonemes
  in `[[...]]` for Kokoro.
* Voice presets (save, apply, delete): shared by the whole suite (`voice-presets.json`).
* **Audition** (background job, progress in the status line, **Cancel**), **Play / stop audition**, waveform of the audition with a
  moving playhead. Auditions are held in memory only.
* **Add to timeline at playhead** (commits the audition without re-synthesising, or generates), **Generate whole script**
  (paragraphs become segments, laid out one after another), **Save as segment**, segment list with state and position,
  **Regenerate selected segment** (uses the editor's text and settings), **Remove selected segment** (also removes its clip).
* Model status and the shared models folder; "Install ..." appears when a package is missing.

The panel was compiled and started without error; its layout and clicks have **not** been visually verified (computer-use cannot
drive this dev build). All behaviour below was exercised through the agent commands, which the panel calls.

## 3. Agent commands

All under `/v1/commands/movie.voice.*` (asynchronous: poll `/v1/requests/<id>`; jobs: `movie.jobs.get`). Discovery and read commands
work while a job runs; everything else returns `job_busy`.

| Command | Kind | Purpose |
| --- | --- | --- |
| `movie.voice.providers` | read | providers, capabilities (params with ranges, pitch/expression/word-timing flags), models with status/version/license/path, models folder |
| `movie.voice.voices` `{providerId?, modelId?, gender?, language?, accent?, availableOnly?}` | read | voices of installed models |
| `movie.voice.analyze` `{text, ...spec}` | read | text the model will receive after rules and the words it cannot pronounce |
| `movie.voice.preview` `{text, voiceId?, modelId?, params?, presetName?, pronunciation?}` | job | audition without touching the project; result: `previewId, durationSeconds, timings, peaks[400], warnings, unknownWords, synthesisSeconds, realtimeFactor, spokenText` |
| `movie.voice.preview.get` / `.list` | read | held auditions (last 8) |
| `movie.voice.preview.commit` `{previewId, segmentId?, start?, trackId?, trackName?}` | job | store an audition as media and place it |
| `movie.voice.segment.set` `{segmentId?, text, voice/settings, start?, trackId?, trackName?}` | write | create or edit a draft segment (no audio) |
| `movie.voice.segments`, `.segment.get` | read | segments with state, settings, timings, placement |
| `movie.voice.segment.remove` `{segmentId, removeClip?}` | write | remove segment (and clip) |
| `movie.voice.generate` `{segmentIds? \| segments[]? \| scope:"pending"\|"all", overrides?, startAt?, gap?, trackName?}` | job | generate and place. Default: every draft/stale segment. Segments without `start` are laid out sequentially from `startAt` (default playhead) with `gap` s (default 0.6). `overrides` edits the targeted segment (e.g. new text/voice/rate) before regenerating. Result `items[]`: segment, media ref, `start`, `durationSeconds`, `synthesisSeconds`, `realtimeFactor`, warnings, absolute `timings` |
| `movie.voice.pronunciation.list/.set/.remove` | read/write | project overrides and the built-in glossary |
| `movie.voice.presets.list/.save/.remove` | read/write | suite-wide presets |
| `movie.voice.models.install` `{modelId}` / `.remove` | job/write | download+verify+validate / delete a model package |

Parameters not supported by the selected provider are **rejected** with the list of supported ones (an agent never believes an
unsupported control worked). Out-of-range values are rejected with the range.

Typical unattended workflow: `providers` -> `voices` -> `preview` (audition) -> `pronunciation.set` for any `unknownWords` ->
`generate {segments:[{text,start,voiceId}...], trackName:"Narration"}` -> poll `movie.jobs.get` -> `segments` to verify ->
`timeline.levels` / track effects to mix -> `project.save` -> `export`.

## 4. Verification on the DCAD buggy showcase (2026-12-04)

Project "RoboBuggy V2 - LagDaemon Demo". Everything driven through the agent API:

1. Auditioned 6 voices on a 42-word technical passage (am_michael, bm_george, af_heart, bf_emma, am_adam; af_maple from v1.1).
2. Generated a 10-segment narration (about 60 s of speech) on a new "Narration" track, each segment placed at its scene start
   (1.0, 8.5, 17.5, ... 140.5 s) with voice `am_michael`.
3. The first run reported "Arduino cannot be pronounced" (unknown word). Added the override `[[ɑɹdwˈinO]]`; only the one affected
   segment became `stale`; regenerated it. Its clip id and position were unchanged.
4. Regenerated segment n09 with different text and rate 0.92 via `overrides`; clip, track and start kept.
5. Mixed with a second audio source: a synthetic quiet pad ("Music" track, clip gain 0.22) under the narration.
6. Saved, closed Movie, reopened the project: all 10 segments `ready` and placed at the same positions.
7. Rendered range 0 to 147 s to `D:\000 Djehuti Suite Show Case\DCAD\RoboBuggy_V2_Narrated.mp4` (H.264 + AAC, 18.9 MB).
   The existing `RoboBuggy_V2_Annotated.mp4` and `RoboBuggy_V2_Clean.mp4` were not touched.
8. Every step above used `movie.voice.*`, `movie.timeline.*`, `movie.project.*` and `movie.export` only.

Measured (this machine, CPU, Release Sherpa DLLs, 4 threads): synthesis speed about 0.65 to 0.7x real time for warm single
sentences (1.4 s of compute for 2 s of speech), 0.9 to 1.4x for the first call (model load about 3 s), model v1.1 slower than
v1.0 (1.37x vs 1.21x on the same first call). The 60 s narration took about 45 s to synthesise. Not measured: int8 variants,
more threads, GPU.

Quality: I cannot listen to audio. Objective checks only: no skipped words after the front end and glossary (test
`creation_suite_voice_tests`), speech rate about 2.7 words/s on the audition passage (natural range), timings consistent. Voice
quality, naturalness and technical pronunciation need a human listen; the audition files can be regenerated with `movie.voice.preview`.

## 5. Known limitations

* No pitch, expression or word-level timing (the engine has none); timing is per sentence.
* English and Mandarin only; other Kokoro languages are listed as unavailable (no front end in Sherpa 2.x).
* Kokoro 1.1 has no English male voice; for English narration use `kokoro-multi-lang-v1_0` (default when installed).
* Number handling is English only; years are read as plain numbers ("2026" = two thousand twenty six).
* Synthesis is slower than real time on first use; long scripts take minutes. CPU only.
* Only one background job at a time (Movie-wide rule); voice generation blocks other edits while it runs.
* The Voice panel UI is not visually verified.
* Regeneration leaves the previous audio as an unused media item in the project catalog.

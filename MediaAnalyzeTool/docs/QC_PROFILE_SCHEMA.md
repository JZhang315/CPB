# MATS QC profile schema

QC profiles are JSON documents consumed by `mats::qc::QcProfile` / `mats::qc::QcEngine`
(`libs/mats_qc`). They describe the delivery requirements a media file has to meet.
Bundled examples live in `profiles/*.json`. All values there are *typical* requirements
collected from public delivery specifications; they are **not** copies of any official
specification. Always verify against the actual delivery spec of the broadcaster/platform.

Rules:

* Unknown keys are rejected (typo protection). All sections and keys are optional unless
  stated otherwise; a missing key means "not checked".
* Lists (`codecs`, `resolutions`, ...) are *allowed values*: the measured value must match
  one entry. An empty list means "any".
* Bitrates are in kbit/s, durations in seconds, loudness in LUFS/LU, true peak in dBTP.

```jsonc
{
  "name": "string (required)",
  "description": "string",
  "version": "string or number",

  "container": {
    "allowed": ["mpegts", "mp4", "mov", "matroska", "webm", "mxf", "avi", "mpeg"]
    // matched against the FFmpeg format name (comma separated lists such as
    // "mov,mp4,m4a,3gp,3g2,mj2" match if any token matches). Aliases: ts=mpegts, mkv=matroska.
  },

  "video": {
    "required": true,                 // fail when the file has no video stream (default true)
    "codecs": ["h264", "hevc", "mpeg2video", "av1", "vvc", "prores", "vp9"],
    "profiles": ["High", "Main 10"],  // substring match on the codec profile name
    "maxLevel": 4.2,                  // decimal level; H.264 level_idc/10 and HEVC level_idc/30 are compared
    "resolutions": [                  // exact sizes and/or ranges (0 or missing = unconstrained)
      { "width": 1920, "height": 1080 },
      { "minWidth": 320, "maxWidth": 1920, "minHeight": 240, "maxHeight": 1080 }
    ],
    "frameRates": [25, 50, 29.97],    // compared with "frameRateTolerance" (absolute fps, default 0.01)
    "frameRateTolerance": 0.01,
    "scanType": "progressive",        // progressive | interlaced | any (default any)
    "bitDepths": [8, 10],
    "chromaFormats": ["4:2:0", "4:2:2", "4:4:4"],
    "bitrateMin": 2000,               // kbit/s, stream bitrate when known (otherwise container bitrate)
    "bitrateMax": 80000,
    "maxGop": 250,                    // frames; only checked when the GOP size is known
    "colorPrimaries": [1, 9],         // ISO/IEC 23001-8 codes (1 = BT.709, 9 = BT.2020)
    "colorTransfer": [1, 14, 16, 18], // 16 = PQ, 18 = HLG
    "colorMatrix": [1, 9, 10],
    "durationMin": 1,                 // seconds (file duration)
    "durationMax": 7200
  },

  "audio": {
    "required": true,
    "codecs": ["aac", "ac3", "eac3", "mp2", "mp3", "opus", "pcm_s16le", "pcm_s24le"],
    "channels": [2, 6, 8],
    "sampleRates": [48000],
    "bitDepths": [16, 24],            // only checked when the stream reports a bit depth (PCM)
    "bitrateMin": 96,
    "bitrateMax": 1024,
    "loudness": {
      "targetLufs": -23.0,            // integrated loudness target (BS.1770-4, gated)
      "toleranceLu": 1.0,             // |measured - target| <= tolerance passes
      "maxTruePeakDbtp": -1.0,        // maximum true peak (4x oversampled)
      "maxLra": 20.0,                 // maximum loudness range (EBU Tech 3342)
      "maxShortTermLufs": -18.0,      // maximum short-term loudness (3 s)
      "maxMomentaryLufs": -15.0       // maximum momentary loudness (400 ms)
    },
    "silence": {
      "maxDurationSec": 2.0,          // longest allowed silence inside the programme
      "startMaxSec": 1.0,             // allowed silence at the very start (lead-in)
      "endMaxSec": 1.0                // allowed silence at the very end (tail)
    },
    "clipping": { "maxCount": 0 }     // allowed number of clipping runs (>= 3 consecutive full-scale samples)
  },

  "detectors": {
    "black":  { "maxDurationSec": 2.0, "startMaxSec": 1.0, "endMaxSec": 1.0, "lumaThreshold": 0.10 },
    "freeze": { "maxDurationSec": 2.0 },
    "levels": { "maxIllegalFraction": 0.01 },   // fraction of luma samples outside 16..235 (scaled) per frame
    "letterbox": { "allowed": true },           // false: sustained letterbox/pillarbox bars > 8 px fail
    "aspect": {                                 // aspect ratio / active picture area (AspectDetector), optional
      "enabled": false,                         // default false: detector not run, no "aspect" item
      "minDurationSec": 2.0,                    // aspect errors shorter than this are ignored (default 2 s)
      "allowLetterbox": true,                   // false: any sustained letterbox is an aspect error
      "allowPillarbox": true                    // false: any sustained pillarbox is an aspect error
    }
  },

  "timing": {
    "avSyncMaxMs": 40,       // |first audio pts - first video pts| and end-of-file drift
    "durationMatchMs": 500   // |video duration - audio duration|
  }
}
```

## How the engine maps requirements to report items

| Item id                    | Category  | Rule                                                         |
|----------------------------|-----------|--------------------------------------------------------------|
| `container.format`         | Container | container name in `container.allowed`                        |
| `duration`                 | Container | `video.durationMin/Max`                                      |
| `video.present`            | Video     | `video.required`                                             |
| `video.codec`, `video.profile`, `video.level` | Video | `codecs`, `profiles`, `maxLevel`                 |
| `video.resolution`         | Video     | `resolutions` (exact or range)                               |
| `video.frameRate`          | Video     | `frameRates` +/- `frameRateTolerance`                        |
| `video.scanType`           | Video     | `scanType`                                                   |
| `video.bitDepth`, `video.chroma` | Video | `bitDepths`, `chromaFormats`                               |
| `video.bitrate`            | Video     | `bitrateMin/Max`                                             |
| `video.gop`                | Video     | `maxGop`                                                     |
| `video.color`              | Video     | `colorPrimaries/colorTransfer/colorMatrix`                   |
| `audio.present`, `audio.codec`, `audio.channels`, `audio.sampleRate`, `audio.bitDepth`, `audio.bitrate` | Audio | audio section |
| `loudness.integrated`      | Loudness  | `targetLufs` +/- `toleranceLu`                               |
| `loudness.truePeak`        | Loudness  | `maxTruePeakDbtp`                                            |
| `loudness.range`           | Loudness  | `maxLra`                                                     |
| `loudness.maxShortTerm`, `loudness.maxMomentary` | Loudness | `maxShortTermLufs`, `maxMomentaryLufs`          |
| `silence.max`, `silence.start`, `silence.end` | Detector | `audio.silence.*`                                  |
| `clipping`                 | Detector  | `audio.clipping.maxCount`                                    |
| `black.max`, `black.start`, `black.end` | Detector | `detectors.black.*`                                     |
| `freeze.max`               | Detector  | `detectors.freeze.maxDurationSec`                            |
| `levels.illegal`           | Detector  | `detectors.levels.maxIllegalFraction` (any sustained segment) |
| `letterbox`                | Detector  | `detectors.letterbox.allowed`                                |
| `aspect`                   | Detector  | `detectors.aspect.*` (only when enabled): any aspect error segment >= `minDurationSec` fails |
| `decode.errors`            | Video     | any decode error fails                                       |
| `timing.frames`            | Timing    | dropped/duplicated frames (warning)                          |
| `timing.avSync`            | Timing    | `avSyncMaxMs`                                                |
| `timing.durationMatch`     | Timing    | `durationMatchMs`                                            |
| `audio.errors`             | Audio     | DC offset / imbalance / phase / dropouts / gaps (warning)    |

Severity semantics: `pass`, `info` (measured, no requirement), `warning` (requirement missing
information or soft violation), `fail`. The overall result is `fail` if any item fails,
`warning` if any item warns, otherwise `pass`.

A "start" segment is one beginning within 0.5 s of the stream start; an "end" segment ends
within 0.5 s of the stream end. Those are checked against `startMaxSec` / `endMaxSec`; all
other segments against `maxDurationSec`.

## Aspect ratio / active picture area (`detectors.aspect`)

When enabled, `mats::qc::AspectDetector` measures letterbox/pillarbox/windowbox bars per frame
(per-row/column fraction of samples at broadcast black, Y <= 32 on the 8-bit scale, scaled for the
bit depth; symmetric bars only; per-side median over 15 frames; fully black frames skipped) and
derives the active-area aspect ratio from the coded display aspect ratio (width/height x SAR).
A sustained aspect error fails the `aspect` item; time ranges list the error segments.

Aspect errors:

* `unexpected_windowbox` – bars on all four sides ("postage stamp").
* `letterbox_not_allowed` / `pillarbox_not_allowed` – `allowLetterbox` / `allowPillarbox` is false.
* `afd_full_frame_but_bars`, `afd_mismatch` – only when the caller supplies the signalled AFD
  (`QcEngine::setSignalledAspect`); decoded frames do not carry AFD, so file-based QC without
  that call cannot check AFD consistency. 2.39:1 / 1.85:1 film letterboxed inside a 16:9 area is
  not an AFD error.

Not detectable from pixels: anamorphically stretched or squeezed pictures (e.g. 4:3 content
stretched to fill a 16:9 frame without pillarbox bars).

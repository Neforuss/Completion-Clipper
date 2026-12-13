# Completion Clipper

Geode mod for Geometry Dash. Saves an OBS **Replay Buffer** clip of every level completion: sized to the level, timed to include the endscreen and level stats, checked against list guidelines (Pointercrate preset).

| | |
|---|---|
| GD | 2.2081 (Geode 5.11.2), 2.2091 (Geode 6.1.0) |
| Platforms | Windows, Android (OBS on a PC); macOS/iOS build via CI |
| OBS | 28+ (obs-websocket v5 built in) |

## Download
**Latest: [v1.0.6](https://github.com/Neforuss/completion-clipper/releases/latest)** · [all releases](https://github.com/Neforuss/completion-clipper/releases)

| GD version | Geode | File |
|---|---|---|
| 2.2081 | 5.11.2 | [**Download**](https://github.com/Neforuss/completion-clipper/releases/download/v1.0.6/neforus.completion-clipper-v1.0.6-gd2.2081.geode) |
| 2.2091 | 6.1.0 | [**Download**](https://github.com/Neforuss/completion-clipper/releases/download/v1.0.6/neforus.completion-clipper-v1.0.6-gd2.2091.geode) |

Put the file in `<GD folder>/geode/mods/` (remove any older copy first). Each file contains Windows + Android builds.

## OBS setup
1. Tools > WebSocket Server Settings: enable; copy port + password into mod settings.
2. Settings > Output > Replay Buffer: enable.
3. Pointercrate: Output mode Advanced; mic on its own recorded track (Edit > Advanced Audio Properties).

## Features
- Connects to OBS over WebSocket; optional OBS auto-launch (ask / auto on level page / on game launch).
- Replay buffer length + memory sized per level: estimated length + pre-roll + proportional post-roll.
- Saves after you leave the endscreen (configurable after-exit time); popups like level stats extend the clip.
- Clips saved as `.mkv` + `.mp4` (OBS auto-remux), renamed from a template, with a metadata `.json`.
- Pointercrate preset: full-run checks, endscreen hold, OBS checks (>=30 FPS, mp4/mov/mkv, isolated mic track), 2-player handcam warning.
- User presets for other lists: `geode/config/neforus.completion-clipper/presets.json`.
- Skip practice-mode and start-position runs (settings).
- Chapter markers for editors/auditors (see below).
- Wrapped, stacked notifications.

## Chapter markers
Marked in each clip: Previous death · Attempt start · Completion (100%) · Endscreen · Popup (level stats) · Left level.

| Output | Use |
|---|---|
| Chapters inside `.mp4` | VLC (Playback > Chapter), mpv, MPC-HC, ffprobe |
| `<clip>.chapters.txt` | YouTube-style timestamps (`0:05 Attempt start`) |
| `<clip>.edl` | DaVinci Resolve: Timeline > Import > Timeline Markers from EDL (timeline start 01:00:00:00) |
| `<clip>.json` | `chapters` list + `clipDurationSec` |
| Chapters inside `.mkv` | Optional: set *FFmpeg path* (Windows/macOS) |

Times are computed from the clip length read from the saved file (≈ ±0.3 s).

## Buffer sizing
```
L     = level length estimate (s)
post  = clamp(L x postRatio, postMin, postMax) + after-exit time + popup hold + 30
buf   = ceil(pre + L x (1 + safety%) + pauseAllowance + post + 5)
sizeMB= ceil(buf x bitrateMbps x 1.25 / 8) + 64
```
Length estimate: last measured completion → verified length (`m_timestamp/240`) → length category / death extrapolation.

## Recording bitrate (H.264, Mbps)
| Resolution | 30 fps | 60 fps | 120 fps |
|---|---|---|---|
| 720p | 10 | 15 | — |
| 1080p | 20 | 35 | 50 |
| 1440p | 30 | 50 | 75 |
| 2160p | 55 | 85 | 130 |

HEVC ×0.65, AV1 ×0.55. Set the mod's bitrate to your OBS bitrate (it only sizes buffer memory).

## Build
```
geode build            # Geode CLI + SDK, GEODE_SDK set
```
CI: `.github/workflows/build.yml` (all platforms). `mod.json` `geode`/`gd` fields select the target version.

## License
MIT

# Completion Clipper

Saves an OBS **Replay Buffer** clip of every level completion.

- Connects to OBS via obs-websocket v5 (OBS 28+, built in).
- Sizes the replay buffer per level: estimated length + pre-roll + proportional post-roll (endscreen / stats / comments).
- Waits for the endscreen, then saves.
- **Pointercrate preset**: full-run checks, endscreen hold, OBS checks (>=30 FPS, mp4/mov/mkv, isolated mic track), 2-player handcam warning.
- User presets for other lists: `presets.json` in the mod's config folder.
- Renames clips and writes a metadata `.json` next to them.

## OBS setup
1. Tools > WebSocket Server Settings > Enable. Copy port/password into mod settings.
2. Settings > Output > Replay Buffer: enable.
3. Pointercrate: Output mode Advanced, mic on its own recorded track (Edit > Advanced Audio Properties).

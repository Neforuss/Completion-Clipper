# v1.0.6
- Chapter markers: previous death, attempt start, completion, endscreen, popup, level exit.
- Chapters embedded in the .mp4 (VLC, mpv, MPC-HC, ffprobe); optional .mkv via FFmpeg path setting.
- Also writes <clip>.chapters.txt (YouTube timestamps) and <clip>.edl (DaVinci Resolve markers); chapters + clip length in the .json.
- Chapter times use the clip length read from the saved file.

# v1.0.5
- Clip keeps recording after you leave the endscreen ("After-exit time", default 12 s) to capture the level page / stats.
- "Save clip" trigger: After leaving level (default) / After post-roll.
- Any popup after completion (level stats "i") extends the clip ("Popup hold").
- Pending clip is saved before entering another level; "Max wait" safety cap.

# v1.0.4
- Setting "Don't save start position runs" (default on).

# v1.0.3
- Setting "Don't save practice runs" (default on).

# v1.0.2
- Each clip saved as .mkv and .mp4 (OBS auto-remux); both renamed, listed in the sidecar.
- Launch OBS: Off / Ask on level screen / Auto on level screen / On game launch (Windows, macOS).
- Settings: OBS path, OBS launch profile, Also save .mp4.

# v1.0.1
- Notifications: word-wrapped multi-line toasts, stacked in a screen corner, one bullet per issue. New settings: position, scale.

# v1.0.0
- Initial release.

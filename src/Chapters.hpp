#pragma once
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace cc {
    struct Chapter {
        double sec;        // offset from clip start
        std::string title;
    };

    // Clip length read from the file itself.
    std::optional<double> mp4Duration(std::filesystem::path const& file);
    std::optional<double> mkvDuration(std::filesystem::path const& file);

    // Nero 'chpl' chapters in moov/udta (VLC, mpv, MPC-HC, ffmpeg-based tools).
    // Media offsets are untouched: the old moov becomes 'free' (or is truncated if last) and a new moov is appended.
    bool writeMp4Chapters(std::filesystem::path const& file, std::vector<Chapter> const& chapters, std::string& error);

    std::string chaptersTxt(std::vector<Chapter> const& chapters);
    // DaVinci Resolve "Timeline Markers from EDL" (timeline start 01:00:00:00).
    std::string chaptersEdl(std::vector<Chapter> const& chapters, std::string const& title, double fps);
    std::string chaptersFfmetadata(std::vector<Chapter> const& chapters, double duration);

    // Runs ffmpeg in the background to remux chapters into an .mkv (Windows/macOS). done(ok, message) runs on the main thread.
    void embedMkvChaptersAsync(std::string const& ffmpeg, std::filesystem::path const& mkv,
                               std::vector<Chapter> const& chapters, double duration,
                               std::function<void(bool, std::string)> done);

    std::string fmtClock(double sec, bool millis = false);
}

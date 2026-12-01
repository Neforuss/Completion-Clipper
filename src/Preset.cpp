#include "Preset.hpp"
#include "Util.hpp"
#if __has_include(<asp/fs/std.hpp>)
#include <asp/fs/std.hpp>
#endif
#include <fstream>
#include <sstream>

using namespace geode::prelude;

namespace cc {
    namespace {
        // Pointercrate guidelines (pointercrate.com/guidelines, checked 2026-11-30):
        //  - endscreen must be shown after completion, text readable; do not skip it
        //  - raw footage >= 30 FPS, container like .mp4/.mov/.mkv, untrimmed recording file
        //  - audible clicks on their own track ("microphone audio and nothing else")
        //  - full run; practice mode only as a single attempt from 0%
        //  - 2-player levels need a handcam throughout
        //  - OBS Replay Buffer clips are explicitly recommended (5-15 min)
        constexpr char const* BUILTIN = R"JSON([
  {
    "id": "pointercrate",
    "name": "Pointercrate",
    "source": "https://pointercrate.com/guidelines/",
    "notes": "Raw footage via Google Drive 'Anyone with the link'. Do not trim the clip.",
    "requireFullRun": true,
    "allowPracticeFromZero": true,
    "prerollSec": 5,
    "includePreviousDeath": false,
    "postRatio": 0.10,
    "postMinSec": 10,
    "postMaxSec": 45,
    "waitForEndscreen": true,
    "endscreenHoldSec": 5,
    "minRecordFps": 30,
    "allowedContainers": ["mp4", "mov", "mkv"],
    "requireIsolatedMicTrack": true,
    "warnTwoPlayerHandcam": true
  }
])JSON";

        constexpr char const* USER_TEMPLATE = R"JSON([
  {
    "id": "my-list",
    "name": "My List",
    "source": "https://example.com/guidelines",
    "notes": "Copy of the Pointercrate preset. Edit to match your list's rules; omitted fields use the Custom timing settings.",
    "requireFullRun": true,
    "allowPracticeFromZero": false,
    "prerollSec": 10,
    "includePreviousDeath": true,
    "postRatio": 0.10,
    "postMinSec": 10,
    "postMaxSec": 60,
    "waitForEndscreen": true,
    "endscreenHoldSec": 5,
    "minRecordFps": 30,
    "allowedContainers": ["mp4", "mov", "mkv"],
    "requireIsolatedMicTrack": true,
    "warnTwoPlayerHandcam": true
  }
]
)JSON";

        Preset fromSettings() {
            Preset p;
            p.prerollSec = sFloat("preroll-sec");
            p.includePreviousDeath = sBool("include-previous-death");
            p.postRatio = sFloat("postroll-ratio");
            p.postMinSec = sFloat("postroll-min-sec");
            p.postMaxSec = sFloat("postroll-max-sec");
            p.waitForEndscreen = sBool("wait-for-endscreen");
            p.endscreenHoldSec = sFloat("endscreen-hold-sec");
            return p;
        }

        Preset parse(matjson::Value const& v, Preset p) {
            auto str = [&](char const* k, std::string& out) { if (auto r = v[k].asString()) out = r.unwrap(); };
            auto num = [&](char const* k, double& out) { if (auto r = v[k].asDouble()) out = r.unwrap(); };
            auto bln = [&](char const* k, bool& out) { if (auto r = v[k].asBool()) out = r.unwrap(); };
            str("id", p.id);
            str("name", p.name);
            str("source", p.source);
            str("notes", p.notes);
            bln("requireFullRun", p.requireFullRun);
            bln("allowPracticeFromZero", p.allowPracticeFromZero);
            num("prerollSec", p.prerollSec);
            bln("includePreviousDeath", p.includePreviousDeath);
            num("postRatio", p.postRatio);
            num("postMinSec", p.postMinSec);
            num("postMaxSec", p.postMaxSec);
            bln("waitForEndscreen", p.waitForEndscreen);
            num("endscreenHoldSec", p.endscreenHoldSec);
            num("minRecordFps", p.minRecordFps);
            bln("requireIsolatedMicTrack", p.requireIsolatedMicTrack);
            bln("warnTwoPlayerHandcam", p.warnTwoPlayerHandcam);
            if (auto arr = v["allowedContainers"].asArray()) {
                p.allowedContainers.clear();
                for (auto const& c : arr.unwrap()) {
                    if (auto s = c.asString()) p.allowedContainers.push_back(s.unwrap());
                }
            }
            if (p.postMaxSec < p.postMinSec) p.postMaxSec = p.postMinSec;
            return p;
        }

        // Geode v5 returns std::filesystem::path, v6 returns asp::fs::Path
        std::filesystem::path toStd(std::filesystem::path p) { return p; }
        template <class P> requires (!std::is_same_v<std::remove_cvref_t<P>, std::filesystem::path>)
        std::filesystem::path toStd(P const& p) { return p.toStdPath().unwrapOrDefault(); }

        std::filesystem::path userFile() {
            return toStd(Mod::get()->getConfigDir()) / "presets.json";
        }

        std::optional<Preset> findIn(std::string const& json, std::string const& id) {
            auto res = matjson::parse(json);
            if (!res) {
                log::error("presets.json parse error: {}", res.unwrapErr());
                return std::nullopt;
            }
            auto root = res.unwrap();
            auto arr = root.asArray();
            if (!arr) return std::nullopt;
            for (auto const& v : arr.unwrap()) {
                if (v["id"].asString().unwrapOr("") == id) return parse(v, fromSettings());
            }
            return std::nullopt;
        }
    }

    void ensureUserPresetFile() {
        std::error_code ec;
        auto f = userFile();
        if (std::filesystem::exists(f, ec)) return;
        std::filesystem::create_directories(f.parent_path(), ec);
        std::ofstream(f) << USER_TEMPLATE;
    }

    Preset activePreset() {
        auto sel = sStr("preset");
        if (sel == "Pointercrate") {
            if (auto p = findIn(BUILTIN, "pointercrate")) return *p;
        }
        else if (sel == "User preset") {
            auto id = sStr("user-preset-id");
            std::ifstream in(userFile());
            std::stringstream ss;
            ss << in.rdbuf();
            if (auto p = findIn(ss.str(), id)) return *p;
            log::warn("User preset '{}' not found in {}; using Custom", id, u8str(userFile()));
        }
        return fromSettings();
    }
}

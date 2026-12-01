#pragma once
#include "Toast.hpp"
#include <Geode/Geode.hpp>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace cc {
    inline double nowSec() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // Run f on the main thread after `sec` seconds. Runs even if the game is paused.
    template <class F>
    void delayMain(double sec, F&& f) {
        std::thread([sec, fn = std::forward<F>(f)]() mutable {
            std::this_thread::sleep_for(std::chrono::duration<double>(sec));
            geode::queueInMainThread(std::move(fn));
        }).detach();
    }

    inline int64_t sInt(char const* k) { return geode::Mod::get()->getSettingValue<int64_t>(k); }
    inline double sFloat(char const* k) { return geode::Mod::get()->getSettingValue<double>(k); }
    inline bool sBool(char const* k) { return geode::Mod::get()->getSettingValue<bool>(k); }
    inline std::string sStr(char const* k) { return geode::Mod::get()->getSettingValue<std::string>(k); }

    inline ToastKind kindFor(geode::NotificationIcon icon) {
        switch (icon) {
            case geode::NotificationIcon::Success: return ToastKind::Success;
            case geode::NotificationIcon::Warning: return ToastKind::Warning;
            case geode::NotificationIcon::Error: return ToastKind::Error;
            default: return ToastKind::Info;
        }
    }

    // Single message, wrapped to fit.
    inline void notify(std::string const& text, geode::NotificationIcon icon = geode::NotificationIcon::Info, float time = 3.f) {
        geode::log::info("[notify] {}", text);
        if (!sBool("notifications")) return;
        toast("", {text}, kindFor(icon), time);
    }

    // Title + one bullet per line. Duration grows with line count.
    inline void notifyList(std::string const& title, std::vector<std::string> const& lines,
                           geode::NotificationIcon icon = geode::NotificationIcon::Warning, float time = 5.f) {
        geode::log::info("[notify] {}", title);
        for (auto const& l : lines) geode::log::info("[notify]   - {}", l);
        if (!sBool("notifications")) return;
        toast(title, lines, kindFor(icon), time + 1.5f * static_cast<float>(lines.size()));
    }

    // OBS sends UTF-8 paths; make Windows treat them as UTF-8.
    inline std::filesystem::path u8path(std::string const& s) {
        return std::filesystem::path(std::u8string(s.begin(), s.end()));
    }
    inline std::string u8str(std::filesystem::path const& p) {
        auto u = p.u8string();
        return std::string(u.begin(), u.end());
    }
}

#include "Launcher.hpp"
#include "Obs.hpp"
#include "Util.hpp"
#include <Geode/Geode.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>

#ifdef GEODE_IS_WINDOWS
#include <windows.h>
#include <tlhelp32.h>
#endif

using namespace geode::prelude;

namespace cc {
    namespace {
        bool s_askedThisSession = false;
        bool s_launchedThisSession = false;

        std::vector<std::string> launchArgs() {
            std::vector<std::string> args = {"--minimize-to-tray", "--startreplaybuffer", "--disable-shutdown-check"};
            auto profile = sStr("obs-launch-profile");
            if (!profile.empty()) {
                args.push_back("--profile");
                args.push_back(profile);
            }
            return args;
        }

        void reconnectSoon() {
            // OBS needs a few seconds to open its WebSocket server; restart the retry loop with short backoff.
            delayMain(3.0, [] {
                if (!sBool("enabled")) return;
                auto& obs = ObsClient::get();
                if (!obs.isReady()) obs.connect(sStr("obs-host"), static_cast<int>(sInt("obs-port")), sStr("obs-password"));
            });
        }

#ifdef GEODE_IS_WINDOWS
        std::filesystem::path regInstallDir(HKEY root) {
            wchar_t buf[MAX_PATH * 2];
            DWORD size = sizeof(buf);
            if (RegGetValueW(root, L"SOFTWARE\\OBS Studio", nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) {
                return std::filesystem::path(buf);
            }
            return {};
        }

        std::filesystem::path findObsExe() {
            std::error_code ec;
            auto custom = sStr("obs-path");
            if (!custom.empty()) {
                auto p = u8path(custom);
                if (std::filesystem::is_directory(p, ec)) p = p / "bin" / "64bit" / "obs64.exe";
                return p;
            }
            std::vector<std::filesystem::path> candidates;
            for (auto root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
                auto dir = regInstallDir(root);
                if (!dir.empty()) candidates.push_back(dir / "bin" / "64bit" / "obs64.exe");
            }
            candidates.push_back(L"C:\\Program Files\\obs-studio\\bin\\64bit\\obs64.exe");
            candidates.push_back(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\OBS Studio\\bin\\64bit\\obs64.exe");
            for (auto const& c : candidates) {
                if (std::filesystem::exists(c, ec)) return c;
            }
            return {};
        }

        std::wstring quote(std::wstring const& s) { return L"\"" + s + L"\""; }
#endif
    }

    bool canLaunchObs() {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_MACOS)
        return true;
#else
        return false;
#endif
    }

    bool isObsProcessRunning() {
#ifdef GEODE_IS_WINDOWS
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return false;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        bool found = false;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, L"obs64.exe") == 0 || _wcsicmp(pe.szExeFile, L"obs.exe") == 0) {
                    found = true;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return found;
#elif defined(GEODE_IS_MACOS)
        return std::system("/usr/bin/pgrep -xq OBS") == 0;
#else
        return false;
#endif
    }

    bool launchObs(std::string& error) {
#ifdef GEODE_IS_WINDOWS
        auto exe = findObsExe();
        std::error_code ec;
        if (exe.empty() || !std::filesystem::exists(exe, ec)) {
            error = "obs64.exe not found - set 'OBS path' in mod settings";
            return false;
        }
        std::wstring cmd = quote(exe.wstring());
        for (auto const& a : launchArgs()) cmd += L" " + quote(u8path(a).wstring());
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        // OBS must start in its own bin folder or it fails to find its locale files
        auto workDir = exe.parent_path().wstring();
        if (!CreateProcessW(exe.wstring().c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, workDir.c_str(), &si, &pi)) {
            error = fmt::format("CreateProcess failed ({})", GetLastError());
            return false;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
#elif defined(GEODE_IS_MACOS)
        std::string cmd = "/usr/bin/open -a OBS --args";
        for (auto const& a : launchArgs()) cmd += " '" + a + "'";
        if (std::system(cmd.c_str()) != 0) {
            error = "OBS.app not found";
            return false;
        }
        return true;
#else
        error = "Launching OBS is only supported on Windows and macOS";
        return false;
#endif
    }

    void maybeLaunchObs(bool fromLevelScreen) {
        if (!sBool("enabled") || !canLaunchObs() || s_launchedThisSession) return;
        auto mode = sStr("launch-obs");
        bool auto_ = (mode == "On game launch" && !fromLevelScreen) || (mode == "Auto on level screen" && fromLevelScreen);
        bool ask = mode == "Ask on level screen" && fromLevelScreen && !s_askedThisSession;
        if (!auto_ && !ask) return;
        if (ObsClient::get().isReady() || isObsProcessRunning()) return;

        auto doLaunch = [] {
            std::string err;
            if (launchObs(err)) {
                s_launchedThisSession = true;
                notify("Starting OBS...", NotificationIcon::Info, 3.f);
                reconnectSoon();
            }
            else {
                notify("Could not start OBS: " + err, NotificationIcon::Error, 5.f);
            }
        };

        if (auto_) {
            doLaunch();
            return;
        }
        s_askedThisSession = true;
        createQuickPopup(
            "Completion Clipper",
            "OBS isn't running, so completions <cr>won't be clipped</c>.\nStart OBS with the Replay Buffer now?\n\n"
            "<cg>Auto mode</c>: mod settings > Launch OBS.",
            "Not now", "Start OBS",
            [doLaunch](FLAlertLayer*, bool start) {
                if (start) doLaunch();
            }
        );
    }
}

class $modify(CCLevelInfoLayer, LevelInfoLayer) {
    void onEnterTransitionDidFinish() {
        LevelInfoLayer::onEnterTransitionDidFinish();
        cc::maybeLaunchObs(true);
    }
};

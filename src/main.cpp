#include "Controller.hpp"
#include "Launcher.hpp"
#include "Obs.hpp"
#include "Preset.hpp"
#include "Util.hpp"

using namespace geode::prelude;

namespace {
    void reconnect() {
        auto& obs = cc::ObsClient::get();
        if (!cc::sBool("enabled") || !cc::sBool("auto-connect")) {
            obs.disconnect();
            return;
        }
        obs.connect(cc::sStr("obs-host"), static_cast<int>(cc::sInt("obs-port")), cc::sStr("obs-password"));
    }
}

$on_mod(Loaded) {
    cc::ensureUserPresetFile();
    cc::Controller::get().init();
    reconnect();
    cc::delayMain(2.0, [] { cc::maybeLaunchObs(false); }); // after first scene is up

    for (auto key : {"obs-host", "obs-password"}) {
        listenForSettingChanges<std::string>(key, [](std::string) { reconnect(); });
    }
    listenForSettingChanges<int64_t>("obs-port", [](int64_t) { reconnect(); });
    listenForSettingChanges<bool>("enabled", [](bool) { reconnect(); });
    listenForSettingChanges<bool>("auto-connect", [](bool) { reconnect(); });
}

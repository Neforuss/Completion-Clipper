#pragma once
#include <string>

namespace cc {
    // Starts OBS Studio on this machine (Windows / macOS). No-op elsewhere.
    bool canLaunchObs();
    bool isObsProcessRunning();
    // Returns false + error text on failure.
    bool launchObs(std::string& error);
    // Called on game launch and from the level screen hook.
    void maybeLaunchObs(bool fromLevelScreen);
}

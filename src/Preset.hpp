#pragma once
#include <string>
#include <vector>

namespace cc {
    struct Preset {
        std::string id = "custom";
        std::string name = "Custom";
        std::string source;
        std::string notes;

        // Run eligibility
        bool requireFullRun = false;        // reject start-pos runs
        bool allowPracticeFromZero = true;  // practice run from 0% without checkpoint respawn
        // Clip timing
        double prerollSec = 5;
        bool includePreviousDeath = false;
        double postRatio = 0.10;
        double postMinSec = 8;
        double postMaxSec = 45;
        bool waitForEndscreen = true;
        double endscreenHoldSec = 4;
        // OBS compliance checks (0/empty/false = skip)
        double minRecordFps = 0;
        std::vector<std::string> allowedContainers;
        bool requireIsolatedMicTrack = false;
        bool warnTwoPlayerHandcam = false;

        bool hasObsChecks() const {
            return minRecordFps > 0 || !allowedContainers.empty() || requireIsolatedMicTrack;
        }
    };

    // Resolves the preset selected in settings.
    Preset activePreset();
    // Creates config/presets.json with an example if missing.
    void ensureUserPresetFile();
}

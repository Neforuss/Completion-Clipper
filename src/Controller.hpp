#pragma once
#include "Chapters.hpp"
#include "Preset.hpp"
#include <cstdint>
#include <deque>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace cc {
    struct LevelInfo {
        std::string key;     // stable per-level key for learned lengths
        std::string name;
        int id = 0;
        int lengthCategory = 0; // 0 tiny .. 4 XL, 5 platformer
        int timestampTicks = 0; // GJGameLevel::m_timestamp (verified run length, 240 ticks/s)
        bool platformer = false;
        bool twoPlayer = false;
    };

    struct BufferPlan {
        double levelSec = 0;
        std::string levelSource;
        double preSec = 0;
        double postSec = 0;
        int bufferSec = 0;
        int sizeMb = 0;
    };

    class Controller {
    public:
        static Controller& get();

        void init();      // register OBS event handlers
        void onObsReady();

        void onLevelEnter(LevelInfo const& info);
        void onAttemptStart(bool fromStartPos, bool practice, bool fromCheckpoint);
        void onPause();
        void onResume();
        void onDeath(float percent);
        void onComplete(int totalAttempts, int sessionAttempts);
        void onEndscreenShown();
        void onPopupShown();
        void flushPending(char const* reason); // level exit / restart
        void onLevelExit();

    private:
        struct Attempt {
            bool active = false;
            double startAt = 0;
            double pausedTotal = 0;
            double pausedSince = 0;
            bool fromStartPos = false;
            bool practice = false;
            bool fromCheckpoint = false;
        };
        struct Pending {
            uint64_t id = 0;
            double completeAt = 0;
            double clipStart = 0;
            double endscreenAt = 0;
            double exitAt = 0;   // player left the endscreen (quit / restart)
            double popupAt = 0;  // last popup opened after completion (level stats etc.)
            double attemptStartAt = 0;
            double prevDeathAt = 0; // death right before the run (0 = none)
            double gameplaySec = 0;
            double wallSec = 0;
            double postSec = 0;
            bool compliant = true;
            int totalAttempts = 0;
            int sessionAttempts = 0;
            std::vector<std::string> issues;
        };
        struct SaveMeta {
            LevelInfo level;
            Preset preset;
            BufferPlan plan;
            Pending run;
            int bufferSecAtSave = 0;
            double savedAt = 0;
            double fps = 60;
            std::string baseName;
        };

        Controller() = default;
        BufferPlan computePlan(LevelInfo const& info, Preset const& p);
        double estimateLevelSec(LevelInfo const& info, std::string& source);
        void ensureBuffer(BufferPlan plan);
        void startBuffer();
        void waitStoppedThenApply(uint64_t gen, BufferPlan plan, int tries);
        void applyAndStart(uint64_t gen, BufferPlan plan);
        void runObsChecks(Preset const& p);
        void tick(uint64_t id);
        void save();
        void postProcess(std::string const& path, SaveMeta meta);
        void awaitRemux(std::filesystem::path mkv, SaveMeta meta, int tries, std::intmax_t lastSize);
        void finalize(std::filesystem::path file, std::optional<std::filesystem::path> mp4, SaveMeta meta, int attempt, bool local);
        void applyRemuxSetting();

        Preset m_preset;
        LevelInfo m_level;
        BufferPlan m_plan;
        Attempt m_attempt;
        double m_lastDeathAt = 0;
        std::optional<Pending> m_pending;
        uint64_t m_pendingGen = 0;
        uint64_t m_bufferGen = 0;
        std::string m_outCategory;      // "SimpleOutput" | "AdvOut"
        int m_bufferSecActual = 0;      // RecRBTime currently applied in OBS
        bool m_bufferActive = false;
        bool m_inLevel = false;
        double m_videoFps = 60;
        double m_lastCheckAt = -1e9;
        std::vector<std::string> m_obsIssues;
        std::deque<SaveMeta> m_awaitingSaved;
    };
}

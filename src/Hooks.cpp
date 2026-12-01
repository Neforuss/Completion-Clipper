#include "Controller.hpp"
#include "Util.hpp"
#include <Geode/modify/EndLevelLayer.hpp>
#include <Geode/modify/FLAlertLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>

using namespace geode::prelude;
using cc::Controller;

class $modify(CCPlayLayer, PlayLayer) {
    struct Fields {
        bool deathReported = false;
    };

#if GEODE_COMP_GD_VERSION >= 22090
    bool init(GJGameLevel* level, bool dontCreateObjects) {
#else
    bool init(GJGameLevel* level, bool useReplay, bool dontCreateObjects) {
#endif
        // before original: init may already start the first attempt
        if (level) {
            cc::LevelInfo info;
            info.id = level->m_levelID.value();
            info.name = std::string(level->m_levelName); // gd::string on some platforms
            info.key = info.id > 0 ? std::to_string(info.id) : "local-" + info.name;
            info.lengthCategory = level->m_levelLength;
            info.timestampTicks = level->m_timestamp;
            info.platformer = level->m_levelLength == 5;
            info.twoPlayer = level->m_twoPlayerMode;
            Controller::get().onLevelEnter(info);
        }
#if GEODE_COMP_GD_VERSION >= 22090
        return PlayLayer::init(level, dontCreateObjects);
#else
        return PlayLayer::init(level, useReplay, dontCreateObjects);
#endif
    }

    void resetLevel() {
        auto& c = Controller::get();
        c.flushPending("Restarted");
        bool fromCheckpoint = m_isPracticeMode && m_checkpointArray && m_checkpointArray->count() > 0;
        PlayLayer::resetLevel();
        m_fields->deathReported = false;
        bool fromStartPos = m_isTestMode || m_startPosObject != nullptr;
        c.onAttemptStart(fromStartPos, m_isPracticeMode, fromCheckpoint);
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        PlayLayer::destroyPlayer(player, object);
        if (object == m_anticheatSpike) return;
        if (m_playerDied && !m_fields->deathReported) {
            m_fields->deathReported = true;
            Controller::get().onDeath(this->getCurrentPercent());
        }
    }

    void levelComplete() {
        PlayLayer::levelComplete();
        int total = m_level ? m_level->m_attempts.value() : 0;
        Controller::get().onComplete(total, m_attempts);
    }

    void pauseGame(bool unfocused) {
        PlayLayer::pauseGame(unfocused);
        Controller::get().onPause();
    }

    void resume() {
        PlayLayer::resume();
        Controller::get().onResume();
    }

    void onQuit() {
        Controller::get().onLevelExit();
        PlayLayer::onQuit();
    }
};

class $modify(CCEndLevelLayer, EndLevelLayer) {
    void showLayer(bool instant) {
        EndLevelLayer::showLayer(instant);
        Controller::get().onEndscreenShown();
    }
};

// Any popup after a completion (level stats from the level page or endscreen) extends the clip.
class $modify(CCFLAlertLayer, FLAlertLayer) {
    void show() {
        FLAlertLayer::show();
        Controller::get().onPopupShown();
    }
};

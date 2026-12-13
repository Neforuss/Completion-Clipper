#include "Controller.hpp"
#include "Obs.hpp"
#include "Util.hpp"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <fstream>
#include <memory>
#include <fmt/ranges.h>

using namespace geode::prelude;

namespace cc {
    namespace {
        ObsClient& obs() { return ObsClient::get(); }

        int toInt(std::string const& s, int def) {
            char* end = nullptr;
            long v = std::strtol(s.c_str(), &end, 10);
            return (end && end != s.c_str()) ? static_cast<int>(v) : def;
        }

        matjson::Value param(std::string const& cat, std::string const& name) {
            return matjson::makeObject({{"parameterCategory", cat}, {"parameterName", name}});
        }

        // Reads a profile parameter; returns "" when unset.
        void getParam(std::string const& cat, std::string const& name, std::function<void(bool, std::string)> cb) {
            obs().request("GetProfileParameter", param(cat, name), [cb](bool ok, matjson::Value const& d, std::string const&) {
                cb(ok, ok ? d["parameterValue"].asString().unwrapOr("") : "");
            });
        }

        void setParam(std::string const& cat, std::string const& name, std::string const& value, ObsClient::Callback cb) {
            auto data = param(cat, name);
            data["parameterValue"] = value;
            obs().request("SetProfileParameter", data, std::move(cb));
        }

        std::string sanitize(std::string s) {
            for (auto& c : s) {
                unsigned char u = static_cast<unsigned char>(c);
                if (u < 32 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
            }
            while (!s.empty() && (s.back() == '.' || s.back() == ' ')) s.pop_back();
            if (s.size() > 150) s.resize(150);
            return s.empty() ? "clip" : s;
        }

        void replaceAll(std::string& s, std::string const& from, std::string const& to) {
            for (size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size()) {
                s.replace(pos, from.size(), to);
            }
        }

        std::string fmtDuration(double sec) {
            int t = static_cast<int>(std::round(sec));
            return t >= 3600 ? fmt::format("{}h{:02}m{:02}s", t / 3600, t / 60 % 60, t % 60)
                             : fmt::format("{}m{:02}s", t / 60, t % 60);
        }

        std::tm localNow() {
            std::time_t t = std::time(nullptr);
            std::tm tm{};
#ifdef GEODE_IS_WINDOWS
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            return tm;
        }
    }

    Controller& Controller::get() {
        static Controller c;
        return c;
    }

    void Controller::init() {
        obs().on("ReplayBufferStateChanged", [this](matjson::Value const& d) {
            m_bufferActive = d["outputActive"].asBool().unwrapOr(false);
        });
        obs().on("ReplayBufferSaved", [this](matjson::Value const& d) {
            auto path = d["savedReplayPath"].asString().unwrapOr("");
            if (m_awaitingSaved.empty()) return; // manual save via OBS hotkey
            auto meta = std::move(m_awaitingSaved.front());
            m_awaitingSaved.pop_front();
            this->postProcess(path, std::move(meta));
        });
        obs().onReady([this] { this->onObsReady(); });
    }

    void Controller::onObsReady() {
        this->applyRemuxSetting();
        obs().request("GetVideoSettings", [this](bool ok, matjson::Value const& d, std::string const&) {
            if (!ok) return;
            double num = d["fpsNumerator"].asDouble().unwrapOr(0), den = d["fpsDenominator"].asDouble().unwrapOr(1);
            if (num > 0 && den > 0) m_videoFps = num / den;
        });
        m_lastCheckAt = -1e9;
        m_bufferSecActual = 0;
        if (m_inLevel && sBool("enabled")) {
            this->ensureBuffer(m_plan);
            if (m_preset.hasObsChecks()) this->runObsChecks(m_preset);
        }
    }

    // ---------- level length / buffer plan ----------

    double Controller::estimateLevelSec(LevelInfo const& info, std::string& source) {
        auto mod = Mod::get();
        double measured = mod->getSavedValue<double>("len-" + info.key, 0.0);
        if (measured > 0) {
            source = "measured completion";
            return measured;
        }
        double partial = mod->getSavedValue<double>("est-" + info.key, 0.0);

        if (info.platformer || info.lengthCategory >= 5) {
            source = partial > 0 ? "attempt extrapolation" : "platformer fallback";
            return std::max<double>(partial, sInt("fallback-platformer-sec"));
        }

        static constexpr double lower[] = {0, 10, 30, 60, 120};
        double upper[] = {10, 30, 60, 120, static_cast<double>(sInt("fallback-xl-sec"))};
        int cat = std::clamp(info.lengthCategory, 0, 4);

        if (info.timestampTicks > 0) {
            double ts = info.timestampTicks / 240.0;
            double hi = cat < 4 ? upper[cat] * 1.5 : 21600.0;
            if (ts >= lower[cat] * 0.8 && ts <= hi) {
                source = "verified length";
                return std::max(ts, partial);
            }
        }
        source = partial > upper[cat] ? "attempt extrapolation" : "length category";
        return std::max(upper[cat], partial);
    }

    BufferPlan Controller::computePlan(LevelInfo const& info, Preset const& p) {
        BufferPlan plan;
        plan.levelSec = this->estimateLevelSec(info, plan.levelSource);
        plan.preSec = p.prerollSec + (p.includePreviousDeath ? 6.0 : 0.0);
        plan.postSec = std::clamp(plan.levelSec * p.postRatio, p.postMinSec, p.postMaxSec);
        if (p.waitForEndscreen) plan.postSec = std::max(plan.postSec, 4.0 + p.endscreenHoldSec);

        // time spent on the endscreen + after leaving it (stats popups, level page)
        plan.postSec += sFloat("post-exit-sec") + sFloat("popup-hold-sec") + 30.0;
        double safety = sFloat("safety-margin-pct") / 100.0;
        double total = plan.preSec + plan.levelSec * (1.0 + safety) + sFloat("pause-allowance-sec") + plan.postSec + 5.0;
        plan.bufferSec = std::clamp(static_cast<int>(std::ceil(total)), 30, static_cast<int>(sInt("max-buffer-sec")));
        plan.sizeMb = static_cast<int>(std::ceil(plan.bufferSec * sFloat("bitrate-mbps") * 1.25 / 8.0)) + 64;
        return plan;
    }

    // ---------- OBS replay buffer management ----------

    void Controller::startBuffer() {
        obs().request("StartReplayBuffer", [this](bool ok, matjson::Value const&, std::string const& err) {
            if (ok) {
                m_bufferActive = true;
                return;
            }
            log::warn("StartReplayBuffer failed: {}", err);
            notify("Can't start Replay Buffer - enable it in OBS Settings > Output", NotificationIcon::Error, 5.f);
        });
    }

    void Controller::ensureBuffer(BufferPlan plan) {
        if (!obs().isReady()) return;
        if (!sBool("manage-buffer")) {
            obs().request("GetReplayBufferStatus", [this](bool ok, matjson::Value const& d, std::string const&) {
                if (ok && !d["outputActive"].asBool().unwrapOr(false) && sBool("auto-start-buffer")) this->startBuffer();
            });
            return;
        }
        auto gen = ++m_bufferGen;
        getParam("Output", "Mode", [this, gen, plan](bool ok, std::string mode) {
            if (gen != m_bufferGen) return;
            if (!ok) {
                notify("OBS: can't read output settings", NotificationIcon::Error);
                return;
            }
            m_outCategory = mode == "Advanced" ? "AdvOut" : "SimpleOutput";
            getParam(m_outCategory, "RecRB", [](bool ok, std::string v) {
                if (ok && v == "false") {
                    notify("Enable Replay Buffer in OBS Settings > Output", NotificationIcon::Warning, 5.f);
                }
            });
            getParam(m_outCategory, "RecRBTime", [this, gen, plan](bool, std::string cur) {
                if (gen != m_bufferGen) return;
                int current = toInt(cur, 20);
                obs().request("GetReplayBufferStatus", [this, gen, plan, current](bool ok, matjson::Value const& d, std::string const&) {
                    if (gen != m_bufferGen) return;
                    bool active = ok && d["outputActive"].asBool().unwrapOr(false);
                    m_bufferActive = active;
                    bool grow = current < plan.bufferSec;
                    bool shrink = sBool("shrink-buffer") && current > plan.bufferSec * 1.5 + 30;
                    if (!grow && !shrink) {
                        m_bufferSecActual = current;
                        if (!active && sBool("auto-start-buffer")) this->startBuffer();
                        return;
                    }
                    if (active) {
                        // Length only applies on (re)start; buffered footage is discarded here, before any attempt.
                        obs().request("StopReplayBuffer", [this, gen, plan](bool, matjson::Value const&, std::string const&) {
                            this->waitStoppedThenApply(gen, plan, 0);
                        });
                    }
                    else {
                        this->applyAndStart(gen, plan);
                    }
                });
            });
        });
    }

    void Controller::waitStoppedThenApply(uint64_t gen, BufferPlan plan, int tries) {
        if (gen != m_bufferGen) return;
        obs().request("GetReplayBufferStatus", [this, gen, plan, tries](bool ok, matjson::Value const& d, std::string const&) {
            if (gen != m_bufferGen) return;
            if (ok && !d["outputActive"].asBool().unwrapOr(true)) {
                // was active before -> always restart
                this->applyAndStart(gen, plan);
                return;
            }
            if (tries >= 40) {
                notify("OBS: Replay Buffer did not stop; size unchanged", NotificationIcon::Error);
                return;
            }
            delayMain(0.25, [this, gen, plan, tries] { this->waitStoppedThenApply(gen, plan, tries + 1); });
        });
    }

    void Controller::applyAndStart(uint64_t gen, BufferPlan plan) {
        auto cat = m_outCategory;
        setParam(cat, "RecRBTime", std::to_string(plan.bufferSec), [this, gen, plan, cat](bool ok, matjson::Value const&, std::string const& err) {
            if (gen != m_bufferGen) return;
            if (!ok) {
                notify("OBS: failed to set buffer length: " + err, NotificationIcon::Error);
                return;
            }
            setParam(cat, "RecRBSize", std::to_string(plan.sizeMb), [this, gen, plan](bool, matjson::Value const&, std::string const&) {
                if (gen != m_bufferGen) return;
                m_bufferSecActual = plan.bufferSec;
                notify(fmt::format("Replay buffer {} (level ~{}, {})", fmtDuration(plan.bufferSec), fmtDuration(plan.levelSec), plan.levelSource),
                       NotificationIcon::Info, 3.f);
                // restart even if auto-start is off: we stopped it ourselves, or user wants management
                this->startBuffer();
            });
        });
    }

    // ---------- guideline compliance checks against OBS config ----------

    void Controller::runObsChecks(Preset const& p) {
        if (!obs().isReady()) return;
        m_lastCheckAt = nowSec();

        struct State {
            Preset preset;
            std::string cat;
            int tracksMask = 1;
            std::vector<std::string> issues;
            struct Input { std::string name; bool mic = false; bool muted = false; bool audio = false; bool tracks[6] = {}; };
            std::vector<Input> inputs;
            int outstanding = 0;
        };
        auto st = std::make_shared<State>();
        st->preset = p;

        auto finish = [this, st] {
            m_obsIssues = st->issues;
            for (auto const& i : st->issues) log::warn("[{}] {}", st->preset.name, i);
            if (st->issues.empty()) {
                notify(fmt::format("OBS setup OK for {}", st->preset.name), NotificationIcon::Success);
            }
            else {
                notifyList(fmt::format("{}: {} OBS issue(s)", st->preset.name, st->issues.size()), st->issues, NotificationIcon::Warning, 5.f);
            }
        };

        auto evaluateAudio = [st, finish] {
            if (st->preset.requireIsolatedMicTrack) {
                bool anyMic = false, isolated = false;
                for (auto const& in : st->inputs) anyMic |= in.mic && !in.muted;
                for (int t = 0; t < 6 && !isolated; ++t) {
                    if (!((st->tracksMask >> t) & 1)) continue;
                    bool micOn = false, otherOn = false;
                    for (auto const& in : st->inputs) {
                        if (!in.audio || !in.tracks[t]) continue;
                        if (in.mic) micOn |= !in.muted;
                        else otherOn = true;
                    }
                    isolated = micOn && !otherOn;
                }
                if (!anyMic) st->issues.push_back("No unmuted microphone input in OBS (audible clicks are mandatory)");
                else if (!isolated) {
                    st->issues.push_back(st->cat == "SimpleOutput"
                        ? "Clicks not on an isolated track: use Advanced output, give the mic its own recorded track"
                        : "No recorded audio track contains only the mic (Advanced Audio Properties > Tracks)");
                }
            }
            finish();
        };

        auto checkInputs = [st, evaluateAudio] {
            if (!st->preset.requireIsolatedMicTrack) {
                evaluateAudio();
                return;
            }
            obs().request("GetInputList", [st, evaluateAudio](bool ok, matjson::Value const& d, std::string const&) {
                if (!ok) {
                    evaluateAudio();
                    return;
                }
                auto arr = d["inputs"].asArray();
                if (!arr || arr.unwrap().empty()) {
                    evaluateAudio();
                    return;
                }
                for (auto const& v : arr.unwrap()) {
                    State::Input in;
                    in.name = v["inputName"].asString().unwrapOr("");
                    auto kind = v["inputKind"].asString().unwrapOr("");
                    in.mic = kind.find("input_capture") != std::string::npos;
                    st->inputs.push_back(in);
                }
                st->outstanding = static_cast<int>(st->inputs.size()) * 2;
                for (size_t i = 0; i < st->inputs.size(); ++i) {
                    auto name = st->inputs[i].name;
                    auto done = [st, evaluateAudio] { if (--st->outstanding == 0) evaluateAudio(); };
                    obs().request("GetInputAudioTracks", matjson::makeObject({{"inputName", name}}),
                        [st, i, done](bool ok, matjson::Value const& d, std::string const&) {
                            if (ok) {
                                st->inputs[i].audio = true;
                                for (int t = 0; t < 6; ++t) {
                                    st->inputs[i].tracks[t] = d["inputAudioTracks"][std::to_string(t + 1)].asBool().unwrapOr(false);
                                }
                            }
                            done();
                        });
                    obs().request("GetInputMute", matjson::makeObject({{"inputName", name}}),
                        [st, i, done](bool ok, matjson::Value const& d, std::string const&) {
                            if (ok) st->inputs[i].muted = d["inputMuted"].asBool().unwrapOr(false);
                            done();
                        });
                }
            });
        };

        auto checkTracks = [st, checkInputs] {
            if (st->cat != "AdvOut") {
                checkInputs();
                return;
            }
            getParam("AdvOut", "RecTracks", [st, checkInputs](bool ok, std::string v) {
                if (ok && !v.empty()) st->tracksMask = toInt(v, 1);
                checkInputs();
            });
        };

        auto checkFormat = [st, checkTracks] {
            if (st->preset.allowedContainers.empty()) {
                checkTracks();
                return;
            }
            auto evalFmt = [st, checkTracks](std::string f) {
                std::string norm = f.find("mp4") != std::string::npos ? "mp4"
                                 : f.find("mov") != std::string::npos ? "mov" : f;
                auto const& allowed = st->preset.allowedContainers;
                if (!f.empty() && std::find(allowed.begin(), allowed.end(), norm) == allowed.end()) {
                    st->issues.push_back(fmt::format("Recording format '{}' not accepted (use {})", f, fmt::join(allowed, "/")));
                }
                checkTracks();
            };
            getParam(st->cat, "RecFormat2", [st, evalFmt](bool ok, std::string v) {
                if (ok && !v.empty()) return evalFmt(v);
                getParam(st->cat, "RecFormat", [evalFmt](bool, std::string v2) { evalFmt(v2); });
            });
        };

        auto checkFps = [st, checkFormat] {
            if (st->preset.minRecordFps <= 0) {
                checkFormat();
                return;
            }
            obs().request("GetVideoSettings", [st, checkFormat](bool ok, matjson::Value const& d, std::string const&) {
                if (ok) {
                    double num = d["fpsNumerator"].asDouble().unwrapOr(0);
                    double den = d["fpsDenominator"].asDouble().unwrapOr(1);
                    double fps = den > 0 ? num / den : 0;
                    if (fps > 0 && fps + 0.01 < st->preset.minRecordFps) {
                        st->issues.push_back(fmt::format("OBS records at {:.0f} FPS; minimum {:.0f}", fps, st->preset.minRecordFps));
                    }
                }
                checkFormat();
            });
        };

        getParam("Output", "Mode", [st, checkFps](bool, std::string mode) {
            st->cat = mode == "Advanced" ? "AdvOut" : "SimpleOutput";
            checkFps();
        });
    }

    // ---------- gameplay events ----------

    void Controller::onLevelEnter(LevelInfo const& info) {
        // a buffer resize restarts OBS's buffer: save the previous clip first
        if (m_pending) this->save();
        m_inLevel = true;
        m_level = info;
        m_preset = activePreset();
        m_plan = this->computePlan(info, m_preset);
        m_attempt = {};
        m_lastDeathAt = 0;
        log::info("Level '{}' ({}): est {:.1f}s [{}], buffer {}s, {} MB, preset {}",
                  info.name, info.id, m_plan.levelSec, m_plan.levelSource, m_plan.bufferSec, m_plan.sizeMb, m_preset.name);
        if (!sBool("enabled")) return;
        if (!obs().isReady()) {
            notify("OBS not connected - completion will not be clipped", NotificationIcon::Warning);
            return;
        }
        this->applyRemuxSetting();
        this->ensureBuffer(m_plan);
        if (m_preset.hasObsChecks() && nowSec() - m_lastCheckAt > 120) this->runObsChecks(m_preset);
        if (m_preset.warnTwoPlayerHandcam && info.twoPlayer) {
            notify(fmt::format("2-player level: {} requires a handcam", m_preset.name), NotificationIcon::Warning, 5.f);
        }
    }

    void Controller::onLevelExit() {
        this->flushPending("level exit");
        m_inLevel = false;
        m_attempt = {};
    }

    void Controller::onAttemptStart(bool fromStartPos, bool practice, bool fromCheckpoint) {
        m_attempt = {};
        m_attempt.active = true;
        m_attempt.startAt = nowSec();
        m_attempt.fromStartPos = fromStartPos;
        m_attempt.practice = practice;
        m_attempt.fromCheckpoint = fromCheckpoint;
    }

    void Controller::onPause() {
        if (m_attempt.active && m_attempt.pausedSince == 0) m_attempt.pausedSince = nowSec();
    }

    void Controller::onResume() {
        if (m_attempt.pausedSince > 0) {
            m_attempt.pausedTotal += nowSec() - m_attempt.pausedSince;
            m_attempt.pausedSince = 0;
        }
    }

    void Controller::onDeath(float percent) {
        double now = nowSec();
        m_lastDeathAt = now;
        if (!m_attempt.active || m_attempt.fromStartPos || m_attempt.practice || m_level.key.empty()) return;
        if (percent < 30.f || percent >= 100.f) return;
        double gameplay = now - m_attempt.startAt - m_attempt.pausedTotal;
        double est = gameplay / (percent / 100.0);
        auto key = "est-" + m_level.key;
        if (est > Mod::get()->getSavedValue<double>(key, 0.0)) Mod::get()->setSavedValue(key, est);
    }

    void Controller::onComplete(int totalAttempts, int sessionAttempts) {
        if (!sBool("enabled") || !m_attempt.active) return;
        if (m_pending) this->save();
        this->onResume();
        double now = nowSec();

        Pending p;
        p.id = ++m_pendingGen;
        p.completeAt = now;
        p.wallSec = now - m_attempt.startAt;
        p.gameplaySec = p.wallSec - m_attempt.pausedTotal;
        p.totalAttempts = totalAttempts;
        p.sessionAttempts = sessionAttempts;

        if (m_preset.requireFullRun) {
            if (m_attempt.fromStartPos) p.issues.push_back("Run started from a start position");
            if (m_attempt.practice) {
                if (!m_preset.allowPracticeFromZero) p.issues.push_back("Practice mode run");
                else if (m_attempt.fromCheckpoint) p.issues.push_back("Practice run resumed from a checkpoint");
            }
        }
        p.compliant = p.issues.empty();
        m_attempt.active = false;

        // exact length for next time
        if (!m_attempt.fromStartPos && !m_attempt.fromCheckpoint && !m_level.key.empty()) {
            Mod::get()->setSavedValue("len-" + m_level.key, p.gameplaySec);
        }

        if (m_attempt.fromStartPos && sBool("skip-startpos")) {
            notify("Start position run - clip not saved", NotificationIcon::Info, 2.f);
            return;
        }
        if (m_attempt.practice && sBool("skip-practice")) {
            notify("Practice mode - clip not saved", NotificationIcon::Info, 2.f);
            return;
        }
        if (!p.compliant && !sBool("save-noncompliant")) {
            notifyList(fmt::format("Not clipped ({})", m_preset.name), p.issues, NotificationIcon::Warning, 3.f);
            return;
        }

        p.attemptStartAt = m_attempt.startAt;
        if (m_lastDeathAt > 0 && m_lastDeathAt < m_attempt.startAt && m_attempt.startAt - m_lastDeathAt < 60) {
            p.prevDeathAt = m_lastDeathAt;
        }
        p.clipStart = m_attempt.startAt - m_preset.prerollSec;
        if (m_preset.includePreviousDeath && m_lastDeathAt > 0 && m_lastDeathAt < m_attempt.startAt &&
            m_attempt.startAt - m_lastDeathAt < 30) {
            p.clipStart = std::min(p.clipStart, m_lastDeathAt - 2.0);
        }
        p.postSec = std::clamp(p.gameplaySec * m_preset.postRatio, m_preset.postMinSec, m_preset.postMaxSec);

        if (!obs().isReady()) {
            notify("Completion not clipped: OBS not connected", NotificationIcon::Error, 4.f);
            return;
        }
        m_pending = p;
        if (sStr("save-trigger") == "After leaving level") {
            notify(fmt::format("Completion! Clip saves {:.0f}s after you leave the level", sFloat("post-exit-sec")), NotificationIcon::Success, 2.5f);
        }
        else {
            notify(fmt::format("Completion! Clip saves in ~{:.0f}s", std::max(p.postSec, m_preset.waitForEndscreen ? 4.0 + m_preset.endscreenHoldSec : 0.0)),
                   NotificationIcon::Success, 2.5f);
        }
        auto id = p.id;
        delayMain(0.25, [this, id] { this->tick(id); });
    }

    void Controller::onEndscreenShown() {
        if (m_pending && m_pending->endscreenAt == 0) m_pending->endscreenAt = nowSec();
    }

    void Controller::onPopupShown() {
        if (m_pending) m_pending->popupAt = nowSec();
    }

    void Controller::tick(uint64_t id) {
        if (!m_pending || m_pending->id != id) return;
        double now = nowSec();
        auto& p = *m_pending;
        double target = p.completeAt + p.postSec;
        if (p.endscreenAt > 0) target = std::max(target, p.endscreenAt + m_preset.endscreenHoldSec);
        if (p.exitAt > 0) target = std::max(target, p.exitAt + sFloat("post-exit-sec"));
        if (p.popupAt > 0) target = std::max(target, p.popupAt + sFloat("popup-hold-sec"));
        bool endOk = !m_preset.waitForEndscreen || p.endscreenAt > 0 || p.exitAt > 0;
        bool timedOut = now > p.completeAt + static_cast<double>(sInt("max-wait-sec"));
        bool waitLeave = sStr("save-trigger") == "After leaving level" && p.exitAt == 0;

        if (timedOut) {
            if (!endOk) p.issues.push_back("Endscreen not detected (skipped/hidden?)");
            return this->save();
        }
        if (endOk && !waitLeave && now >= target) return this->save();
        delayMain(0.25, [this, id] { this->tick(id); });
    }

    void Controller::flushPending(char const* reason) {
        if (!m_pending) return;
        auto& p = *m_pending;
        if (p.exitAt > 0) return;
        double now = nowSec();
        p.exitAt = now; // keep recording for post-exit-sec (level page, stats popup)
        if (m_preset.waitForEndscreen) {
            if (p.endscreenAt == 0) {
                p.issues.push_back(fmt::format("{} before endscreen appeared", reason));
            }
            else if (now - p.endscreenAt < m_preset.endscreenHoldSec) {
                p.issues.push_back(fmt::format("Endscreen visible only {:.1f}s ({})", now - p.endscreenAt, reason));
            }
        }
    }

    // ---------- saving ----------

    void Controller::save() {
        if (!m_pending) return;
        SaveMeta meta;
        meta.level = m_level;
        meta.preset = m_preset;
        meta.plan = m_plan;
        meta.run = *m_pending;
        meta.bufferSecAtSave = m_bufferSecActual;
        meta.savedAt = nowSec();
        meta.fps = m_videoFps;
        m_pending.reset();

        double span = meta.savedAt - meta.run.clipStart;
        if (m_bufferSecActual > 0 && span > m_bufferSecActual) {
            meta.run.issues.push_back(fmt::format("Buffer {}s < needed {:.0f}s: start of run may be cut", m_bufferSecActual, span));
        }
        for (auto const& i : m_obsIssues) meta.run.issues.push_back("OBS: " + i);

        m_awaitingSaved.push_back(std::move(meta));
        obs().request("SaveReplayBuffer", [this](bool ok, matjson::Value const&, std::string const& err) {
            if (ok) return;
            if (!m_awaitingSaved.empty()) m_awaitingSaved.pop_back();
            notify("Clip NOT saved: " + err, NotificationIcon::Error, 6.f);
        });
    }

    void Controller::postProcess(std::string const& path, SaveMeta meta) {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path file = u8path(path);
        if (path.empty() || !fs::exists(file, ec)) {
            // OBS on another machine: nothing to rename
            this->finalize(file, std::nullopt, std::move(meta), 0, false);
            return;
        }

        auto tm = localNow();
        char date[16], time[16];
        std::strftime(date, sizeof(date), "%Y-%m-%d", &tm);
        std::strftime(time, sizeof(time), "%H-%M-%S", &tm);
        std::string name = sStr("filename-template");
        replaceAll(name, "{level}", meta.level.name);
        replaceAll(name, "{id}", std::to_string(meta.level.id));
        replaceAll(name, "{date}", date);
        replaceAll(name, "{time}", time);
        replaceAll(name, "{attempts}", std::to_string(meta.run.totalAttempts));
        replaceAll(name, "{duration}", fmtDuration(meta.run.gameplaySec));
        replaceAll(name, "{preset}", meta.preset.name);
        replaceAll(name, "{tag}", meta.run.compliant ? "" : " [NC]");
        meta.baseName = sanitize(name);

        auto ext = u8str(file.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
        if (sBool("output-mp4") && ext != ".mp4") {
            notify("Clip saved - waiting for OBS .mp4 remux", NotificationIcon::Info, 2.f);
            this->awaitRemux(file, std::move(meta), 0, -1);
            return;
        }
        this->finalize(file, std::nullopt, std::move(meta), 0, true);
    }

    // OBS "Automatically remux to mp4" writes <clip>.mp4 next to the .mkv after ReplayBufferSaved.
    void Controller::awaitRemux(std::filesystem::path mkv, SaveMeta meta, int tries, std::intmax_t lastSize) {
        std::error_code ec;
        auto mp4 = mkv;
        mp4.replace_extension(".mp4");
        auto size = std::filesystem::exists(mp4, ec) ? static_cast<std::intmax_t>(std::filesystem::file_size(mp4, ec)) : -1;
        if (ec) size = -1;
        if (size > 0 && size == lastSize) {
            this->finalize(mkv, mp4, std::move(meta), 0, true);
            return;
        }
        if (tries >= 300) {
            meta.run.issues.push_back("No .mp4 produced (OBS Settings > Advanced > Recording > Automatically remux to mp4)");
            this->finalize(mkv, std::nullopt, std::move(meta), 0, true);
            return;
        }
        delayMain(1.0, [this, mkv, meta = std::move(meta), tries, size]() mutable {
            this->awaitRemux(mkv, std::move(meta), tries + 1, size);
        });
    }

    void Controller::finalize(std::filesystem::path file, std::optional<std::filesystem::path> mp4, SaveMeta meta, int attempt, bool local) {
        namespace fs = std::filesystem;
        std::error_code ec;
        bool clean = meta.run.compliant && meta.run.issues.empty();

        if (local && sBool("rename-clips") && !meta.baseName.empty()) {
            auto dir = file.parent_path();
            // one free base name for every output extension
            std::string base = meta.baseName;
            auto taken = [&](std::string const& b) {
                return fs::exists(dir / u8path(b + u8str(file.extension())), ec) ||
                       (mp4 && fs::exists(dir / u8path(b + ".mp4"), ec)) ||
                       fs::exists(dir / u8path(b + ".json"), ec);
            };
            for (int n = 2; taken(base) && n < 100; ++n) base = fmt::format("{} ({})", meta.baseName, n);

            bool ok = true;
            if (mp4) {
                auto target = dir / u8path(base + ".mp4");
                fs::rename(*mp4, target, ec);
                if (ec) ok = false;
                else mp4 = target;
            }
            if (!ok) {
                // OBS may still hold the .mp4 open (Windows)
                if (attempt < 10) {
                    delayMain(1.0, [this, file, mp4, meta = std::move(meta), attempt]() mutable {
                        this->finalize(file, mp4, std::move(meta), attempt + 1, true);
                    });
                    return;
                }
                log::warn("MP4 rename failed: {}", ec.message());
            }
            auto target = dir / u8path(base + u8str(file.extension()));
            fs::rename(file, target, ec);
            if (ec) log::warn("Rename failed ({}), keeping {}", ec.message(), u8str(file));
            else file = target;
        }

        // ---- chapters ----
        std::vector<Chapter> chapters;
        double clipDuration = 0;
        if (local && sBool("chapters")) {
            std::optional<double> dur;
            if (mp4) dur = mp4Duration(*mp4);
            if (!dur) dur = mkvDuration(file);
            clipDuration = dur ? *dur : static_cast<double>(meta.bufferSecAtSave);
            if (!dur) meta.run.issues.push_back("Clip length not readable: chapter times estimated from buffer length");
            auto add = [&](double at, char const* title) {
                if (at <= 0) return;
                double off = clipDuration - (meta.savedAt - at);
                if (off >= 0 && off <= clipDuration) chapters.push_back({off, title});
            };
            add(meta.run.prevDeathAt, "Previous death");
            add(meta.run.attemptStartAt, "Attempt start");
            add(meta.run.completeAt, "Completion (100%)");
            add(meta.run.endscreenAt, "Endscreen");
            add(meta.run.popupAt, "Popup (level stats)");
            add(meta.run.exitAt, "Left level");
            std::stable_sort(chapters.begin(), chapters.end(), [](Chapter const& a, Chapter const& b) { return a.sec < b.sec; });

            if (!chapters.empty()) {
                std::string err;
                if (mp4 && !writeMp4Chapters(*mp4, chapters, err)) log::warn("MP4 chapters failed: {}", err);
                if (!mp4 && file.extension() == ".mp4" && !writeMp4Chapters(file, chapters, err)) log::warn("MP4 chapters failed: {}", err);
                if (sBool("chapter-txt")) {
                    auto txt = file;
                    txt.replace_extension(".chapters.txt");
                    std::ofstream(txt, std::ios::binary) << chaptersTxt(chapters);
                }
                if (sBool("chapter-edl")) {
                    auto edl = file;
                    edl.replace_extension(".edl");
                    std::ofstream(edl, std::ios::binary) << chaptersEdl(chapters, meta.level.name, meta.fps);
                }
                auto ffmpeg = sStr("ffmpeg-path");
                if (!ffmpeg.empty() && file.extension() == ".mkv") {
                    embedMkvChaptersAsync(ffmpeg, file, chapters, clipDuration, [](bool ok, std::string msg) {
                        if (ok) log::info("MKV chapters embedded");
                        else notify("MKV chapters failed: " + msg, NotificationIcon::Warning, 4.f);
                    });
                }
            }
        }

        if (local && sBool("write-sidecar")) {
            auto chapterJson = matjson::Value::array();
            for (auto const& c : chapters) {
                chapterJson.push(matjson::makeObject({{"title", c.title}, {"sec", c.sec}, {"time", fmtClock(c.sec, true)}}));
            }
            auto issues = matjson::Value::array();
            for (auto const& i : meta.run.issues) issues.push(i);
            auto clips = matjson::Value::array();
            clips.push(u8str(file.filename()));
            if (mp4) clips.push(u8str(mp4->filename()));
            auto j = matjson::makeObject({
                {"clips", clips},
                {"level", meta.level.name},
                {"levelId", meta.level.id},
                {"platformer", meta.level.platformer},
                {"twoPlayer", meta.level.twoPlayer},
                {"preset", meta.preset.name},
                {"presetSource", meta.preset.source},
                {"compliant", meta.run.compliant},
                {"issues", issues},
                {"totalAttempts", meta.run.totalAttempts},
                {"sessionAttempts", meta.run.sessionAttempts},
                {"runGameplaySec", meta.run.gameplaySec},
                {"runWallSec", meta.run.wallSec},
                {"estimatedLevelSec", meta.plan.levelSec},
                {"estimateSource", meta.plan.levelSource},
                {"bufferSec", meta.bufferSecAtSave},
                {"preRollSec", meta.run.completeAt - meta.run.wallSec - meta.run.clipStart},
                {"postRollSec", meta.savedAt - meta.run.completeAt},
                {"endscreenShown", meta.run.endscreenAt > 0},
                {"clipDurationSec", clipDuration},
                {"chapters", chapterJson},
                {"gdVersion", Loader::get()->getGameVersion()},
                {"modVersion", Mod::get()->getVersion().toVString()},
            });
            auto side = file;
            side.replace_extension(".json");
            std::ofstream(side) << j.dump(2);
        }

        std::vector<std::string> names = {u8str(file.filename())};
        if (mp4) names.push_back(u8str(mp4->filename()));
        if (clean) {
            notifyList(mp4 ? "Clip saved (.mkv + .mp4)" : "Clip saved", names, NotificationIcon::Success, 3.f);
        }
        else {
            auto lines = meta.run.issues;
            if (lines.empty()) lines.push_back("Non-compliant run");
            lines.insert(lines.begin(), names.begin(), names.end());
            notifyList(fmt::format("Clip saved - {} warning(s)", meta.run.issues.size()), lines, NotificationIcon::Warning, 4.f);
        }
    }

    void Controller::applyRemuxSetting() {
        if (!obs().isReady() || !sBool("output-mp4")) return;
        setParam("Video", "AutoRemux", "true", [](bool ok, matjson::Value const&, std::string const& err) {
            if (!ok) log::warn("Could not enable OBS auto-remux: {}", err);
        });
    }
}

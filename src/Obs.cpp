// IXWebSocket first: winsock2.h must precede windows.h (pulled in by Geode)
#include <ixwebsocket/IXNetSystem.h>
#include <ixwebsocket/IXWebSocket.h>

#include "Obs.hpp"
#include "Util.hpp"
#include <Geode/utils/base64.hpp>
#if __has_include(<Geode/utils/crypto.hpp>)
#include <Geode/utils/crypto.hpp> // Geode v6
#else
#include <Geode/utils/hash.hpp>   // Geode v5
#endif

using namespace geode::prelude;

namespace cc {
    namespace {
        // obs-websocket v5 opcodes
        constexpr int OP_HELLO = 0, OP_IDENTIFY = 1, OP_IDENTIFIED = 2, OP_EVENT = 5, OP_REQUEST = 6, OP_RESPONSE = 7;
        constexpr int SUB_OUTPUTS = 1 << 6; // ReplayBufferStateChanged, ReplayBufferSaved

        std::string b64sha(std::string const& s) {
            auto h = geode::sha256(s);
            return utils::base64::encode(std::span<uint8_t const>(h.data.data(), h.data.size()), utils::base64::Base64Variant::Normal);
        }
    }

    ObsClient& ObsClient::get() {
        static ObsClient c;
        return c;
    }

    ObsClient::~ObsClient() = default;

    void ObsClient::connect(std::string host, int port, std::string password) {
        static bool netInit = (ix::initNetSystem(), true);
        (void)netInit;
        this->disconnect();
        m_password = std::move(password);
        m_reportedError = false;
        auto gen = ++m_generation;

        m_ws = std::make_unique<ix::WebSocket>();
        m_ws->setUrl(fmt::format("ws://{}:{}", host, port));
        m_ws->setHandshakeTimeout(5);
        m_ws->enableAutomaticReconnection();
        m_ws->setMinWaitBetweenReconnectionRetries(2000);
        m_ws->setMaxWaitBetweenReconnectionRetries(15000);
        m_ws->setOnMessageCallback([this, gen](ix::WebSocketMessagePtr const& msg) {
            // network thread -> main thread
            int type = static_cast<int>(msg->type);
            std::string str = msg->str;
            std::string err = msg->errorInfo.reason;
            queueInMainThread([this, gen, type, str = std::move(str), err = std::move(err)] {
                if (gen != m_generation) return;
                this->handle(type, str, err);
            });
        });
        log::info("Connecting to OBS at ws://{}:{}", host, port);
        m_ws->start();
    }

    void ObsClient::disconnect() {
        ++m_generation;
        if (m_ws) {
            m_ws->stop();
            m_ws.reset();
        }
        m_ready = false;
        this->failAll("disconnected");
    }

    void ObsClient::failAll(std::string const& why) {
        auto pending = std::move(m_pending);
        m_pending.clear();
        for (auto& [id, cb] : pending) {
            if (cb) cb(false, matjson::Value(), why);
        }
    }

    void ObsClient::handle(int type, std::string const& str, std::string const& err) {
        switch (static_cast<ix::WebSocketMessageType>(type)) {
            case ix::WebSocketMessageType::Open:
                log::info("OBS socket open");
                return;
            case ix::WebSocketMessageType::Close:
                if (m_ready) notify("OBS disconnected", NotificationIcon::Warning);
                m_ready = false;
                this->failAll("connection closed");
                return;
            case ix::WebSocketMessageType::Error:
                log::warn("OBS socket error: {}", err);
                if (!m_reportedError) {
                    m_reportedError = true;
                    notify("OBS not reachable (retrying): " + err, NotificationIcon::Error, 4.f);
                }
                return;
            case ix::WebSocketMessageType::Message: break;
            default: return;
        }

        auto parsed = matjson::parse(str);
        if (!parsed) {
            log::warn("Bad JSON from OBS: {} :: {}", parsed.unwrapErr().message, str.substr(0, 300));
            return;
        }
        auto msg = parsed.unwrap();
        auto op = msg["op"].asInt().unwrapOr(-1);
        auto const& d = msg["d"];

        if (op == OP_HELLO) {
            auto ident = matjson::makeObject({
                {"rpcVersion", 1},
                {"eventSubscriptions", SUB_OUTPUTS},
            });
            auto const& auth = d["authentication"];
            if (auth.isObject()) {
                auto challenge = auth["challenge"].asString().unwrapOr("");
                auto salt = auth["salt"].asString().unwrapOr("");
                auto secret = b64sha(m_password + salt);
                ident["authentication"] = b64sha(secret + challenge);
            }
            auto out = matjson::makeObject({{"op", OP_IDENTIFY}, {"d", ident}});
            m_ws->sendText(out.dump(matjson::NO_INDENTATION));
        }
        else if (op == OP_IDENTIFIED) {
            m_ready = true;
            m_reportedError = false;
            notify("Connected to OBS", NotificationIcon::Success);
            for (auto& fn : m_readyFns) fn();
        }
        else if (op == OP_EVENT) {
            auto type = d["eventType"].asString().unwrapOr("");
            for (auto& [name, fn] : m_events) {
                if (name == type) fn(d["eventData"]);
            }
        }
        else if (op == OP_RESPONSE) {
            auto id = d["requestId"].asString().unwrapOr("");
            auto it = m_pending.find(id);
            if (it == m_pending.end()) return;
            auto cb = std::move(it->second);
            m_pending.erase(it);
            bool ok = d["requestStatus"]["result"].asBool().unwrapOr(false);
            auto comment = d["requestStatus"]["comment"].asString().unwrapOr("");
            if (!ok && comment.empty()) {
                comment = fmt::format("code {}", d["requestStatus"]["code"].asInt().unwrapOr(0));
            }
            if (cb) cb(ok, d["responseData"], comment);
        }
    }

    void ObsClient::request(std::string const& type, matjson::Value data, Callback cb) {
        if (!m_ready || !m_ws) {
            if (cb) cb(false, matjson::Value(), "OBS not connected");
            return;
        }
        auto id = fmt::format("cc{}", ++m_reqCounter);
        if (cb) m_pending[id] = std::move(cb);
        auto req = matjson::makeObject({{"requestType", type}, {"requestId", id}});
        if (!data.isNull()) req["requestData"] = std::move(data);
        auto out = matjson::makeObject({{"op", OP_REQUEST}, {"d", req}});
        m_ws->sendText(out.dump(matjson::NO_INDENTATION));
    }

    void ObsClient::request(std::string const& type, Callback cb) {
        this->request(type, matjson::Value(nullptr), std::move(cb));
    }

    void ObsClient::on(std::string const& eventType, EventFn fn) {
        m_events.emplace_back(eventType, std::move(fn));
    }

    void ObsClient::onReady(std::function<void()> fn) {
        m_readyFns.push_back(std::move(fn));
    }
}

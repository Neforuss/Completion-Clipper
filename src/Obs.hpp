#pragma once
#include <matjson.hpp>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ix { class WebSocket; }

namespace cc {
    // Minimal obs-websocket v5 client. All callbacks run on the GD main thread.
    class ObsClient {
    public:
        using Callback = std::function<void(bool ok, matjson::Value const& data, std::string const& error)>;
        using EventFn = std::function<void(matjson::Value const& data)>;

        static ObsClient& get();

        void connect(std::string host, int port, std::string password);
        void disconnect();
        bool isReady() const { return m_ready; }

        void request(std::string const& type, matjson::Value data, Callback cb = nullptr);
        void request(std::string const& type, Callback cb = nullptr);
        void on(std::string const& eventType, EventFn fn);
        void onReady(std::function<void()> fn);

        ~ObsClient();

    private:
        ObsClient() = default;
        void handle(int type, std::string const& str, std::string const& err);
        void failAll(std::string const& why);

        std::unique_ptr<ix::WebSocket> m_ws;
        std::string m_password;
        bool m_ready = false;
        bool m_reportedError = false;
        uint64_t m_generation = 0;
        uint64_t m_reqCounter = 0;
        std::map<std::string, Callback> m_pending;
        std::vector<std::pair<std::string, EventFn>> m_events;
        std::vector<std::function<void()>> m_readyFns;
    };
}

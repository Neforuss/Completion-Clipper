#include "Toast.hpp"
#include <Geode/Geode.hpp>
#include <Geode/ui/OverlayManager.hpp>
#include <algorithm>
#include <sstream>

using namespace geode::prelude;

namespace cc {
    namespace {
        constexpr float PAD = 6.f;
        constexpr float ACCENT_W = 3.f;
        constexpr float GAP = 4.f;
        constexpr float BODY_SCALE = 0.55f;
        constexpr float TITLE_SCALE = 0.38f;
        constexpr size_t MAX_VISIBLE = 4;

        ccColor3B colorFor(ToastKind k) {
            switch (k) {
                case ToastKind::Success: return {90, 230, 110};
                case ToastKind::Warning: return {255, 200, 60};
                case ToastKind::Error: return {255, 85, 85};
                default: return {110, 180, 255};
            }
        }

        // Greedy word wrap measured with the actual font.
        std::vector<std::string> wrap(std::string const& text, char const* font, float scale, float maxW) {
            auto probe = CCLabelBMFont::create("", font);
            probe->setScale(scale);
            auto width = [&](std::string const& s) {
                probe->setString(s.c_str());
                return probe->getContentSize().width * scale;
            };

            std::vector<std::string> out;
            std::istringstream ss(text);
            std::string word, line;
            while (ss >> word) {
                // split words wider than the box (file paths) into chunks
                std::vector<std::string> pieces;
                while (width(word) > maxW && word.size() > 1) {
                    size_t n = word.size() - 1;
                    while (n > 1 && width(word.substr(0, n)) > maxW) --n;
                    pieces.push_back(word.substr(0, n));
                    word = word.substr(n);
                }
                pieces.push_back(word);
                for (auto const& p : pieces) {
                    std::string cand = line.empty() ? p : line + " " + p;
                    if (line.empty() || width(cand) <= maxW) line = cand;
                    else {
                        out.push_back(line);
                        line = p;
                    }
                }
            }
            if (!line.empty()) out.push_back(line);
            return out;
        }

        void fadeTree(CCNode* node, float dur, bool in) {
            if (auto rgba = typeinfo_cast<CCRGBAProtocol*>(node)) {
                if (in) {
                    GLubyte target = rgba->getOpacity();
                    rgba->setOpacity(0);
                    node->runAction(CCFadeTo::create(dur, target));
                }
                else {
                    node->runAction(CCFadeTo::create(dur, 0));
                }
            }
            if (!node->getChildren()) return;
            for (auto child : CCArrayExt<CCNode*>(node->getChildren())) fadeTree(child, dur, in);
        }

        class ToastNode : public CCNode {
        public:
            static ToastNode* create(std::string const& title, std::vector<std::string> const& lines, ToastKind kind) {
                auto ret = new ToastNode();
                if (ret->init(title, lines, kind)) {
                    ret->autorelease();
                    return ret;
                }
                delete ret;
                return nullptr;
            }

            bool init(std::string const& title, std::vector<std::string> const& lines, ToastKind kind) {
                if (!CCNode::init()) return false;
                auto win = CCDirector::get()->getWinSize();
                float uiScale = std::clamp(static_cast<float>(Mod::get()->getSettingValue<double>("toast-scale")), 0.5f, 2.f);
                // box never wider than ~45% of the screen (or 90% on narrow screens)
                float boxW = std::min(320.f, (win.width * (win.width > 400 ? 0.45f : 0.9f)) / uiScale);
                float textW = boxW - PAD * 2 - ACCENT_W - 2;
                auto color = colorFor(kind);

                struct Row { std::string text; char const* font; float scale; ccColor3B color; float h; };
                std::vector<Row> rows;
                if (!title.empty()) {
                    for (auto& l : wrap(title, "bigFont.fnt", TITLE_SCALE, textW)) {
                        rows.push_back({l, "bigFont.fnt", TITLE_SCALE, color, 0});
                    }
                }
                bool bullets = lines.size() > 1;
                for (auto const& item : lines) {
                    auto wrapped = wrap(bullets ? "- " + item : item, "chatFont.fnt", BODY_SCALE, textW);
                    for (size_t i = 0; i < wrapped.size(); ++i) {
                        auto txt = (bullets && i > 0) ? "  " + wrapped[i] : wrapped[i];
                        rows.push_back({txt, "chatFont.fnt", BODY_SCALE, title.empty() ? color : ccColor3B{235, 235, 235}, 0});
                    }
                }

                float h = PAD;
                std::vector<CCLabelBMFont*> labels;
                for (auto& r : rows) {
                    auto lbl = CCLabelBMFont::create(r.text.c_str(), r.font);
                    lbl->setScale(r.scale);
                    lbl->setColor(r.color);
                    lbl->setAnchorPoint({0.f, 1.f});
                    labels.push_back(lbl);
                    h += lbl->getContentSize().height * r.scale + 1.f;
                }
                h += PAD - 1.f;

                auto bg = CCScale9Sprite::create("square02_small.png");
                bg->setContentSize({boxW, h});
                bg->setColor({0, 0, 0});
                bg->setOpacity(190);
                bg->setAnchorPoint({0.f, 0.f});
                this->addChild(bg);

                auto accent = CCLayerColor::create({color.r, color.g, color.b, 255}, ACCENT_W, h - 6.f);
                accent->setPosition({3.f, 3.f});
                this->addChild(accent);

                float y = h - PAD;
                for (auto lbl : labels) {
                    lbl->setPosition({PAD + ACCENT_W + 2.f, y});
                    this->addChild(lbl);
                    y -= lbl->getContentSize().height * lbl->getScale() + 1.f;
                }

                this->setContentSize({boxW, h});
                this->setScale(uiScale);
                return true;
            }

            void dismiss();

            bool m_dismissed = false;
        };

        std::vector<Ref<ToastNode>> s_active;
        void relayout(bool animate);

        void ToastNode::dismiss() {
            if (m_dismissed) return;
            m_dismissed = true;
            fadeTree(this, 0.25f, false);
            this->runAction(CCSequence::create(
                CCDelayTime::create(0.27f),
                CallFuncExt::create([this] {
                    Ref<ToastNode> keep = this; // alive until the end of this callback
                    std::erase_if(s_active, [this](auto const& r) { return r.data() == this; });
                    this->removeFromParent();
                    relayout(true);
                }),
                nullptr
            ));
        }

        void relayout(bool animate) {
            auto win = CCDirector::get()->getWinSize();
            auto pos = Mod::get()->getSettingValue<std::string>("toast-position");
            bool top = pos.rfind("Top", 0) == 0;
            bool right = pos.find("right") != std::string::npos;
            constexpr float MARGIN = 6.f;

            float offset = top ? 34.f : MARGIN; // keep clear of the progress bar at the top
            // newest first, nearest to the edge
            for (auto it = s_active.rbegin(); it != s_active.rend(); ++it) {
                auto& t = *it;
                auto sz = t->getContentSize() * t->getScale();
                float x = right ? win.width - MARGIN - sz.width : MARGIN;
                float y = top ? win.height - offset - sz.height : offset;
                if (animate) {
                    t->stopActionByTag(77);
                    auto mv = CCEaseOut::create(CCMoveTo::create(0.15f, {x, y}), 2.f);
                    mv->setTag(77);
                    t->runAction(mv);
                }
                else {
                    t->setPosition({x, y});
                }
                offset += sz.height + GAP;
            }
        }
    }

    void toast(std::string const& title, std::vector<std::string> const& lines, ToastKind kind, float seconds) {
        auto node = ToastNode::create(title, lines, kind);
        if (!node) return;
        OverlayManager::get()->addChild(node, 10000);
        s_active.push_back(node);

        while (s_active.size() > MAX_VISIBLE) {
            auto oldest = s_active.front();
            if (oldest->m_dismissed) {
                s_active.erase(s_active.begin());
                oldest->removeFromParent();
                continue;
            }
            oldest->dismiss();
            break;
        }
        relayout(false);
        // newest slides in from the side
        auto target = node->getPosition();
        bool right = Mod::get()->getSettingValue<std::string>("toast-position").find("right") != std::string::npos;
        node->setPosition(target + CCPoint{right ? 40.f : -40.f, 0.f});
        relayout(true);
        fadeTree(node, 0.2f, true);

        Ref<ToastNode> keep = node;
        node->runAction(CCSequence::create(
            CCDelayTime::create(std::max(1.f, seconds)),
            CallFuncExt::create([keep] { keep->dismiss(); }),
            nullptr
        ));
    }
}

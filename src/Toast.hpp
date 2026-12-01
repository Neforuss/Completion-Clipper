#pragma once
#include <string>
#include <vector>

namespace cc {
    enum class ToastKind { Info, Success, Warning, Error };

    // Multi-line, word-wrapped, stacked notification that never runs off-screen.
    // title may be empty; each entry in lines is wrapped separately (bulleted when >1).
    void toast(std::string const& title, std::vector<std::string> const& lines, ToastKind kind, float seconds);
}

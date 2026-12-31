#pragma once
#include <functional>

/// finterm started while another finterm of the same profile runs: that one
/// opens the window. Unless it is closing — it still holds the profile then,
/// but answers nothing, and a start that trusted it ended without a window.
namespace finterm::second_start {

enum class Outcome {
    Taken, ///< the running finterm answered: it shows a window
    Gone,  ///< it has exited: start as usual
    Busy,  ///< it neither answered nor exited in time
};

struct Running {
    std::function<bool(bool first)> ask; ///< ask it for a window; true once it answered. `first`: a new window
    std::function<bool()> alive;         ///< its process still runs
    std::function<void(int ms)> wait;
};

/// How long it may take to answer or exit, and how long it must live on after
/// answering (one that answers while closing takes the new window with it).
constexpr int kGiveUpMs = 30'000;
constexpr int kSettleMs = 2'000;

inline Outcome hand_over(const Running& r) {
    constexpr int kStepMs = 200;
    int waited = 0;
    for (bool first = true;; first = false) {
        if (r.ask(first))
            break;
        if (!r.alive())
            return Outcome::Gone;
        if (waited >= kGiveUpMs)
            return Outcome::Busy;
        r.wait(kStepMs);
        waited += kStepMs;
    }
    for (int settled = 0; settled < kSettleMs; settled += kStepMs) {
        if (!r.alive())
            return Outcome::Gone;
        r.wait(kStepMs);
    }
    return Outcome::Taken;
}

} // namespace finterm::second_start

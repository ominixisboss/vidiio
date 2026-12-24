// Next-episode selection, "Up Next" countdown and Skip Intro rules. See upnext.h.
#include "upnext.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace upnext {

namespace {

bool earlier(const Episode* a, const Episode* b) {
    if (a->season != b->season) return a->season < b->season;
    return a->episode < b->episode;
}

bool visibleSetting(double value, double from, double until) {
    return value >= from && value <= until;
}

}  // namespace

double creditsWindowSeconds(double durationSec, const Config& config) {
    const double minWindow = durationSec >= config.longVideoThresholdSeconds
                                 ? config.longVideoMinWindowSeconds
                                 : config.shortVideoMinWindowSeconds;
    const double window = durationSec / 20.0;  // ~5% of the video
    if (window < minWindow) return minWindow;
    if (window > config.maxWindowSeconds) return config.maxWindowSeconds;
    return window;
}

const Episode* nextEpisode(const std::vector<Episode>& episodes, int currentSeason, int currentEpisode) {
    if (episodes.empty()) return nullptr;

    // Specials (season 0) are only part of the run when the viewer is already in them.
    const bool inSpecials = currentSeason == 0;

    std::vector<const Episode*> ordered;
    ordered.reserve(episodes.size());
    for (const Episode& e : episodes) {
        if (!inSpecials && e.season <= 0) continue;
        ordered.push_back(&e);
    }
    std::stable_sort(ordered.begin(), ordered.end(), earlier);

    size_t index = ordered.size();
    for (size_t i = 0; i < ordered.size(); ++i) {
        if (ordered[i]->season == currentSeason && ordered[i]->episode == currentEpisode) {
            index = i;
            break;
        }
    }
    if (index == ordered.size() || index + 1 >= ordered.size()) return nullptr;
    return ordered[index + 1];
}

std::string seasonEpisodeCode(int season, int episode) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "S%02dE%02d", season, episode);
    return std::string(buf);
}

void UpNextState::start(double durationSec, const Config& config) {
    config_ = config;
    if (config_.countdownSeconds < 0) config_.countdownSeconds = 0;
    if (durationSec < 0.0) durationSec = 0.0;
    duration_ = durationSec;
    triggerAt_ = 0.0;
    if (duration_ > 0.0) {
        triggerAt_ = duration_ - creditsWindowSeconds(duration_, config_);
        if (triggerAt_ < 0.0) triggerAt_ = 0.0;
    }
    remaining_ = 0.0;
    phase_ = Phase::Hidden;
    cancelled_ = false;
}

void UpNextState::stop() {
    duration_ = 0.0;
    triggerAt_ = 0.0;
    remaining_ = 0.0;
    phase_ = Phase::Hidden;
    cancelled_ = false;
}

Phase UpNextState::tick(double positionSec, double dtSeconds) {
    if (cancelled_) {
        phase_ = Phase::Hidden;
        return phase_;
    }
    if (phase_ == Phase::Hidden) {
        if (duration_ > 0.0 && positionSec >= triggerAt_) {
            phase_ = Phase::Showing;
            remaining_ = static_cast<double>(config_.countdownSeconds);
        }
        return phase_;
    }
    if (phase_ == Phase::Showing) {
        if (dtSeconds > 0.0) remaining_ -= dtSeconds;
        if (remaining_ <= 0.0) {
            remaining_ = 0.0;
            phase_ = Phase::Due;
        }
    }
    return phase_;
}

void UpNextState::dismiss() {
    cancelled_ = true;
    phase_ = Phase::Hidden;
    remaining_ = 0.0;
}

int UpNextState::remainingSeconds() const {
    if (phase_ != Phase::Showing) return 0;
    const int secs = static_cast<int>(std::ceil(remaining_ - 1e-9));
    return secs < 0 ? 0 : secs;
}

void SkipIntroState::reset() {
    dismissed_ = false;
    visible_ = false;
    visibleFor_ = 0.0;
}

void SkipIntroState::dismiss() {
    dismissed_ = true;
    visible_ = false;
    visibleFor_ = 0.0;
}

bool SkipIntroState::update(double positionSec, double dtSeconds) {
    const bool inRange = visibleSetting(positionSec, config_.visibleFromSeconds, config_.visibleUntilSeconds);
    if (!inRange) {
        // Android clears isIntroDismissed whenever playback is outside the intro range.
        dismissed_ = false;
        visible_ = false;
        visibleFor_ = 0.0;
        return false;
    }
    if (dismissed_) {
        visible_ = false;
        return false;
    }
    if (!visible_) {
        visible_ = true;
        visibleFor_ = 0.0;
    }
    if (dtSeconds > 0.0) visibleFor_ += dtSeconds;
    if (visibleFor_ >= config_.dismissAfterSeconds) {
        dismiss();
        return false;
    }
    return true;
}

double SkipIntroState::skip(double positionSec, double durationSec) {
    double target = positionSec + config_.jumpSeconds;
    if (durationSec > 0.0 && target > durationSec) target = durationSec;
    if (target < 0.0) target = 0.0;
    dismiss();
    return target;
}

}  // namespace upnext

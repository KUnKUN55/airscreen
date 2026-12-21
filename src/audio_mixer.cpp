#include "audio_mixer.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace airscreen {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kMinDb = -60.0f;

float db_to_lin(float db) {
    return std::pow(10.0f, db / 20.0f);
}

float lin_to_db(float lin) {
    if (lin <= 1e-6f) {
        return kMinDb;
    }
    float db = 20.0f * std::log10(lin);
    return (std::max)(kMinDb, db);
}

void make_low_shelf(float fs, float f0, float gain_db, float &b0, float &b1, float &b2, float &a1, float &a2) {
    float A = std::pow(10.0f, gain_db / 40.0f);
    float w0 = 2.0f * kPi * f0 / fs;
    float cw = std::cos(w0);
    float sw = std::sin(w0);
    float alpha = sw * 0.5f * std::sqrt(2.0f);
    float sqA = std::sqrt(A);
    float a0 = (A + 1.0f) + (A - 1.0f) * cw + 2.0f * sqA * alpha;
    b0 = (A * ((A + 1.0f) - (A - 1.0f) * cw + 2.0f * sqA * alpha)) / a0;
    b1 = (2.0f * A * ((A - 1.0f) - (A + 1.0f) * cw)) / a0;
    b2 = (A * ((A + 1.0f) - (A - 1.0f) * cw - 2.0f * sqA * alpha)) / a0;
    a1 = (-2.0f * ((A - 1.0f) + (A + 1.0f) * cw)) / a0;
    a2 = ((A + 1.0f) + (A - 1.0f) * cw - 2.0f * sqA * alpha) / a0;
}

void make_high_shelf(float fs, float f0, float gain_db, float &b0, float &b1, float &b2, float &a1, float &a2) {
    float A = std::pow(10.0f, gain_db / 40.0f);
    float w0 = 2.0f * kPi * f0 / fs;
    float cw = std::cos(w0);
    float sw = std::sin(w0);
    float alpha = sw * 0.5f * std::sqrt(2.0f);
    float sqA = std::sqrt(A);
    float a0 = (A + 1.0f) - (A - 1.0f) * cw + 2.0f * sqA * alpha;
    b0 = (A * ((A + 1.0f) + (A - 1.0f) * cw + 2.0f * sqA * alpha)) / a0;
    b1 = (-2.0f * A * ((A - 1.0f) + (A + 1.0f) * cw)) / a0;
    b2 = (A * ((A + 1.0f) + (A - 1.0f) * cw - 2.0f * sqA * alpha)) / a0;
    a1 = (2.0f * ((A - 1.0f) - (A + 1.0f) * cw)) / a0;
    a2 = ((A + 1.0f) - (A - 1.0f) * cw - 2.0f * sqA * alpha) / a0;
}

void make_peaking(float fs, float f0, float q, float gain_db, float &b0, float &b1, float &b2, float &a1, float &a2) {
    float A = std::pow(10.0f, gain_db / 40.0f);
    float w0 = 2.0f * kPi * f0 / fs;
    float cw = std::cos(w0);
    float sw = std::sin(w0);
    float alpha = sw / (2.0f * q);
    float a0 = 1.0f + alpha / A;
    b0 = (1.0f + alpha * A) / a0;
    b1 = (-2.0f * cw) / a0;
    b2 = (1.0f - alpha * A) / a0;
    a1 = (-2.0f * cw) / a0;
    a2 = (1.0f - alpha / A) / a0;
}

} // namespace

AudioMixer::AudioMixer() {
    for (auto &c : ch_) {
        c.cfg.volume = 1.0f;
        c.smooth_gain = 1.0f;
    }
}

void AudioMixer::set_config(MixerChannelId id, const ChannelConfig &cfg) {
    std::lock_guard<std::mutex> lock(mu_);
    auto &st = ch_[(size_t) id];
    st.cfg = cfg;
    st.cfg.volume = std::clamp(st.cfg.volume, 0.0f, 2.0f);
    st.eq_dirty = true;
}

ChannelConfig AudioMixer::config(MixerChannelId id) const {
    std::lock_guard<std::mutex> lock(mu_);
    return ch_[(size_t) id].cfg;
}

void AudioMixer::set_volume(MixerChannelId id, float volume) {
    std::lock_guard<std::mutex> lock(mu_);
    ch_[(size_t) id].cfg.volume = std::clamp(volume, 0.0f, 2.0f);
}

void AudioMixer::set_mute(MixerChannelId id, bool mute) {
    std::lock_guard<std::mutex> lock(mu_);
    ch_[(size_t) id].cfg.mute = mute;
}

void AudioMixer::set_solo(MixerChannelId id, bool solo) {
    std::lock_guard<std::mutex> lock(mu_);
    ch_[(size_t) id].cfg.solo = solo;
}

void AudioMixer::set_effects(MixerChannelId id, const ChannelEffects &fx) {
    std::lock_guard<std::mutex> lock(mu_);
    auto &st = ch_[(size_t) id];
    st.cfg.fx = fx;
    st.eq_dirty = true;
}

bool AudioMixer::any_solo_locked() const {
    for (const auto &c : ch_) {
        if (c.cfg.solo) {
            return true;
        }
    }
    return false;
}

void AudioMixer::update_eq_locked(ChannelState &st) {
    const auto &fx = st.cfg.fx;
    make_low_shelf((float) kRate, 120.0f, std::clamp(fx.eq_low_db, -12.0f, 12.0f),
                   st.eq_low.b0, st.eq_low.b1, st.eq_low.b2, st.eq_low.a1, st.eq_low.a2);
    make_peaking((float) kRate, 1000.0f, 1.0f, std::clamp(fx.eq_mid_db, -12.0f, 12.0f),
                 st.eq_mid.b0, st.eq_mid.b1, st.eq_mid.b2, st.eq_mid.a1, st.eq_mid.a2);
    make_high_shelf((float) kRate, 6000.0f, std::clamp(fx.eq_high_db, -12.0f, 12.0f),
                    st.eq_high.b0, st.eq_high.b1, st.eq_high.b2, st.eq_high.a1, st.eq_high.a2);
    st.eq_dirty = false;
}

bool AudioMixer::process_channel(MixerChannelId id, float *interleaved, int frames) {
    if (!interleaved || frames <= 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mu_);
    auto &st = ch_[(size_t) id];
    const bool solo_mode = any_solo_locked();
    const bool audible = !st.cfg.mute && (!solo_mode || st.cfg.solo);
    const float target_gain = audible ? st.cfg.volume : 0.0f;
    const auto &fx = st.cfg.fx;

    if (fx.eq_enabled && st.eq_dirty) {
        update_eq_locked(st);
    }

    const float gate_thresh = fx.gate_enabled ? db_to_lin(fx.gate_threshold_db) : 0.0f;
    const float comp_thresh = fx.compressor_enabled ? db_to_lin(fx.comp_threshold_db) : 1.0f;
    const float comp_ratio = (std::max)(1.0f, fx.comp_ratio);
    const float comp_makeup = fx.compressor_enabled ? db_to_lin(fx.comp_makeup_db) : 1.0f;
    const float lim_ceil = fx.limiter_enabled ? db_to_lin(fx.limiter_ceiling_db) : 10.0f;

    // Smooth per-sample ramp coefficient (~5ms time constant at 48kHz)
    constexpr float kGainCoeff = 0.004f;
    constexpr float kGateAttack = 0.02f;
    constexpr float kGateRelease = 0.0005f;
    constexpr float kCompAttack = 0.01f;
    constexpr float kCompRelease = 0.0008f;

    float peak_l = 0.0f;
    float peak_r = 0.0f;
    double sum_sq = 0.0;
    bool clipped = false;

    for (int i = 0; i < frames; ++i) {
        float l = interleaved[i * 2];
        float r = interleaved[i * 2 + 1];

        // 1. Optional Noise Gate
        if (fx.gate_enabled) {
            float lvl = (std::max)(std::fabs(l), std::fabs(r));
            float target = (lvl >= gate_thresh) ? 1.0f : 0.0f;
            float coeff = (target > st.gate_env) ? kGateAttack : kGateRelease;
            st.gate_env += (target - st.gate_env) * coeff;
            l *= st.gate_env;
            r *= st.gate_env;
        }

        // 2. Optional 3-band EQ
        if (fx.eq_enabled) {
            l = st.eq_high.step(st.eq_mid.step(st.eq_low.step(l, 0), 0), 0);
            r = st.eq_high.step(st.eq_mid.step(st.eq_low.step(r, 1), 1), 1);
        }

        // 3. Optional Compressor
        if (fx.compressor_enabled) {
            float lvl = (std::max)(std::fabs(l), std::fabs(r));
            float coeff = (lvl > st.comp_env) ? kCompAttack : kCompRelease;
            st.comp_env += (lvl - st.comp_env) * coeff;
            float gr = 1.0f;
            if (st.comp_env > comp_thresh && st.comp_env > 1e-6f) {
                float over_db = lin_to_db(st.comp_env) - fx.comp_threshold_db;
                float reduced_db = over_db * (1.0f - 1.0f / comp_ratio);
                gr = db_to_lin(-reduced_db);
            }
            float total = gr * comp_makeup;
            l *= total;
            r *= total;
        }

        // 4. Smooth volume / mute / solo gain
        st.smooth_gain += (target_gain - st.smooth_gain) * kGainCoeff;
        l *= st.smooth_gain;
        r *= st.smooth_gain;

        // 5. Optional Brickwall Limiter
        if (fx.limiter_enabled) {
            if (l > lim_ceil) {
                l = lim_ceil;
                clipped = true;
            } else if (l < -lim_ceil) {
                l = -lim_ceil;
                clipped = true;
            }
            if (r > lim_ceil) {
                r = lim_ceil;
                clipped = true;
            } else if (r < -lim_ceil) {
                r = -lim_ceil;
                clipped = true;
            }
        } else {
            if (std::fabs(l) >= 0.999f || std::fabs(r) >= 0.999f) {
                clipped = true;
            }
        }

        interleaved[i * 2] = l;
        interleaved[i * 2 + 1] = r;

        peak_l = (std::max)(peak_l, std::fabs(l));
        peak_r = (std::max)(peak_r, std::fabs(r));
        sum_sq += (double) l * (double) l + (double) r * (double) r;
    }

    float rms = (float) std::sqrt(sum_sq / (double) (frames * 2));
    st.meter.peak_db_l = (std::max)(lin_to_db(peak_l), st.meter.peak_db_l - 1.5f);
    st.meter.peak_db_r = (std::max)(lin_to_db(peak_r), st.meter.peak_db_r - 1.5f);
    st.meter.rms_db = lin_to_db(rms);
    if (clipped) {
        st.meter.clipping = true;
    }
    st.meter.active = true;
    st.last_active_ms = GetTickCount64();

    return audible || st.smooth_gain > 1e-4f;
}

void AudioMixer::mix_add(float *dst, const float *src, int frames) {
    if (!dst || !src || frames <= 0) {
        return;
    }
    for (int i = 0; i < frames * kChannels; ++i) {
        float v = dst[i] + src[i];
        // Soft-clip safety above 0.95 to avoid harsh digital wrap/clipping when summing multiple sources
        if (v > 0.95f) {
            v = 0.95f + 0.05f * std::tanh((v - 0.95f) / 0.05f);
        } else if (v < -0.95f) {
            v = -0.95f + 0.05f * std::tanh((v + 0.95f) / 0.05f);
        }
        dst[i] = v;
    }
}

ChannelMeter AudioMixer::meter(MixerChannelId id) const {
    std::lock_guard<std::mutex> lock(mu_);
    return ch_[(size_t) id].meter;
}

void AudioMixer::reset_clipping(MixerChannelId id) {
    std::lock_guard<std::mutex> lock(mu_);
    ch_[(size_t) id].meter.clipping = false;
}

void AudioMixer::decay_meters(float dt_seconds) {
    std::lock_guard<std::mutex> lock(mu_);
    uint64_t now = GetTickCount64();
    float drop = dt_seconds * 36.0f; // 36 dB/s fallback decay
    for (auto &st : ch_) {
        if (now - st.last_active_ms > 150) {
            st.meter.peak_db_l = (std::max)(kMinDb, st.meter.peak_db_l - drop);
            st.meter.peak_db_r = (std::max)(kMinDb, st.meter.peak_db_r - drop);
            st.meter.rms_db = (std::max)(kMinDb, st.meter.rms_db - drop);
            if (now - st.last_active_ms > 1500) {
                st.meter.active = false;
            }
        }
    }
}

const wchar_t *AudioMixer::channel_name(MixerChannelId id) {
    switch (id) {
    case MixerChannelId::IPad:
        return L"iPhone / iPad";
    case MixerChannelId::Desktop:
        return L"Desktop Audio";
    case MixerChannelId::Mic:
        return L"Microphone";
    default:
        return L"Audio";
    }
}

} // namespace airscreen

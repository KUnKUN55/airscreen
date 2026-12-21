#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace airscreen {

enum class MixerChannelId {
    IPad = 0,
    Desktop = 1,
    Mic = 2,
    Count = 3,
};

struct ChannelEffects {
    bool gate_enabled = false;
    float gate_threshold_db = -42.0f; // Open above this level

    bool compressor_enabled = false;
    float comp_threshold_db = -18.0f;
    float comp_ratio = 4.0f;      // e.g. 4:1
    float comp_makeup_db = 3.0f;

    bool limiter_enabled = true;  // Cheap safety ceiling (-0.5 dBFS)
    float limiter_ceiling_db = -0.5f;

    bool eq_enabled = false;
    float eq_low_db = 0.0f;       // 120 Hz shelf (-12..+12 dB)
    float eq_mid_db = 0.0f;       // 1000 Hz peaking (-12..+12 dB)
    float eq_high_db = 0.0f;      // 6000 Hz shelf (-12..+12 dB)
};

struct ChannelConfig {
    float volume = 1.0f; // 0.0 .. 2.0 (0% .. 200%)
    bool mute = false;
    bool solo = false;
    bool monitor = false;
    ChannelEffects fx;
};

struct ChannelMeter {
    float peak_db_l = -60.0f;
    float peak_db_r = -60.0f;
    float rms_db = -60.0f;
    bool clipping = false;
    bool active = false;
};

// Centralized OBS-inspired 48 kHz stereo float Audio Mixer with smooth gain ramping,
// mute/solo routing, real-time peak/RMS metering, clipping detection, and optional per-channel DSP.
class AudioMixer {
public:
    static constexpr int kRate = 48000;
    static constexpr int kChannels = 2;

    AudioMixer();

    void set_config(MixerChannelId id, const ChannelConfig &cfg);
    ChannelConfig config(MixerChannelId id) const;

    void set_volume(MixerChannelId id, float volume);
    void set_mute(MixerChannelId id, bool mute);
    void set_solo(MixerChannelId id, bool solo);
    void set_effects(MixerChannelId id, const ChannelEffects &fx);

    // Processes interleaved stereo 48 kHz float samples in-place for `id`:
    // applies optional DSP (gate, EQ, compressor, limiter), smooth volume/mute/solo gain,
    // and updates real-time Peak/RMS meters and clipping indicators.
    // Returns false if channel is effectively silent/muted (buffer zeroed).
    bool process_channel(MixerChannelId id, float *interleaved, int frames);

    // Mixes src stereo float frames into dst with soft-clip safety ceiling.
    static void mix_add(float *dst, const float *src, int frames);

    ChannelMeter meter(MixerChannelId id) const;
    void reset_clipping(MixerChannelId id);
    void decay_meters(float dt_seconds);

    static const wchar_t *channel_name(MixerChannelId id);

private:
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1[2] = {}, z2[2] = {};
        void reset() { z1[0] = z1[1] = z2[0] = z2[1] = 0; }
        float step(float x, int ch) {
            float y = b0 * x + z1[ch];
            z1[ch] = b1 * x - a1 * y + z2[ch];
            z2[ch] = b2 * x - a2 * y;
            return y;
        }
    };

    struct ChannelState {
        ChannelConfig cfg;
        float smooth_gain = 1.0f;
        float gate_env = 1.0f;
        float comp_env = 0.0f;
        Biquad eq_low, eq_mid, eq_high;
        bool eq_dirty = true;
        ChannelMeter meter;
        uint64_t last_active_ms = 0;
    };

    void update_eq_locked(ChannelState &st);
    bool any_solo_locked() const;

    mutable std::mutex mu_;
    std::array<ChannelState, (size_t) MixerChannelId::Count> ch_;
};

} // namespace airscreen

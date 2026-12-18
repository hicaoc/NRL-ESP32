#include "lib/ctcss_decoder.h"

#include <math.h>
#include <string.h>

namespace {

constexpr float kDecimatedRate = 1000.0f;
// 2nd-order Butterworth LPF at 300 Hz (fs = 16 kHz) for anti-aliasing before 16:1 decimation.
constexpr float kLpfB0 = 0.003199829f;
constexpr float kLpfB1 = 0.006399658f;
constexpr float kLpfB2 = 0.003199829f;
constexpr float kLpfA1 = -1.833732659f;
constexpr float kLpfA2 = 0.846531975f;
constexpr float kPi = 3.14159265358979323846f;

// EIA standard tones, including the commonly supported split tones.
constexpr float kTones[] = {
    67.0f, 69.3f, 71.9f, 74.4f, 77.0f, 79.7f, 82.5f, 85.4f, 88.5f, 91.5f,
    94.8f, 97.4f, 100.0f, 103.5f, 107.2f, 110.9f, 114.8f, 118.8f, 123.0f,
    127.3f, 131.8f, 136.5f, 141.3f, 146.2f, 151.4f, 156.7f, 159.8f, 162.2f,
    165.5f, 167.9f, 171.3f, 173.8f, 177.3f, 179.9f, 183.5f, 186.2f, 189.9f,
    192.8f, 196.6f, 199.5f, 203.5f, 206.5f, 210.7f, 218.1f, 225.7f, 229.1f,
    233.6f, 241.8f, 250.3f, 254.1f,
};

static_assert(sizeof(kTones) / sizeof(kTones[0]) == 50u, "CTCSS tone table mismatch");

} // namespace

CtcssDecoder::CtcssDecoder()
    : coefficients_{}, q1_{}, q2_{}, lpf_x1_(0.0f), lpf_x2_(0.0f),
      lpf_y1_(0.0f), lpf_y2_(0.0f), energy_(0.0f), decim_phase_(0u),
      sample_count_(0u), candidate_(-1), active_(-1),
      stable_windows_(0u), silent_windows_(0u)
{
    for (size_t i = 0u; i < kToneCount; ++i) {
        coefficients_[i] = 2.0f * cosf(2.0f * kPi * kTones[i] / kDecimatedRate);
    }
}
void CtcssDecoder::reset()
{
    memset(q1_, 0, sizeof(q1_));
    memset(q2_, 0, sizeof(q2_));
    lpf_x1_ = 0.0f;
    lpf_x2_ = 0.0f;
    lpf_y1_ = 0.0f;
    lpf_y2_ = 0.0f;
    energy_ = 0.0f;
    decim_phase_ = 0u;
    sample_count_ = 0u;
    candidate_ = -1;
    active_ = -1;
    stable_windows_ = 0u;
    silent_windows_ = 0u;
}

void CtcssDecoder::feed(const int16_t *samples, const size_t count,
                        const CtcssDecodedCallback callback, void *context)
{
    if (samples == nullptr) return;
    float x1 = lpf_x1_, x2 = lpf_x2_, y1 = lpf_y1_, y2 = lpf_y2_;
    for (size_t n = 0u; n < count; ++n) {
        const float x = static_cast<float>(samples[n]);
        const float y = kLpfB0 * x + kLpfB1 * x1 + kLpfB2 * x2
                        - kLpfA1 * y1 - kLpfA2 * y2;
        x2 = x1;
        x1 = x;
        y2 = y1;
        y1 = y;
        if (++decim_phase_ < kDecimFactor) {
            continue;
        }
        decim_phase_ = 0u;
        energy_ += y * y;
        for (size_t i = 0u; i < kToneCount; ++i) {
            const float q0 = y + coefficients_[i] * q1_[i] - q2_[i];
            q2_[i] = q1_[i];
            q1_[i] = q0;
        }
        if (++sample_count_ >= kWindowSamples) {
            lpf_x1_ = x1; lpf_x2_ = x2; lpf_y1_ = y1; lpf_y2_ = y2;
            evaluate(callback, context);
            x1 = lpf_x1_; x2 = lpf_x2_; y1 = lpf_y1_; y2 = lpf_y2_;
        }
    }
    lpf_x1_ = x1;
    lpf_x2_ = x2;
    lpf_y1_ = y1;
    lpf_y2_ = y2;
}

void CtcssDecoder::evaluate(const CtcssDecodedCallback callback, void *context)
{
    int best_index = -1;
    float best_power = 0.0f;
    float second_power = 0.0f;
    for (size_t i = 0u; i < kToneCount; ++i) {
        const float q1 = q1_[i];
        const float q2 = q2_[i];
        const float power = q1 * q1 + q2 * q2 - coefficients_[i] * q1 * q2;
        if (power > best_power) {
            second_power = best_power;
            best_power = power;
            best_index = static_cast<int>(i);
        } else if (power > second_power) {
            second_power = power;
        }
    }

    // At 1 kHz (post 300 Hz LPF), voice energy is already rejected so the
    // sub-audible tone stands out cleanly above noise.
    const float normalized_power = energy_ > 0.0f
        ? (2.0f * best_power) / (static_cast<float>(sample_count_) * energy_) : 0.0f;
    const float rms = sample_count_ > 0u ? sqrtf(energy_ / static_cast<float>(sample_count_)) : 0.0f;
    const bool valid = best_index >= 0 && rms >= 40.0f && normalized_power >= 0.05f &&
                       best_power >= second_power * 2.0f;

    if (valid) {
        silent_windows_ = 0u;
        if (candidate_ == best_index) {
            if (stable_windows_ < UINT8_MAX) ++stable_windows_;
        } else {
            candidate_ = best_index;
            stable_windows_ = 1u;
        }
        if (stable_windows_ >= 2u && active_ != best_index) {
            active_ = best_index;
            if (callback != nullptr) callback(kTones[best_index], context);
        }
    } else {
        candidate_ = -1;
        stable_windows_ = 0u;
        if (silent_windows_ < UINT8_MAX) ++silent_windows_;
        if (silent_windows_ >= 2u) active_ = -1;
    }

    memset(q1_, 0, sizeof(q1_));
    memset(q2_, 0, sizeof(q2_));
    energy_ = 0.0f;
    sample_count_ = 0u;
}

/*
 * PSDS audio - linear PCM voice mixer.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Mixes N mono 16-bit PCM voices into interleaved stereo 16-bit frames at
 * 32 kHz with per-voice volume, constant-power pan and pitch (playback-rate
 * ratio with linear interpolation). Accumulation is in double, the result
 * is clamped to [-32768, 32767] and rounded half away from zero.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace psds::audio
{

constexpr int kSampleRate = 32000;

struct Voice
{
    const std::int16_t *samples = nullptr;
    std::size_t frame_count = 0;

    double position = 0.0; // fractional read position in source frames
    double pitch = 1.0;    // source frames consumed per output frame
    float volume = 1.0f;   // linear gain
    float pan = 0.0f;      // -1 = full left, 0 = centre, +1 = full right

    bool loop = false;
    std::size_t loop_start = 0;
    std::size_t loop_end = 0; // exclusive; the loop region is [loop_start, loop_end)

    bool active = true;
};

class Mixer
{
public:
    void ClearVoices();
    void AddVoice(const Voice &voice);
    std::size_t VoiceCount() const
    {
        return voices_.size();
    }
    Voice &GetVoice(std::size_t index)
    {
        return voices_[index];
    }

    // Mix `frames` stereo frames (2 * frames int16 values, interleaved L,R)
    // into `stereo_out`. Voices that run out of data deactivate themselves.
    void Mix(std::int16_t *stereo_out, std::size_t frames);

    // Constant-power pan law: angle = (pan + 1) * pi / 4;
    // left = cos(angle), right = sin(angle).
    static void PanGains(float pan, double &left, double &right);

private:
    std::vector<Voice> voices_;
};

} // namespace psds::audio

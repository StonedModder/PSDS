/*
 * PSDS audio - linear PCM voice mixer implementation.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "pcm_mix.hpp"

#include <cmath>

namespace psds::audio
{

void Mixer::ClearVoices()
{
    voices_.clear();
}

void Mixer::AddVoice(const Voice &voice)
{
    voices_.push_back(voice);
}

void Mixer::PanGains(float pan, double &left, double &right)
{
    const double angle = (static_cast<double>(pan) + 1.0) * (3.14159265358979323846 / 4.0);
    left = std::cos(angle);
    right = std::sin(angle);
}

namespace
{
std::int16_t ClampToFrame(double value)
{
    if (value >= 32767.0)
        return 32767;
    if (value <= -32768.0)
        return -32768;
    return static_cast<std::int16_t>(std::lround(value));
}
} // namespace

void Mixer::Mix(std::int16_t *stereo_out, std::size_t frames)
{
    for (std::size_t frame = 0; frame < frames; ++frame)
    {
        double acc_left = 0.0;
        double acc_right = 0.0;

        for (Voice &voice : voices_)
        {
            if (!voice.active || voice.samples == nullptr || voice.frame_count == 0)
                continue;

            // Loop wrap first so a voice placed past loop_end stays in range.
            if (voice.loop && voice.loop_end > voice.loop_start)
            {
                while (voice.position >= static_cast<double>(voice.loop_end))
                    voice.position -= static_cast<double>(voice.loop_end - voice.loop_start);
            }
            else if (voice.position >= static_cast<double>(voice.frame_count))
            {
                voice.active = false;
                continue;
            }

            const std::size_t index = static_cast<std::size_t>(voice.position);
            const double frac = voice.position - static_cast<double>(index);
            std::size_t next = index + 1;
            if (voice.loop && voice.loop_end > voice.loop_start && next >= voice.loop_end)
                next = voice.loop_start;
            if (next >= voice.frame_count)
                next = voice.frame_count - 1;

            const double s0 = static_cast<double>(voice.samples[index]);
            const double s1 = static_cast<double>(voice.samples[next]);
            const double sample = s0 + (s1 - s0) * frac;

            double left_gain = 0.0;
            double right_gain = 0.0;
            PanGains(voice.pan, left_gain, right_gain);
            acc_left += sample * static_cast<double>(voice.volume) * left_gain;
            acc_right += sample * static_cast<double>(voice.volume) * right_gain;

            voice.position += voice.pitch;
        }

        stereo_out[2 * frame] = ClampToFrame(acc_left);
        stereo_out[2 * frame + 1] = ClampToFrame(acc_right);
    }
}

} // namespace psds::audio

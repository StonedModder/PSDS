/*
 * PSDS audio - host tests for the linear PCM voice mixer.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Every expected stereo frame below is hand-computed from the mixing rules:
 * constant-power pan (angle = (pan+1)*pi/4, gains cos/sin), linear
 * interpolation between source frames at the pitch step, accumulation in
 * double, clamp to [-32768, 32767], round half away from zero.
 *
 * Build and run with
 * `make -C tests/graphics -f Makefile.graphics run`.
 */

#include "test_harness.hpp"

#include "pcm_mix.hpp"

#include <array>

using namespace psds::audio;

namespace
{

void CheckFrame(const std::int16_t *out, std::size_t frame, int left, int right)
{
    CHECK_EQ(out[2 * frame], left);
    CHECK_EQ(out[2 * frame + 1], right);
}

void test_pan_law()
{
    begin("pan-law-is-constant-power");
    double left = 0.0, right = 0.0;
    Mixer::PanGains(0.0f, left, right);
    CHECK_CLOSE(left, 0.7071067811865476, 1e-9);
    CHECK_CLOSE(right, 0.7071067811865476, 1e-9);
    Mixer::PanGains(-1.0f, left, right);
    CHECK_CLOSE(left, 1.0, 1e-9);
    CHECK_CLOSE(right, 0.0, 1e-9);
    Mixer::PanGains(1.0f, left, right);
    CHECK_CLOSE(left, 0.0, 1e-9);
    CHECK_CLOSE(right, 1.0, 1e-9);
    Mixer::PanGains(0.5f, left, right);
    CHECK_CLOSE(left, 0.3826834323650898, 1e-9);
    CHECK_CLOSE(right, 0.9238795325112867, 1e-9);
}

void test_mixing()
{
    {
        begin("single-voice-centre-pan-mixes-both-channels");
        const std::int16_t samples[4] = {1000, -2000, 32000, -32768};
        Mixer mixer;
        Voice voice;
        voice.samples = samples;
        voice.frame_count = 4;
        mixer.AddVoice(voice);
        std::int16_t out[8] = {};
        mixer.Mix(out, 4);
        CheckFrame(out, 0, 707, 707);     // 1000 * sqrt(2)/2
        CheckFrame(out, 1, -1414, -1414); // -2000 * sqrt(2)/2
        CheckFrame(out, 2, 22627, 22627);
        CheckFrame(out, 3, -23170, -23170);
    }
    {
        begin("hard-pan-routes-one-channel");
        const std::int16_t samples[4] = {1000, 1000, 1000, 1000};
        Mixer mixer;
        Voice left_voice;
        left_voice.samples = samples;
        left_voice.frame_count = 4;
        left_voice.pan = -1.0f;
        Voice right_voice = left_voice;
        right_voice.pan = 1.0f;
        mixer.AddVoice(left_voice);
        mixer.AddVoice(right_voice);
        std::int16_t out[8] = {};
        mixer.Mix(out, 4);
        // The 6.1e-17 leak of cos(pi/2) rounds to zero.
        CheckFrame(out, 0, 1000, 1000);
        CheckFrame(out, 3, 1000, 1000);
    }
    {
        begin("voices-sum-before-clamping");
        const std::int16_t a[2] = {1000, 1000};
        const std::int16_t b[2] = {-300, -300};
        Mixer mixer;
        Voice va;
        va.samples = a;
        va.frame_count = 2;
        Voice vb;
        vb.samples = b;
        vb.frame_count = 2;
        mixer.AddVoice(va);
        mixer.AddVoice(vb);
        std::int16_t out[4] = {};
        mixer.Mix(out, 2);
        CheckFrame(out, 0, 495, 495); // (1000 - 300) * sqrt(2)/2 = 494.97
        CheckFrame(out, 1, 495, 495);
    }
    {
        begin("mix-saturates-at-full-scale");
        const std::int16_t a[2] = {30000, 30000};
        const std::int16_t b[2] = {30000, 30000};
        const std::int16_t c[2] = {-30000, -30000};
        const std::int16_t d[2] = {-30000, -30000};
        std::int16_t out[4] = {};
        Mixer positive;
        for (const std::int16_t *src : {a, b})
        {
            Voice voice;
            voice.samples = src;
            voice.frame_count = 2;
            positive.AddVoice(voice);
        }
        positive.Mix(out, 2);
        CheckFrame(out, 0, 32767, 32767); // 42426 clamps
        CheckFrame(out, 1, 32767, 32767);
        Mixer negative;
        for (const std::int16_t *src : {c, d})
        {
            Voice voice;
            voice.samples = src;
            voice.frame_count = 2;
            negative.AddVoice(voice);
        }
        negative.Mix(out, 2);
        CheckFrame(out, 0, -32768, -32768); // -42426 clamps
        CheckFrame(out, 1, -32768, -32768);
    }
}

void test_pitch()
{
    {
        begin("pitch-halves-with-linear-interpolation");
        const std::int16_t samples[4] = {0, 1000, 2000, 3000};
        Mixer mixer;
        Voice voice;
        voice.samples = samples;
        voice.frame_count = 4;
        voice.pitch = 0.5;
        voice.pan = -1.0f;
        mixer.AddVoice(voice);
        std::int16_t out[8] = {};
        mixer.Mix(out, 4);
        CheckFrame(out, 0, 0, 0);     // position 0.0
        CheckFrame(out, 1, 500, 0);   // position 0.5 -> midpoint
        CheckFrame(out, 2, 1000, 0);  // position 1.0
        CheckFrame(out, 3, 1500, 0);  // position 1.5
    }
    {
        begin("pitch-doubles-and-depletes-data");
        const std::int16_t samples[4] = {100, 200, 300, 400};
        Mixer mixer;
        Voice voice;
        voice.samples = samples;
        voice.frame_count = 4;
        voice.pitch = 2.0;
        voice.pan = -1.0f;
        mixer.AddVoice(voice);
        std::int16_t out[8] = {};
        mixer.Mix(out, 4);
        CheckFrame(out, 0, 100, 0);
        CheckFrame(out, 1, 300, 0);
        CheckFrame(out, 2, 0, 0); // position 4: past the data
        CheckFrame(out, 3, 0, 0);
    }
    {
        begin("volume-scales-voice-gain");
        const std::int16_t samples[2] = {1234, 1234};
        Mixer mixer;
        Voice voice;
        voice.samples = samples;
        voice.frame_count = 2;
        voice.volume = 0.5f;
        voice.pan = -1.0f;
        mixer.AddVoice(voice);
        std::int16_t out[4] = {};
        mixer.Mix(out, 2);
        CheckFrame(out, 0, 617, 0);
        CheckFrame(out, 1, 617, 0);
    }
}

void test_lifetime()
{
    {
        begin("looping-wraps-in-the-loop-region");
        const std::int16_t samples[4] = {100, 200, 300, 400};
        Mixer mixer;
        Voice voice;
        voice.samples = samples;
        voice.frame_count = 4;
        voice.loop = true;
        voice.loop_start = 1;
        voice.loop_end = 3;
        voice.pan = -1.0f;
        mixer.AddVoice(voice);
        std::int16_t out[12] = {};
        mixer.Mix(out, 6);
        CheckFrame(out, 0, 100, 0);
        CheckFrame(out, 1, 200, 0);
        CheckFrame(out, 2, 300, 0);
        CheckFrame(out, 3, 200, 0); // wrapped to loop_start
        CheckFrame(out, 4, 300, 0);
        CheckFrame(out, 5, 200, 0);
    }
    {
        begin("voices-deactivate-at-end-of-data");
        const std::int16_t samples[2] = {500, 1000};
        Mixer mixer;
        Voice voice;
        voice.samples = samples;
        voice.frame_count = 2;
        voice.pan = -1.0f;
        mixer.AddVoice(voice);
        std::int16_t out[8] = {};
        mixer.Mix(out, 4);
        CheckFrame(out, 0, 500, 0);
        CheckFrame(out, 1, 1000, 0);
        CheckFrame(out, 2, 0, 0);
        CheckFrame(out, 3, 0, 0);
        CHECK(!mixer.GetVoice(0).active);
    }
    {
        begin("four-voices-with-distinct-pans");
        const std::int16_t a[1] = {1000};
        const std::int16_t b[1] = {2000};
        const std::int16_t c[1] = {3000};
        const std::int16_t d[1] = {4000};
        Mixer mixer;
        const float pans[4] = {-1.0f, -0.5f, 0.0f, 0.5f};
        const std::int16_t *sources[4] = {a, b, c, d};
        for (int i = 0; i < 4; ++i)
        {
            Voice voice;
            voice.samples = sources[i];
            voice.frame_count = 1;
            voice.pan = pans[i];
            mixer.AddVoice(voice);
        }
        std::int16_t out[2] = {};
        mixer.Mix(out, 1);
        // left  = 1000*1.0 + 2000*cos(pi/8) + 3000*sqrt(2)/2 + 4000*cos(3pi/8)
        //       = 1000 + 1848 + 2121 + 1531 = 6500 after rounding
        // right = 2000*sin(pi/8) + 3000*sqrt(2)/2 + 4000*sin(3pi/8) = 6582
        CheckFrame(out, 0, 6500, 6582);
    }
}

} // namespace

int main()
{
    test_pan_law();
    test_mixing();
    test_pitch();
    test_lifetime();
    return finish();
}

// Motorcycle side project: synthesized engine sound (no game files: the game has no motorcycle sound, analysis/
// motorcycle_recon.md "Engine sound"). Plain C++ (no Windows / D3D): the plugin plays it in game, and
// tests/emu/bike_engine_emu.cpp renders the same code to a WAV preview of a scripted ride.
//
// Model: a Triumph Bonneville-style 750 cc parallel twin, 360-degree crank = one firing per crank revolution, evenly
// spaced (cylinder A at 0, B at 360 deg of the 720-deg cycle); a small A/B difference (amplitude, timing) gives the
// twin's throb at half the firing rate.
//   excitation: one exhaust pressure pulse per firing (alpha-shaped push, slower undershoot), louder with throttle
//   exhaust:    a feedback comb (the pipe's round trip, open end = inverted reflection), a resonant low-pass muffler that
//               opens with throttle and revs, a low "chest" band-pass
//   intake:     noise, band-passed, pulsing with the crank, with throttle only
//   mechanics:  tappet ticks (two per firing), a faint primary-chain whine
//   overrun:    throttle closed at high revs = weak pulses and random pops (the "burble")
// BikeDrivetrain turns road speed + throttle into revs: 5 gears, clutch slip pulling away, throttle cut on upshifts,
// a rev-matching blip on downshifts, free revving when stopped.

#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

struct BikeBiquad
{
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void lowpass(float fc, float q, float fs)
    {
        float w = 6.2831853f * fc / fs, c = cosf(w), al = sinf(w) / (2.0f * q), a0 = 1.0f + al;
        b0 = (1.0f - c) * 0.5f / a0;
        b1 = (1.0f - c) / a0;
        b2 = b0;
        a1 = -2.0f * c / a0;
        a2 = (1.0f - al) / a0;
    }
    void bandpass(float fc, float q, float fs)   // 0 dB peak
    {
        float w = 6.2831853f * fc / fs, c = cosf(w), al = sinf(w) / (2.0f * q), a0 = 1.0f + al;
        b0 = al / a0;
        b1 = 0.0f;
        b2 = -al / a0;
        a1 = -2.0f * c / a0;
        a2 = (1.0f - al) / a0;
    }
    void highpass(float fc, float q, float fs)
    {
        float w = 6.2831853f * fc / fs, c = cosf(w), al = sinf(w) / (2.0f * q), a0 = 1.0f + al;
        b0 = (1.0f + c) * 0.5f / a0;
        b1 = -(1.0f + c) / a0;
        b2 = b0;
        a1 = -2.0f * c / a0;
        a2 = (1.0f - al) / a0;
    }
    float run(float x)   // transposed direct form II
    {
        float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

struct BikeEngineParams
{
    float idleRpm = 1050.0f;
    float redline = 7000.0f;
    float pipeDelayMs = 6.4f;      // 2 x 1.1 m of pipe / 343 m/s
    float pipeFeedback = -0.55f;   // open end: inverted reflection
    float mufflerBase = 420.0f;    // Hz, closed throttle at idle
    float mufflerOpen = 1500.0f;   // Hz added at full throttle
    float mufflerQ = 0.85f;
    float thumpHz = 95.0f;
    float thumpQ = 1.4f;
    float thumpMix = 0.55f;
    float intakeMix = 0.10f;
    float tappetMix = 0.05f;
    float whineMix = 0.010f;
    float cylImbalance = 0.12f;    // cylinder B's pulse is this much weaker
    float cylLate = 0.025f;        // ... and fires this fraction of a revolution late
    float jitter = 0.035f;         // random timing per firing (fraction of a revolution)
    float popChance = 0.08f;       // per firing on the overrun
    float brightMix = 0.12f;       // raw pulse (unmuffled) added back: the bark
    float gain = 0.55f;
};

class BikeEngineSynth
{
public:
    BikeEngineParams p;

    void init(float sampleRate, uint32_t seed = 12345u)
    {
        fs_ = sampleRate;
        seed_ = seed ? seed : 1u;
        memset(pipe_, 0, sizeof(pipe_));
        pipeLen_ = (int)(p.pipeDelayMs * 0.001f * fs_);
        pipeLen_ = pipeLen_ < 1 ? 1 : (pipeLen_ > kPipeMax - 1 ? kPipeMax - 1 : pipeLen_);
        pipePos_ = 0;
        phase_ = 0.0f;
        next_ = 1.0f;
        cyl_ = 0;
        for (int i = 0; i < kVoices; ++i)
        {
            voice_[i].age = 1e9f;
        }
        tap_[0] = tap_[1] = 1e9f;
        rpm_ = rpmT_ = p.idleRpm;
        thr_ = thrT_ = 0.0f;
        wphase_ = 0.0f;
        dc_x_ = dc_y_ = 0.0f;
        thump_.bandpass(p.thumpHz, p.thumpQ, fs_);
        intake_.bandpass(450.0f, 0.7f, fs_);
        tick_.highpass(2500.0f, 0.7f, fs_);
        ctl_ = 0;
        updateFilters();
    }

    // revs and throttle (0..1) for the next samples; changes glide over ~20 ms
    void set(float rpm, float throttle)
    {
        rpmT_ = rpm < 300.0f ? 300.0f : (rpm > p.redline * 1.05f ? p.redline * 1.05f : rpm);
        thrT_ = throttle < 0.0f ? 0.0f : (throttle > 1.0f ? 1.0f : throttle);
    }

    float rpm() const { return rpm_; }

    // mono samples, added to nothing: out[i] = sample
    void render(float* out, int n)
    {
        const float glide = 1.0f - expf(-1.0f / (0.02f * fs_));
        for (int i = 0; i < n; ++i)
        {
            rpm_ += (rpmT_ - rpm_) * glide;
            thr_ += (thrT_ - thr_) * glide;
            if (++ctl_ >= 32)
            {
                ctl_ = 0;
                updateFilters();
            }
            const float revPerSample = rpm_ / 60.0f / fs_;
            phase_ += revPerSample;
            const bool overrun = thr_ < 0.08f && rpm_ > 2300.0f;
            if (phase_ >= next_)
            {
                phase_ -= next_;
                fire(overrun);
                cyl_ ^= 1;
                float late = cyl_ ? p.cylLate : -p.cylLate;
                next_ = 1.0f + late + p.jitter * (rnd() - 0.5f);
            }
            // tappets: two ticks per firing, a quarter and a half revolution after it
            const float ticks = tickTimer(revPerSample);
            // excitation: the live pulses
            float ex = 0.0f;
            const float ms = 1000.0f / fs_;
            for (int v = 0; v < kVoices; ++v)
            {
                Voice& vo = voice_[v];
                if (vo.age > vo.len)
                {
                    continue;
                }
                const float t = vo.age * ms;
                const float a = (t / vo.tau) * expf(1.0f - t / vo.tau);
                const float u = (t / (vo.tau * 4.0f)) * expf(1.0f - t / (vo.tau * 4.0f));
                ex += vo.amp * (a - 0.38f * u);
                vo.age += 1.0f;
            }
            // exhaust: pipe comb, muffler, chest band
            float pd = pipe_[(pipePos_ + kPipeMax - pipeLen_) % kPipeMax];
            float pipeOut = ex + p.pipeFeedback * pd;
            pipe_[pipePos_] = pipeOut;
            pipePos_ = (pipePos_ + 1) % kPipeMax;
            float muff = muffler_.run(muffler2_.run(pipeOut));
            float chest = thump_.run(pipeOut) * p.thumpMix;
            // intake roar with throttle, pulsing with the crank
            float crank = 0.5f + 0.5f * sinf(6.2831853f * phase_);
            float intake = intake_.run(rnd() * 2.0f - 1.0f) * p.intakeMix * thr_ * (0.35f + 0.65f * crank);
            // mechanics
            float tick = tick_.run((rnd() * 2.0f - 1.0f) * ticks) * p.tappetMix;
            wphase_ += rpm_ / 60.0f * 23.0f / fs_;   // primary chain: 23-tooth engine sprocket
            wphase_ -= floorf(wphase_);
            float whine = sinf(6.2831853f * wphase_) * p.whineMix * (rpm_ / p.redline);
            float y = (muff + chest + p.brightMix * pipeOut) * (0.55f + 0.45f * rpm_ / p.redline) + intake + tick + whine;
            // DC blocker, soft clip
            float d = y - dc_x_ + 0.995f * dc_y_;
            dc_x_ = y;
            dc_y_ = d;
            out[i] = tanhf(1.6f * d * p.gain) * 0.9f;
        }
    }

private:
    static const int kVoices = 6;
    static const int kPipeMax = 1024;
    struct Voice
    {
        float age, len, tau, amp;
    };
    Voice voice_[kVoices];
    float pipe_[kPipeMax];
    int pipePos_ = 0, pipeLen_ = 1, cyl_ = 0, ctl_ = 0;
    float fs_ = 48000.0f, phase_ = 0.0f, next_ = 1.0f, wphase_ = 0.0f;
    float rpm_ = 1000.0f, rpmT_ = 1000.0f, thr_ = 0.0f, thrT_ = 0.0f;
    float tap_[2] = { 1e9f, 1e9f };
    float tapAge_[2] = { 1e9f, 1e9f };
    float dc_x_ = 0.0f, dc_y_ = 0.0f;
    uint32_t seed_ = 1u;
    BikeBiquad muffler_, muffler2_, thump_, intake_, tick_;

    float rnd()   // 0..1
    {
        seed_ = seed_ * 1664525u + 1013904223u;
        return (float)(seed_ >> 8) * (1.0f / 16777216.0f);
    }

    void updateFilters()
    {
        float fc = p.mufflerBase + p.mufflerOpen * thr_ + 0.08f * rpm_;
        fc = fc > fs_ * 0.4f ? fs_ * 0.4f : fc;
        muffler_.lowpass(fc, p.mufflerQ, fs_);
        muffler2_.lowpass(fc * 1.6f, 0.6f, fs_);
    }

    void fire(bool overrun)
    {
        float amp;
        float tau = 0.55f;   // ms
        if (overrun)
        {
            amp = 0.16f + 0.06f * rnd();
            if (rnd() < p.popChance)
            {
                amp = 1.5f + rnd();   // a pop: unburnt mixture lighting in the pipe
                tau = 0.30f;
            }
        }
        else
        {
            amp = 0.30f + 0.70f * thr_;
        }
        if (cyl_)
        {
            amp *= 1.0f - p.cylImbalance;
        }
        amp *= 1.0f + 0.08f * (rnd() - 0.5f);
        int best = 0;
        for (int v = 1; v < kVoices; ++v)
        {
            if (voice_[v].age > voice_[best].age)
            {
                best = v;
            }
        }
        Voice& vo = voice_[best];
        vo.age = 0.0f;
        vo.tau = tau;
        vo.len = tau * 0.001f * fs_ * 12.0f;
        vo.amp = amp;
        tap_[0] = 0.25f;   // revolutions until each tappet tick
        tap_[1] = 0.50f;
    }

    // tappet tick envelope (noise burst ~0.3 ms) for this sample
    float tickTimer(float revPerSample)
    {
        float e = 0.0f;
        for (int k = 0; k < 2; ++k)
        {
            if (tap_[k] < 1e8f)
            {
                tap_[k] -= revPerSample;
                if (tap_[k] <= 0.0f)
                {
                    tap_[k] = 1e9f;
                    tapAge_[k] = 0.0f;
                }
            }
            if (tapAge_[k] < 0.002f * fs_)
            {
                e += expf(-tapAge_[k] / (0.0003f * fs_));
                tapAge_[k] += 1.0f;
            }
        }
        return e;
    }
};

// road speed + throttle -> engine revs, gear, and the throttle the engine actually gets (cuts / blips while shifting)
struct BikeDrivetrain
{
    float ratio[5] = { 12.2f, 8.4f, 6.4f, 5.4f, 4.9f };   // overall engine : rear wheel (5th: 7000 rpm = 177 km/h)
    float wheelRadius = 0.33f;
    float idleRpm = 1050.0f;
    float redline = 7000.0f;
    int gear = 1;
    float rpm = 1050.0f;
    float engineThrottle = 0.0f;
    float shiftT = 0.0f;
    int shiftDir = 0;

    // v = forward speed (m/s, negative = paddling backwards), throttle / brake 0..1
    void update(float dt, float v, float throttle, float brake)
    {
        float wheelRpm = (v > 0.0f ? v : 0.0f) / (6.2831853f * wheelRadius) * 60.0f;
        float target;
        engineThrottle = throttle;
        if (shiftT > 0.0f)
        {
            shiftT -= dt;
            engineThrottle = shiftDir > 0 ? 0.04f : 0.45f;   // upshift: throttle cut; downshift: blip to match revs
        }
        if (v < 0.6f)
        {
            // stopped / paddling: clutch in, first gear, the engine revs freely with the throttle
            gear = 1;
            target = idleRpm + throttle * (redline - 1500.0f - idleRpm);
            float rate = target > rpm ? 9000.0f : 4500.0f;   // rpm per second: revs rise faster than they fall
            float d = target - rpm;
            float step = rate * dt;
            rpm += d > step ? step : (d < -step ? -step : d);
            return;
        }
        float locked = wheelRpm * ratio[gear - 1];
        float upAt = throttle > 0.6f ? 5900.0f : 3000.0f + 2400.0f * throttle;
        float downAt = brake > 0.1f ? 2600.0f : 1900.0f;
        // no upshift with the throttle closed (coasting / braking) unless near the redline: after a downshift the revs
        // sit above the part-throttle shift point (1st preview: 3-2-3-2 hunting while braking)
        if (throttle < 0.1f)
        {
            upAt = redline * 0.92f;
        }
        if (shiftT <= 0.0f && locked > upAt && gear < 5)
        {
            ++gear;
            shiftT = 0.22f;
            shiftDir = 1;
            engineThrottle = 0.04f;
        }
        else if (shiftT <= 0.0f && locked < downAt && gear > 1)
        {
            --gear;
            shiftT = 0.18f;
            shiftDir = -1;
            engineThrottle = 0.45f;
        }
        locked = wheelRpm * ratio[gear - 1];
        // clutch slip pulling away: the engine holds launch revs until the wheel catches up
        float slip = idleRpm + throttle * 1900.0f;
        target = locked > slip ? locked : (throttle > 0.05f ? slip : (locked > idleRpm ? locked : idleRpm));
        target = target > redline ? redline : target;
        float k = shiftT > 0.0f ? 14.0f : 18.0f;
        rpm += (target - rpm) * (1.0f - expf(-k * dt));
    }
};

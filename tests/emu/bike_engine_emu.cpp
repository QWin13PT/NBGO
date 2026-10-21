// Offline preview of the motorcycle's synthesized engine (src/plugin/mgsvcs_bike_engine.h, the same code the plugin
// plays): a scripted ride -> simple road dynamics (the plugin's tuned numbers) -> drivetrain -> synth -> 48 kHz WAV,
// plus a CSV timeline (time, speed, throttle, brake, gear, rpm, engine throttle) for tests/emu/bike_engine_png.py.
// Usage: bike_engine_emu.exe out.wav out.csv     (tests\emu\run_bike_engine_emu.bat)

#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#include <vector>

#include "../../src/plugin/mgsvcs_bike_engine.h"

// the starter-motor crank before the engine catches: off, like the plugin's default ([bike] engine_crank = 0; human
// 2026-10-17: "the previous sound was better")
static const bool kCrank = false;

struct Cue
{
    float t, throttle, brake;
};

// the ride: rev twice standing, full throttle through the gears, cruise, roll off (overrun), brake to a stop, idle
static const Cue kRide[] = {
    { 0.0f, 0.0f, 0.0f },  { 1.2f, 0.55f, 0.0f }, { 1.5f, 0.0f, 0.0f },  { 2.1f, 0.85f, 0.0f }, { 2.35f, 0.0f, 0.0f },
    { 3.5f, 1.0f, 0.0f },  { 14.0f, 0.30f, 0.0f }, { 18.0f, 0.0f, 0.0f }, { 21.5f, 0.0f, 0.7f }, { 25.5f, 0.0f, 0.0f },
    { 28.5f, 0.0f, 0.0f },
};

static void cue_at(float t, float* thr, float* brk)
{
    int n = (int)(sizeof(kRide) / sizeof(kRide[0]));
    *thr = kRide[0].throttle;
    *brk = kRide[0].brake;
    for (int i = 0; i < n; ++i)
    {
        if (t >= kRide[i].t)
        {
            *thr = kRide[i].throttle;
            *brk = kRide[i].brake;
        }
    }
}

static void put16(FILE* f, unsigned v) { fputc(v & 255, f); fputc((v >> 8) & 255, f); }
static void put32(FILE* f, unsigned v) { put16(f, v & 0xffff); put16(f, v >> 16); }

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        fprintf(stderr, "usage: bike_engine_emu out.wav out.csv\n");
        return 2;
    }
    const float fs = 48000.0f;
    const int ctlHz = 120;
    const int perCtl = (int)fs / ctlHz;
    const float total = kRide[sizeof(kRide) / sizeof(kRide[0]) - 1].t;
    BikeEngineSynth synth;
    synth.init(fs);
    BikeDrivetrain drive;
    BikeEngineStarter starter;
    std::vector<float> mono;
    FILE* csv = NULL;
    if (fopen_s(&csv, argv[2], "w") != 0 || csv == NULL)
    {
        return 1;
    }
    fprintf(csv, "t,speed_kmh,throttle,brake,gear,rpm,engine_throttle\n");
    float v = 0.0f;
    std::vector<float> block(perCtl);
    for (int step = 0; step < (int)(total * ctlHz); ++step)
    {
        float t = (float)step / ctlHz, dt = 1.0f / ctlHz, thr, brk;
        cue_at(t, &thr, &brk);
        // road: game 4WD carrier + the plugin's extra pull (accel 3, fading to 0 at 35 m/s), brake 8 m/s^2,
        // engine braking 0.8 + air drag off the throttle
        float pull = thr * (2.6f + 3.0f * (v < 35.0f ? 1.0f - v / 35.0f : 0.0f)) * (v < 40.0f ? 1.0f : 0.0f);
        float drag = 0.15f + 0.0015f * v * v + (thr < 0.05f && v > 1.0f ? 0.8f : 0.0f);
        if (t < 3.4f)
        {
            pull = 0.0f;   // the standing revs: clutch in, the bike does not move
        }
        if (drive.shiftT > 0.0f && drive.shiftDir > 0)
        {
            pull *= 0.15f;   // no drive while the clutch is out for the upshift
        }
        v += (pull - drag - brk * 8.0f) * dt;
        v = v < 0.0f ? 0.0f : v;
        float startRpm = 0.0f, crank = 0.0f;
        bool on = t >= 0.1f;   // the key at 0.1 s (silence before)
        if (kCrank && starter.update(dt, on, &startRpm, &crank))
        {
            drive.rpm = startRpm;
            drive.engineThrottle = 0.0f;
        }
        else
        {
            drive.update(dt, v, thr, brk);
        }
        synth.set(drive.rpm, drive.engineThrottle);
        synth.setStarter(crank);
        synth.render(block.data(), perCtl);
        if (!on)
        {
            std::fill(block.begin(), block.end(), 0.0f);   // engine off: silence
        }
        mono.insert(mono.end(), block.begin(), block.end());
        if (step % 6 == 0)
        {
            fprintf(csv, "%.3f,%.1f,%.2f,%.2f,%d,%.0f,%.2f\n", t, v * 3.6f, thr, brk, drive.gear, drive.rpm, drive.engineThrottle);
        }
    }
    fclose(csv);
    FILE* f = NULL;
    if (fopen_s(&f, argv[1], "wb") != 0 || f == NULL)
    {
        return 1;
    }
    unsigned frames = (unsigned)mono.size(), bytes = frames * 4;
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + bytes);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, 2);
    put32(f, (unsigned)fs);
    put32(f, (unsigned)fs * 4);
    put16(f, 4);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, bytes);
    float peak = 0.0f;
    for (unsigned i = 0; i < frames; ++i)
    {
        float s = mono[i];
        peak = fabsf(s) > peak ? fabsf(s) : peak;
        int q = (int)(s * 30000.0f);
        q = q > 32767 ? 32767 : (q < -32768 ? -32768 : q);
        put16(f, (unsigned)(q & 0xffff));
        put16(f, (unsigned)(q & 0xffff));
    }
    fclose(f);
    printf("wrote %s: %.1f s, peak %.2f\n", argv[1], frames / fs, peak);
    return 0;
}

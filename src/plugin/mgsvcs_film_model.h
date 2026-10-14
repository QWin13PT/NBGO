// Film look model (ADR-0047), C++ port of tools/film_model.py: a 5247-style negative printed on Kodak 2383 and projected.
// No D3D here, so the offline check (tests/emu/film_emu.cpp) builds the same code. Same maths and defaults as the Python
// reference; tests/emu/run_film_emu.bat compares the two LUTs.
//
//   scene light -> negative layers (spectral overlap) -> negative curves (toe / straight / shoulder) + inter-image + flash
//   -> printing density -> printer lights (timed to Kodak's LAD, then to a visually neutral grey) + printer points
//   -> Kodak 2383 curves (measured) -> dye amounts x 2383 dye spectra (measured) x xenon lamp x CIE 1931 -> D65 display
#pragma once

#include <math.h>
#include <string.h>

#include "mgsvcs_film_data.h"

static const double kFilmGrey = 0.18;
static const double kFilmCubeMin = -9.0;    // stops relative to grey spanned by the 3D LUT
static const double kFilmCubeMax = 7.0;
static const double kFilmLad[3] = { 1.09, 1.06, 1.03 };   // Kodak LAD for 2383, Status A R, G, B
static const double kFilmPointLogE = 0.025;                // one printer point
static const double kFilmLuma[3] = { 0.2126, 0.7152, 0.0722 };

struct FilmParams
{
    double flash;            // negative pre-exposure, fraction of grey
    double negGamma[3];
    double toeStops;
    double toeSharp;
    double shoulderStops;
    double shoulderSharp;
    double layerOverlap;
    double interlayer;
    double interlayerRed;
    double dyeCrosstalk;
    double points[3];        // printer points R, G, B
    double printContrast;
    double lampKelvin;
    double flare;
};

static void film_defaults(FilmParams* p)
{
    p->flash = 0.08;
    p->negGamma[0] = 0.60;
    p->negGamma[1] = 0.62;
    p->negGamma[2] = 0.66;
    p->toeStops = -3.5;
    p->toeSharp = 3.5;
    p->shoulderStops = 5.0;
    p->shoulderSharp = 2.5;
    p->layerOverlap = 0.07;
    p->interlayer = 0.22;
    p->interlayerRed = 0.10;
    p->dyeCrosstalk = 0.04;
    p->points[0] = p->points[1] = p->points[2] = 0.0;
    p->printContrast = 1.0;
    p->lampKelvin = 5900.0;
    p->flare = 0.004;
}

// numpy.interp: xp ascending (plateaus allowed), clamped at both ends.
static double film_interp(double x, const double* xp, const double* fp, int n)
{
    if (x <= xp[0])
    {
        return fp[0];
    }
    if (x >= xp[n - 1])
    {
        return fp[n - 1];
    }
    int lo = 0;
    int hi = n - 1;
    while (hi - lo > 1)
    {
        int mid = (lo + hi) / 2;
        if (xp[mid] <= x)
        {
            lo = mid;
        }
        else
        {
            hi = mid;
        }
    }
    double d = xp[hi] - xp[lo];
    return d > 0.0 ? fp[lo] + (fp[hi] - fp[lo]) * (x - xp[lo]) / d : fp[hi];
}

static double film_softplus(double x, double k)
{
    double z = k * x;
    return (z > 30.0 ? z : (z < -30.0 ? exp(z) : log1p(exp(z)))) / k;
}

static double film_g(double x, double mu, double s1, double s2)
{
    double s = x < mu ? s1 : s2;
    double t = (x - mu) / s;
    return exp(-0.5 * t * t);
}

struct FilmModel
{
    FilmParams p;
    double loge[kFilmHdN];
    double d[3][kFilmHdN];
    double wl[kFilmWlN];
    double dye[3][kFilmWlN];   // cyan, magenta, yellow (absorb R, G, B)
    double lampCmf[kFilmWlN][3];
    double whiteY;
    double adapt[3][3];        // Bradford, print white -> D65, then XYZ -> linear sRGB folded in
    double sens[3][3];
    double negDye[3][3];
    double lights[3];
    double ladE[3];
    double gain;
};

static void film_mat3_mul(const double a[3][3], const double b[3][3], double out[3][3])
{
    double t[3][3];
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j)
        {
            t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
        }
    }
    memcpy(out, t, sizeof(t));
}

static void film_mat3_inv(const double m[3][3], double out[3][3])
{
    double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
        m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    double id = 1.0 / det;
    out[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * id;
    out[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * id;
    out[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * id;
    out[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * id;
    out[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * id;
    out[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * id;
    out[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * id;
    out[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * id;
    out[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * id;
}

// Steps 1-3: log10 scene RGB -> negative printing density.
static void film_printing_density(const FilmModel* m, const double l10[3], double out[3])
{
    const FilmParams& p = m->p;
    double rgb[3] = { pow(10.0, l10[0]), pow(10.0, l10[1]), pow(10.0, l10[2]) };
    double dd[3];
    const double ut = p.toeStops * log10(2.0);
    const double us = p.shoulderStops * log10(2.0);
    for (int i = 0; i < 3; ++i)
    {
        double e = m->sens[i][0] * rgb[0] + m->sens[i][1] * rgb[1] + m->sens[i][2] * rgb[2];
        e = (e > 0.0 ? e : 0.0) + p.flash * kFilmGrey;
        e = e > 1e-9 ? e : 1e-9;
        double u = log10(e / kFilmGrey);
        dd[i] = p.negGamma[i] * (film_softplus(u - ut, p.toeSharp / 0.30) - film_softplus(u - us, p.shoulderSharp / 0.30));
    }
    double mean = (dd[0] + dd[1] + dd[2]) / 3.0;
    double ii[3] = { p.interlayer + p.interlayerRed, p.interlayer, p.interlayer };
    for (int i = 0; i < 3; ++i)
    {
        dd[i] = dd[i] + ii[i] * (dd[i] - mean);
    }
    for (int i = 0; i < 3; ++i)
    {
        out[i] = m->negDye[i][0] * dd[0] + m->negDye[i][1] * dd[1] + m->negDye[i][2] * dd[2];
    }
}

// Steps 4-5: -> print Status A density (printer points included unless noPoints).
static void film_print_density(const FilmModel* m, const double l10[3], double out[3], int noPoints)
{
    double pd[3];
    film_printing_density(m, l10, pd);
    for (int i = 0; i < 3; ++i)
    {
        double e = m->lights[i] - pd[i] + (noPoints ? 0.0 : m->p.points[i] * kFilmPointLogE);
        double x = m->ladE[i] + (e - m->ladE[i]) * m->p.printContrast;
        out[i] = film_interp(x, m->loge, m->d[i], kFilmHdN);
    }
}

// Step 6: print density -> XYZ (Y = 1 for the clear print).
static void film_xyz(const FilmModel* m, const double amounts[3], double xyz[3])
{
    xyz[0] = xyz[1] = xyz[2] = 0.0;
    for (int k = 0; k < kFilmWlN; ++k)
    {
        double dens = amounts[0] * m->dye[0][k] + amounts[1] * m->dye[1][k] + amounts[2] * m->dye[2][k];
        double t = pow(10.0, -dens);
        xyz[0] += t * m->lampCmf[k][0];
        xyz[1] += t * m->lampCmf[k][1];
        xyz[2] += t * m->lampCmf[k][2];
    }
}

static void film_display_raw(const FilmModel* m, const double dprint[3], double rgb[3])
{
    double xyz[3];
    film_xyz(m, dprint, xyz);
    for (int i = 0; i < 3; ++i)
    {
        xyz[i] /= m->whiteY;
    }
    for (int i = 0; i < 3; ++i)
    {
        rgb[i] = m->adapt[i][0] * xyz[0] + m->adapt[i][1] * xyz[1] + m->adapt[i][2] * xyz[2];
    }
}

static void film_init(FilmModel* m, const FilmParams* params)
{
    memset(m, 0, sizeof(*m));
    m->p = *params;
    for (int i = 0; i < kFilmHdN; ++i)
    {
        m->loge[i] = kFilmHdLogE0 + kFilmHdStep * i;
        m->d[0][i] = kFilmHdR[i];
        m->d[1][i] = kFilmHdG[i];
        m->d[2][i] = kFilmHdB[i];
    }
    double lampMax = 0.0;
    double lamp[kFilmWlN];
    for (int k = 0; k < kFilmWlN; ++k)
    {
        double w = kFilmWl0 + kFilmWlStep * k;
        m->wl[k] = w;
        m->dye[0][k] = kFilmDyeC[k];
        m->dye[1][k] = kFilmDyeM[k];
        m->dye[2][k] = kFilmDyeY[k];
        double lam = w * 1e-9;
        lamp[k] = 3.741771852e-16 / (pow(lam, 5.0) * (exp(1.438776877e-2 / (lam * m->p.lampKelvin)) - 1.0));
        lampMax = lamp[k] > lampMax ? lamp[k] : lampMax;
    }
    for (int k = 0; k < kFilmWlN; ++k)
    {
        // CIE 1931 2-degree observer, multi-lobe fit (Wyman, Sloan, Shirley 2013)
        double w = m->wl[k];
        double x = 1.056 * film_g(w, 599.8, 37.9, 31.0) + 0.362 * film_g(w, 442.0, 16.0, 26.7) - 0.065 * film_g(w, 501.1, 20.4, 26.2);
        double y = 0.821 * film_g(w, 568.8, 46.9, 40.5) + 0.286 * film_g(w, 530.9, 16.3, 31.1);
        double z = 1.217 * film_g(w, 437.0, 11.8, 36.0) + 0.681 * film_g(w, 459.0, 26.0, 13.8);
        double l = lamp[k] / lampMax;
        m->lampCmf[k][0] = l * x;
        m->lampCmf[k][1] = l * y;
        m->lampCmf[k][2] = l * z;
    }
    // Print white = clear film (each dye at its minimum density).
    double dmin[3];
    for (int i = 0; i < 3; ++i)
    {
        dmin[i] = m->d[i][0];
        for (int k = 1; k < kFilmHdN; ++k)
        {
            dmin[i] = m->d[i][k] < dmin[i] ? m->d[i][k] : dmin[i];
        }
    }
    double white[3];
    film_xyz(m, dmin, white);
    m->whiteY = white[1];
    {
        static const double brad[3][3] = { { 0.8951, 0.2664, -0.1614 }, { -0.7502, 1.7135, 0.0367 }, { 0.0389, -0.0685, 1.0296 } };
        static const double toSrgb[3][3] = { { 3.2404542, -1.5371385, -0.4985314 }, { -0.9692660, 1.8760108, 0.0415560 },
            { 0.0556434, -0.2040259, 1.0572252 } };
        static const double d65[3] = { 0.95047, 1.0, 1.08883 };
        double srcW[3] = { white[0] / white[1], 1.0, white[2] / white[1] };
        double s[3], dd[3];
        for (int i = 0; i < 3; ++i)
        {
            s[i] = brad[i][0] * srcW[0] + brad[i][1] * srcW[1] + brad[i][2] * srcW[2];
            dd[i] = brad[i][0] * d65[0] + brad[i][1] * d65[1] + brad[i][2] * d65[2];
        }
        double diag[3][3] = { { dd[0] / s[0], 0, 0 }, { 0, dd[1] / s[1], 0 }, { 0, 0, dd[2] / s[2] } };
        double inv[3][3], t1[3][3], t2[3][3];
        film_mat3_inv(brad, inv);
        film_mat3_mul(diag, brad, t1);
        film_mat3_mul(inv, t1, t2);
        film_mat3_mul(toSrgb, t2, m->adapt);
    }
    {
        double o = m->p.layerOverlap;
        double mm[3][3] = { { 1 - 2 * o, 2 * o, 0.0 }, { o, 1 - 2 * o, o }, { 0.0, 2 * o, 1 - 2 * o } };
        for (int i = 0; i < 3; ++i)
        {
            double sum = mm[i][0] + mm[i][1] + mm[i][2];
            for (int j = 0; j < 3; ++j)
            {
                m->sens[i][j] = mm[i][j] / sum;
            }
        }
        double c = m->p.dyeCrosstalk;
        double nd[3][3] = { { 1.0, c, c * 0.5 }, { c * 0.5, 1.0, c }, { c * 0.25, c, 1.0 } };
        memcpy(m->negDye, nd, sizeof(nd));
    }
    // Printer lights: Kodak's LAD for grey, then red and blue trimmed until grey projects neutral.
    double grey[3] = { log10(kFilmGrey), log10(kFilmGrey), log10(kFilmGrey) };
    double pdGrey[3];
    film_printing_density(m, grey, pdGrey);
    for (int i = 0; i < 3; ++i)
    {
        m->ladE[i] = film_interp(kFilmLad[i], m->d[i], m->loge, kFilmHdN);
        m->lights[i] = m->ladE[i] + pdGrey[i];
    }
    for (int it = 0; it < 40; ++it)
    {
        double dp[3], g[3];
        film_print_density(m, grey, dp, 1);
        film_display_raw(m, dp, g);
        m->lights[0] += 0.5 * log10((g[0] > 1e-9 ? g[0] : 1e-9) / g[1]);
        m->lights[2] += 0.5 * log10((g[2] > 1e-9 ? g[2] : 1e-9) / g[1]);
    }
    // Display white = the brightest neutral the negative + print can project.
    double top[3] = { grey[0] + 12 * log10(2.0), grey[1] + 12 * log10(2.0), grey[2] + 12 * log10(2.0) };
    double dp[3], g[3];
    film_print_density(m, top, dp, 0);
    film_display_raw(m, dp, g);
    double mx = g[0] > g[1] ? (g[0] > g[2] ? g[0] : g[2]) : (g[1] > g[2] ? g[1] : g[2]);
    m->gain = 1.0 / (mx > 1e-6 ? mx : 1e-6);
}

// Scene (log10 RGB) -> display-linear RGB in [0, 1].
static void film_display(const FilmModel* m, const double l10[3], double out[3])
{
    double dp[3], rgb[3];
    film_print_density(m, l10, dp, 0);
    film_display_raw(m, dp, rgb);
    const double fl = m->p.flare;
    for (int i = 0; i < 3; ++i)
    {
        rgb[i] = (rgb[i] * m->gain + fl) / (1.0 + fl);
    }
    // Gamut: colours outside sRGB are pulled toward their own luminance until every channel is >= 0.
    double y = rgb[0] * kFilmLuma[0] + rgb[1] * kFilmLuma[1] + rgb[2] * kFilmLuma[2];
    y = y > 0.0 ? y : 0.0;
    double lo = rgb[0] < rgb[1] ? (rgb[0] < rgb[2] ? rgb[0] : rgb[2]) : (rgb[1] < rgb[2] ? rgb[1] : rgb[2]);
    double t = 1.0;
    if (lo < 0.0)
    {
        double den = y - lo;
        t = y / (den > 1e-9 ? den : 1e-9);
        t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    }
    for (int i = 0; i < 3; ++i)
    {
        double v = y + (rgb[i] - y) * t;
        v = v > 0.0 ? v : 0.0;
        out[i] = v < 1.0 ? v : 1.0;
    }
}

static double film_srgb_encode(double x)
{
    x = x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
    return x <= 0.0031308 ? x * 12.92 : 1.055 * pow(x, 1.0 / 2.4) - 0.055;
}

// The 3D LUT the grade shader samples: n^3 texels, x = red, y = green, z = blue, each axis kFilmCubeMin..Max stops
// around grey; values = display output sRGB-encoded (interpolating in the encoded domain halves the LUT error).
// out: RGBA 16-bit UNORM, (z * n + y) * n + x. rowStart / rowEnd: z slices to fill (for threading).
static void film_build_lut(const FilmModel* m, int n, unsigned short* out, int zStart, int zEnd)
{
    for (int z = zStart; z < zEnd; ++z)
    {
        for (int y = 0; y < n; ++y)
        {
            for (int x = 0; x < n; ++x)
            {
                int idx[3] = { x, y, z };
                double l10[3], o[3];
                for (int i = 0; i < 3; ++i)
                {
                    double st = kFilmCubeMin + (kFilmCubeMax - kFilmCubeMin) * idx[i] / (double)(n - 1);
                    l10[i] = log10(kFilmGrey) + st * log10(2.0);
                }
                film_display(m, l10, o);
                unsigned short* px = out + 4 * ((size_t)(z * n + y) * n + x);
                for (int i = 0; i < 3; ++i)
                {
                    px[i] = (unsigned short)(film_srgb_encode(o[i]) * 65535.0 + 0.5);
                }
                px[3] = 65535;
            }
        }
    }
}

// Film luminance along the grey axis at `stops` relative to grey (display linear).
static double film_grey_out(const FilmModel* m, double stops)
{
    double l = log10(kFilmGrey) + stops * log10(2.0);
    double v[3] = { l, l, l }, o[3];
    film_display(m, v, o);
    return o[0] * kFilmLuma[0] + o[1] * kFilmLuma[1] + o[2] * kFilmLuma[2];
}

// The game's tone curve, so the film can undo it. curve: 0 = Fox TppTonemap (measured a, T, b), 1 = Gran Turismo.
struct FilmGameCurve
{
    int curve;
    double gtP, gtA, gtM, gtL, gtC, gtB;
};

static double film_game_curve(const FilmGameCurve* g, double x)
{
    if (g->curve == 0)
    {
        const double a = 4.9, T = 0.60, b = 0.45;   // FINDINGS: Fox TppTonemap measured in Angola
        return x <= T ? x : T + b - 1.0 / (a * (x - T + b));
    }
    double P = g->gtP, a = g->gtA, m = g->gtM, l = g->gtL, c = g->gtC, b = g->gtB;
    double l0 = ((P - m) * l) / a;
    double S0 = m + l0;
    double S1 = m + a * l0;
    double den = P - S1;
    double C2 = (a * P) / (den > 1e-5 ? den : 1e-5);
    double CP = -C2 / P;
    double t = x / m;
    t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    double w0 = 1.0 - t * t * (3.0 - 2.0 * t);
    double w2 = x >= m + l0 ? 1.0 : 0.0;
    double w1 = 1.0 - w0 - w2;
    double T = m * pow(fabs((x > 0.0 ? x : 0.0) / m), c) + b;
    double S = P - (P - S1) * exp(CP * (x - S0));
    double L = m + a * (x - m);
    return T * w0 + L * w1 + S * w2;
}

// 1D tables for the shader, the meter and the grain (each n entries):
//   inv[i]    : log2 of the scene light for display-linear brightest channel m = i / (n - 1): the game curve's inverse
//               in shadows / mid-tones, handing over toward white to the film's own inverse (ADR-0047 decision 3).
//   timing[i] : print timing in stops for a frame whose log-average scene light is grey * 2^s,
//               s = kFilmCubeMin + (kFilmCubeMax - kFilmCubeMin) * i / (n - 1): the film then shows that frame as bright
//               as the game's curve would have (decision 4).
//   slope[i]  : d display-linear / d log10 exposure of the film's grey axis where it shows display-linear i / (n - 1):
//               carries the negative's density grain to the screen (film_grain_ps.hlsl).
static void film_build_tables(const FilmModel* m, const FilmGameCurve* gc, int n, float* inv, float* timing, float* slope)
{
    enum { kS = 721 };
    double st[kS], fo[kS];
    for (int i = 0; i < kS; ++i)
    {
        st[i] = -10.0 + 18.0 * i / (kS - 1);
        fo[i] = film_grey_out(m, st[i]) + i * 1e-9;
        if (i > 0 && fo[i] < fo[i - 1])
        {
            fo[i] = fo[i - 1] + 1e-12;
        }
    }
    enum { kG = 8001 };
    double gx[kG], gy[kG];
    for (int i = 0; i < kG; ++i)
    {
        gx[i] = i < 4000 ? i / 3999.0 : exp(log(1.0001) + (log(64.0) - log(1.0001)) * (i - 4000) / (kG - 4001.0));
        gy[i] = film_game_curve(gc, gx[i]);
        if (i > 0 && gy[i] < gy[i - 1])
        {
            gy[i] = gy[i - 1];
        }
    }
    for (int i = 0; i < n; ++i)
    {
        double mm = i / (double)(n - 1);
        mm = mm > 1e-6 ? mm : 1e-6;
        double xg = film_interp(mm, gy, gx, kG);
        xg = xg > 1e-8 ? xg : 1e-8;
        double xf = kFilmGrey * pow(2.0, film_interp(mm < fo[kS - 1] ? mm : fo[kS - 1], fo, st, kS));
        double t = (mm - 0.55) / (0.95 - 0.55);
        t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
        double w = t * t * (3.0 - 2.0 * t);
        inv[i] = (float)(((1.0 - w) * log(xg) + w * log(xf)) / log(2.0));
    }
    for (int i = 0; i < n; ++i)
    {
        double s = kFilmCubeMin + (kFilmCubeMax - kFilmCubeMin) * i / (double)(n - 1);
        double avg = kFilmGrey * pow(2.0, s);
        double target = film_game_curve(gc, avg);
        target = target < fo[kS - 1] ? target : fo[kS - 1];
        double need = film_interp(target, fo, st, kS);
        double v = need - s;
        timing[i] = (float)(v < -3.0 ? -3.0 : (v > 3.0 ? 3.0 : v));
    }
    if (slope != NULL)
    {
        double sl[kS];
        for (int i = 0; i < kS; ++i)
        {
            int a = i > 0 ? i - 1 : 0;
            int b = i < kS - 1 ? i + 1 : kS - 1;
            sl[i] = (fo[b] - fo[a]) / ((st[b] - st[a]) * log10(2.0));
        }
        for (int i = 0; i < n; ++i)
        {
            double v = i / (double)(n - 1);
            slope[i] = (float)film_interp(v < fo[kS - 1] ? v : fo[kS - 1], fo, sl, kS);
        }
    }
}

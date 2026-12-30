/************************************************************************

    deghost.cpp

    tbc-analyse - TBC output analysis GUI
    Multipath ghost cancellation

    This file is part of tbc-tools.
    SPDX-License-Identifier: GPL-3.0-or-later

************************************************************************/

#include "deghost.h"
#include "deghostnet.h"

#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <cstdio>

#include <fftw3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <thread>

namespace Deghost {

namespace {

constexpr qint32 SINC_BEFORE = 3;   // fractional delay interpolator: k in [-3, 4]
constexpr qint32 SINC_AFTER = 4;
constexpr qint32 SINC_TAPS = SINC_BEFORE + SINC_AFTER + 1;

// Windowed-sinc taps for a fractional position fr in [0, 1):
// value at (base + fr) = sum_k h[k + SINC_BEFORE] * x[base + k]
std::array<double, SINC_TAPS> sincTaps(double fr)
{
    std::array<double, SINC_TAPS> h{};
    const double half = SINC_TAPS / 2.0;
    double sum = 0.0;
    for (qint32 k = -SINC_BEFORE; k <= SINC_AFTER; k++) {
        const double x = k - fr;
        const double sinc = std::abs(x) < 1e-9 ? 1.0 : std::sin(M_PI * x) / (M_PI * x);
        const double window = 0.5 + 0.5 * std::cos(M_PI * x / half);
        h[k + SINC_BEFORE] = sinc * window;
        sum += h[k + SINC_BEFORE];
    }
    for (double &v : h) v /= sum;
    return h;
}

void parallelFor(qint32 count, const std::function<void(qint32)> &fn)
{
    const qint32 threads = std::max(1, std::min<qint32>(count, static_cast<qint32>(std::thread::hardware_concurrency())));
    std::atomic<qint32> next{0};
    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (qint32 t = 0; t < threads; t++) {
        pool.emplace_back([&]() {
            for (qint32 i = next++; i < count; i = next++) fn(i);
        });
    }
    for (auto &th : pool) th.join();
}

// IIR cancellation, in place (x becomes y; the past is already corrected)
void applyDeghost(float *x, qint64 n, const std::vector<Kernel> &kernels, float reference)
{
    if (kernels.empty()) return;
    // A pre-echo (negative delay) copies what comes later, so its inverse runs backwards in time
    std::vector<Kernel> post, pre;
    for (const Kernel &k : kernels) {
        if (k.taps.empty()) continue;
        (k.start < 0 ? pre : post).push_back(k);
    }
    if (!pre.empty()) {
        for (Kernel &k : pre) {
            // Mirror: taps[j] multiplies y[n - start - j], a sample after n; reversed, it is before it
            std::reverse(k.taps.begin(), k.taps.end());
            k.start = -k.start - static_cast<qint32>(k.taps.size()) + 1;
        }
        std::reverse(x, x + n);
        applyDeghost(x, n, pre, reference);
        std::reverse(x, x + n);
    }
    if (post.empty()) return;
    std::vector<float> offsets;
    std::vector<qint64> ready;   // first sample whose echo source is inside the field, per kernel
    qint64 first = n;
    for (const Kernel &k : post) {
        float s = 0.0f;
        for (float t : k.taps) s += t;
        offsets.push_back(reference * s);
        ready.push_back(k.start + static_cast<qint64>(k.taps.size()));
        first = std::min(first, ready.back());
    }
    // Each kernel from its own first sample: an echo whole lines late must not hold back the short ones
    for (qint64 i = std::max<qint64>(first, 0); i < n; i++) {
        float acc = x[i];
        for (size_t e = 0; e < post.size(); e++) {
            if (i < ready[e]) continue;
            const Kernel &k = post[e];
            const float *base = x + (i - k.start);
            float g = 0.0f;
            const qint32 taps = static_cast<qint32>(k.taps.size());
            for (qint32 j = 0; j < taps; j++) g += k.taps[j] * base[-j];
            acc -= g - offsets[e];
        }
        x[i] = acc;
    }
}

double median(std::vector<double> v)
{
    if (v.empty()) return 0.0;
    const size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + mid, v.end());
    return v[mid];
}

bool solve(std::vector<std::vector<double>> a, std::vector<double> b, std::vector<double> &x)
{
    const size_t n = b.size();
    for (size_t c = 0; c < n; c++) {
        size_t piv = c;
        for (size_t r = c + 1; r < n; r++) {
            if (std::abs(a[r][c]) > std::abs(a[piv][c])) piv = r;
        }
        if (std::abs(a[piv][c]) < 1e-12) return false;
        std::swap(a[c], a[piv]);
        std::swap(b[c], b[piv]);
        for (size_t r = c + 1; r < n; r++) {
            const double f = a[r][c] / a[c][c];
            for (size_t k = c; k < n; k++) a[r][k] -= f * a[c][k];
            b[r] -= f * b[c];
        }
    }
    x.assign(n, 0.0);
    for (size_t r = n; r-- > 0;) {
        double s = b[r];
        for (size_t k = r + 1; k < n; k++) s -= a[r][k] * x[k];
        x[r] = s / a[r][r];
    }
    return true;
}

// Largest echo amplitude detection may report: the inverse IIR needs |amp| < 1
constexpr double kMaxAmp = 0.95;
// Closest pre-echo detection looks for (samples)
constexpr double kPreMin = 12.0;

double absTapSum(const std::vector<Kernel> &ks)
{
    double s = 0.0;
    for (const Kernel &k : ks) {
        for (float t : k.taps) s += std::abs(t);
    }
    return s;
}

struct Template {
    std::vector<double> line;
    qint32 lines = 0;
    double noise = 0.0;     // median standard deviation of the active area of the lines used
};

// Median line of the blank VBI lines in the given field range
bool buildTemplate(RawTbcReader &reader, const Geometry &g, qint32 f0, qint32 f1, qint32 samples, Template &out)
{
    const qint32 w = g.fieldWidth;
    const qint32 r0 = g.activeVideoStart + 20;
    const qint32 r1 = g.activeVideoEnd - 10;
    if (r1 - r0 < 50) return false;

    f0 = std::max(0, f0);
    f1 = (f1 < 0) ? reader.numberOfFields() : std::min(f1, reader.numberOfFields());
    if (f1 <= f0) return false;
    const qint32 step = std::max(1, (f1 - f0) / std::max(1, samples));
    std::vector<qint32> ids;
    for (qint32 f = f0; f < f1; f += step) ids.push_back(f);

    struct Cand {
        double mean;
        double sd;
        std::vector<float> line;
    };
    std::vector<std::vector<Cand>> perField(ids.size());
    const qint32 lastLine = std::min(22, g.fieldHeight);
    parallelFor(static_cast<qint32>(ids.size()), [&](qint32 idx) {
        std::vector<float> field;
        if (!reader.readField(ids[idx], field)) return;
        for (qint32 l = 3; l < lastLine; l++) {
            const float *line = field.data() + static_cast<qint64>(l) * w;
            double mean = 0.0;
            for (qint32 i = r0; i < r1; i++) mean += line[i];
            mean /= (r1 - r0);
            double var = 0.0;
            for (qint32 i = r0; i < r1; i++) var += (line[i] - mean) * (line[i] - mean);
            var /= (r1 - r0);
            float tip = std::numeric_limits<float>::max();
            for (qint32 i = 0; i < std::min(60, w); i++) tip = std::min(tip, line[i]);
            // flat active area, and a proper sync tip below it (rejects broad vsync pulses)
            if (std::sqrt(var) < 1000.0 && mean - tip > 8000.0) {
                perField[idx].push_back({mean, std::sqrt(var), std::vector<float>(line, line + w)});
            }
        }
    });

    std::vector<Cand> cands;
    for (auto &v : perField) {
        for (auto &c : v) cands.push_back(std::move(c));
    }
    if (cands.size() < 20) return false;
    std::vector<double> means;
    for (const auto &c : cands) means.push_back(c.mean);
    const double m = median(means);
    cands.erase(std::remove_if(cands.begin(), cands.end(), [m](const Cand &c) { return std::abs(c.mean - m) >= 2000.0; }),
                cands.end());
    if (cands.size() > 6000) cands.resize(6000);
    if (cands.size() < 20) return false;

    std::vector<double> sds;
    for (const auto &c : cands) sds.push_back(c.sd);
    out.noise = median(sds);

    out.line.assign(w, 0.0);
    std::vector<double> col(cands.size());
    for (qint32 i = 0; i < w; i++) {
        for (size_t c = 0; c < cands.size(); c++) col[c] = cands[c].line[i];
        out.line[i] = median(col);
    }
    out.lines = static_cast<qint32>(cands.size());
    return true;
}

double templateReference(const Template &t, const Geometry &g)
{
    std::vector<double> reg(t.line.begin() + g.activeVideoStart + 20, t.line.begin() + g.activeVideoEnd - 10);
    return median(reg);
}

// ---- Picture echoes
// Some ghosts never reach the VBI: they were already in the programme material
// (a telecine or link at the station) before the sync was regenerated. They are
// found in the picture itself: a fixed echo shows as a stable peak in the
// cepstrum of the line derivative, averaged over many fields of different
// content, and its amplitude is the one that leaves no correlation at that lag.
struct PictureData {
    std::vector<std::vector<float>> fields;   // raw fields (whole stream)
    qint32 w = 0, h = 0, x0 = 0, x1 = 0, y0 = 0, y1 = 0;
};

void pictureDerivative(const PictureData &p, const std::vector<float> &f, std::vector<double> &g)
{
    const qint32 len = p.x1 - p.x0 - 1;
    g.assign(static_cast<size_t>(p.y1 - p.y0) * len, 0.0);
    for (qint32 y = p.y0; y < p.y1; y++) {
        const float *line = f.data() + static_cast<size_t>(y) * p.w + p.x0;
        double *out = g.data() + static_cast<size_t>(y - p.y0) * len;
        double mean = 0.0;
        for (qint32 x = 0; x < len; x++) mean += (out[x] = line[x + 1] - line[x]);
        mean /= len;
        for (qint32 x = 0; x < len; x++) out[x] -= mean;
    }
}

// Normalised correlation of the derivative with itself delayed by tau (fractional)
double pictureCorrelation(const PictureData &p, const std::vector<Kernel> &ks, float ref, double tau)
{
    const qint32 len = p.x1 - p.x0 - 1;
    const qint32 i = static_cast<qint32>(std::floor(tau));
    const double fr = tau - i;
    if (i + 1 >= len) return 0.0;
    std::vector<double> sab(p.fields.size()), saa(p.fields.size()), sbb(p.fields.size());
    parallelFor(static_cast<qint32>(p.fields.size()), [&](qint32 fi) {
        std::vector<float> f = p.fields[fi];
        if (!ks.empty()) applyDeghost(f.data(), static_cast<qint64>(f.size()), ks, ref);
        std::vector<double> g;
        pictureDerivative(p, f, g);
        double ab = 0, aa = 0, bb = 0;
        for (qint32 y = 0; y < p.y1 - p.y0; y++) {
            const double *row = g.data() + static_cast<size_t>(y) * len;
            for (qint32 x = i + 1; x < len; x++) {
                const double a = row[x];
                const double b = (1.0 - fr) * row[x - i] + fr * row[x - i - 1];
                ab += a * b; aa += a * a; bb += b * b;
            }
        }
        sab[fi] = ab; saa[fi] = aa; sbb[fi] = bb;
    });
    double ab = 0, aa = 0, bb = 0;
    for (size_t k = 0; k < sab.size(); k++) { ab += sab[k]; aa += saa[k]; bb += sbb[k]; }
    return (aa > 0 && bb > 0) ? ab / std::sqrt(aa * bb) : 0.0;
}

std::vector<Echo> findPictureEchoes(const PictureData &p, const std::vector<Kernel> &known,
                                    const std::vector<Echo> &knownEchoes, float ref, qint32 tauMin)
{
    std::vector<Echo> found;
    const qint32 len = p.x1 - p.x0 - 1;
    if (p.fields.size() < 8 || len < 128) return found;
    qint32 n = 1;
    while (n < len) n *= 2;
    const qint32 bins = n / 2 + 1;

    // Autocorrelation of the line derivative (after the known echoes), per field.
    // Content correlations change from picture to picture and average out; a
    // fixed echo keeps the same lag and sign in every field.
    while (n < 2 * len) n *= 2;
    const qint32 nb = n / 2 + 1;
    std::vector<std::vector<double>> fieldPower;
    {
        std::vector<double> in(n);
        fftw_complex *out = fftw_alloc_complex(nb);
        fftw_plan plan = fftw_plan_dft_r2c_1d(n, in.data(), out, FFTW_ESTIMATE);
        for (const std::vector<float> &raw : p.fields) {
            std::vector<float> f = raw;
            if (!known.empty()) applyDeghost(f.data(), static_cast<qint64>(f.size()), known, ref);
            std::vector<double> g;
            pictureDerivative(p, f, g);
            std::vector<double> power(nb, 0.0);
            for (qint32 y = 0; y < p.y1 - p.y0; y++) {
                std::fill(in.begin(), in.end(), 0.0);
                std::copy(g.begin() + static_cast<size_t>(y) * len, g.begin() + static_cast<size_t>(y + 1) * len, in.begin());
                fftw_execute(plan);
                for (qint32 k = 0; k < nb; k++) power[k] += out[k][0] * out[k][0] + out[k][1] * out[k][1];
            }
            fieldPower.push_back(std::move(power));
        }
        fftw_destroy_plan(plan);
        fftw_free(out);
    }
    // Up to half the line, so every lag still has half the picture to compare
    const qint32 lagMax = len / 2;
    if (lagMax <= tauMin + 8) return found;

    auto correlation = [&](size_t from, size_t to) {
        std::vector<double> sum(nb, 0.0);
        for (size_t f = from; f < to; f++) {
            for (qint32 k = 0; k < nb; k++) sum[k] += fieldPower[f][k];
        }
        std::vector<double> time(n);
        fftw_complex *spec = fftw_alloc_complex(nb);
        for (qint32 k = 0; k < nb; k++) { spec[k][0] = sum[k]; spec[k][1] = 0.0; }
        fftw_plan inv = fftw_plan_dft_c2r_1d(n, spec, time.data(), FFTW_ESTIMATE);
        fftw_execute(inv);
        fftw_destroy_plan(inv);
        fftw_free(spec);
        std::vector<double> r(lagMax + 2, 0.0);
        for (qint32 q = 0; q <= lagMax + 1; q++) r[q] = time[0] > 0 ? time[q] / time[0] : 0.0;
        return r;
    };
    const size_t nf = fieldPower.size();
    const std::vector<double> r = correlation(0, nf);
    std::vector<std::vector<double>> parts;
    for (size_t k = 0; k < 4; k++) parts.push_back(correlation(k * nf / 4, (k + 1) * nf / 4));

    struct Peak { double z; qint32 lag; };
    std::vector<Peak> peaks;
    for (qint32 q = tauMin + 1; q <= lagMax; q++) {
        if (std::abs(r[q]) < 0.025) continue;
        if (std::abs(r[q]) < std::abs(r[q - 1]) || std::abs(r[q]) < std::abs(r[q + 1])) continue;
        // Same sign and still clear in every quarter of the fields
        auto halfOk = [&](const std::vector<double> &h) {
            double best = 0.0;
            for (qint32 k = q - 1; k <= q + 1; k++) {
                if (std::abs(h[k]) > std::abs(best)) best = h[k];
            }
            return std::abs(best) >= 0.015 && (best > 0) == (r[q] > 0);
        };
        bool nearKnown = false;
        for (const Echo &e : knownEchoes) {
            if (std::abs(q - e.tau) < 10.0) nearKnown = true;   // the FIR kernel (±6) covers the echo's own shape
        }
        bool stable = true;
        for (const std::vector<double> &part : parts) stable = stable && halfOk(part);
        if (qEnvironmentVariableIsSet("DEGHOST_DEBUG")) {
            fprintf(stderr, "corr peak %d r=%+.3f halves %s%s\n", q, r[q], stable ? "ok" : "no", nearKnown ? " (known)" : "");
        }
        if (!nearKnown && stable) peaks.push_back({r[q], q});
    }
    std::sort(peaks.begin(), peaks.end(), [](const Peak &a, const Peak &b) { return std::abs(a.z) > std::abs(b.z); });

    std::vector<Kernel> ks = known;
    for (const Peak &pk : peaks) {
        if (found.size() >= 3) break;
        // Fractional delay: where the remaining correlation is strongest
        double bestTau = pk.lag, bestC = 0.0;
        for (double t = pk.lag - 1.5; t <= pk.lag + 1.5; t += 0.25) {
            const double c = pictureCorrelation(p, ks, ref, t);
            if (std::abs(c) > std::abs(bestC)) { bestC = c; bestTau = t; }
        }
        if (std::abs(bestC) < 0.015) continue;
        // Amplitude that leaves no correlation at that delay (nearly linear in a)
        auto corrWith = [&](double a) {
            std::vector<Kernel> e = ks;
            e.push_back(kernelFromEcho({bestTau, a}));
            return pictureCorrelation(p, e, ref, bestTau);
        };
        const double c0 = bestC;
        const double c1 = corrWith(0.1);
        if (std::abs(c0 - c1) < 1e-6) continue;
        double a = 0.1 * c0 / (c0 - c1);
        const double ca = corrWith(a);
        if (std::abs(ca - c0) > 1e-6) a = a * c0 / (c0 - ca);   // one secant step
        // A real echo's amplitude is close to the correlation it leaves; content
        // that merely resembles itself at that lag needs a much larger one
        if (std::abs(a) > 1.6 * std::abs(c0) + 0.01 || (a > 0) != (c0 > 0)) {
            if (qEnvironmentVariableIsSet("DEGHOST_DEBUG")) fprintf(stderr, "reject %.2f: a=%+.3f vs r=%+.3f\n", bestTau, a, c0);
            continue;
        }
        a = std::clamp(a, -kMaxAmp, kMaxAmp);
        if (std::abs(a) < 0.015) continue;
        ks.push_back(kernelFromEcho({bestTau, a}));
        found.push_back({bestTau, a});
    }
    return found;
}

// ---- Whole-picture estimation (no usable VBI)
// Some captures carry no real VBI: the decoder blanked those lines, or there are none. An echo
// at delay tau still leaves its mark on the whole picture: it multiplies the spectrum by
// |1 + a e^{-j w tau}|^2, a comb-shaped ripple that real pictures do not have. Averaged over
// many lines and fields of different content, the spectrum of the line derivative is smooth;
// the echoes are the ones whose inverse leaves it smoothest.
class PictureSpectrum {
public:
    bool build(RawTbcReader &reader, const Geometry &g, qint32 f0, qint32 f1, qint32 wanted)
    {
        const qint32 w = g.fieldWidth;
        const qint32 x0 = g.activeVideoStart + 4;
        const qint32 x1 = g.activeVideoEnd - 4;
        const qint32 len = x1 - x0 - 1;
        if (len < 200) return false;
        const qint32 y0 = std::max(10, g.fieldHeight / 10);
        const qint32 y1 = g.fieldHeight - 4;
        f0 = std::max(0, f0);
        f1 = std::min(f1 < 0 ? reader.numberOfFields() : f1, reader.numberOfFields());
        const qint32 count = f1 - f0;
        if (count <= 0) return false;
        const qint32 want = std::min(wanted, count);

        n = 1024;
        while (n < len) n *= 2;
        const qint32 nb = n / 2 + 1;
        power.assign(nb, 0.0);
        std::vector<double> win(len);
        for (qint32 i = 0; i < len; i++) win[i] = 0.5 - 0.5 * std::cos(2.0 * M_PI * (i + 0.5) / len);
        // How much of the window still overlaps itself at each lag: a long echo only shares that part
        // of the line with the picture it copies, so its ripple in the spectrum is that much weaker
        overlap.assign(len, 0.0);
        double w2 = 0.0;
        for (qint32 i = 0; i < len; i++) w2 += win[i] * win[i];
        for (qint32 lag = 0; lag < len; lag++) {
            double c = 0.0;
            for (qint32 i = 0; i + lag < len; i++) c += win[i] * win[i + lag];
            overlap[lag] = c / w2;
        }

        std::vector<double> in(n, 0.0);
        fftw_complex *out = fftw_alloc_complex(nb);
        fftw_plan plan = fftw_plan_dft_r2c_1d(n, in.data(), out, FFTW_ESTIMATE);
        std::vector<float> field;
        averageLine.assign(w, 0.0);
        for (qint32 k = 0; k < want; k++) {
            const qint32 index = f0 + static_cast<qint32>((static_cast<qint64>(k) * count) / want);
            if (!reader.readField(index, field)) continue;
            for (qint32 y = y0; y < y1; y++) {
                const float *whole = field.data() + static_cast<qint64>(y) * w;
                for (qint32 i = 0; i < w; i++) averageLine[i] += whole[i];
                const float *line = whole + x0;
                double mean = 0.0;
                for (qint32 i = 0; i < len; i++) mean += line[i + 1] - line[i];
                mean /= len;
                for (qint32 i = 0; i < len; i++) in[i] = (line[i + 1] - line[i] - mean) * win[i];
                std::fill(in.begin() + len, in.end(), 0.0);
                fftw_execute(plan);
                for (qint32 b = 0; b < nb; b++) power[b] += out[b][0] * out[b][0] + out[b][1] * out[b][1];
                lines++;
            }
        }
        fftw_destroy_plan(plan);
        fftw_free(out);
        if (lines < 200) return false;
        for (double &v : averageLine) v /= lines;

        // Analysis band: above the lowest frequencies (picture content) and below the VHS
        // luma roll-off, where the spectrum is mostly noise
        const double lineRate = g.fieldHeight > 290 ? 15625.0 : 15734.0;
        const double fs = static_cast<double>(w) * lineRate;
        const double fLo = 0.15e6, fHi = std::min(2.6e6, 0.42 * fs);
        for (qint32 b = 0; b < nb; b++) {
            const double f = fs * b / n;
            if (f >= fLo && f <= fHi && power[b] > 0.0) {
                bins.push_back(b);
                logPower.push_back(std::log(power[b]));
            }
        }
        if (bins.size() < 40) return false;

        // Least-squares cubic over the band, as a projection: residual = (I - X (X'X)^-1 X') v
        const qint32 m = static_cast<qint32>(bins.size());
        basis.assign(4, std::vector<double>(m));
        for (qint32 i = 0; i < m; i++) {
            const double x = -1.0 + 2.0 * i / (m - 1);
            basis[0][i] = 1.0;
            basis[1][i] = x;
            basis[2][i] = x * x;
            basis[3][i] = x * x * x;
        }
        // Orthonormalise the basis (Gram-Schmidt) so the projection is a sum of dot products
        for (qint32 a = 0; a < 4; a++) {
            for (qint32 b = 0; b < a; b++) {
                double d = 0.0;
                for (qint32 i = 0; i < m; i++) d += basis[a][i] * basis[b][i];
                for (qint32 i = 0; i < m; i++) basis[a][i] -= d * basis[b][i];
            }
            double nn = 0.0;
            for (qint32 i = 0; i < m; i++) nn += basis[a][i] * basis[a][i];
            nn = std::sqrt(nn);
            for (qint32 i = 0; i < m; i++) basis[a][i] /= nn;
        }
        return true;
    }

    // Ripple left in the spectrum after removing these echoes (lower is better)
    double ripple(const std::vector<Echo> &echoes) const
    {
        const qint32 m = static_cast<qint32>(bins.size());
        std::vector<double> v(m);
        for (qint32 i = 0; i < m; i++) {
            const double wv = 2.0 * M_PI * bins[i] / n;
            // |1 + sum a e^-jwt|^2, with each cross term weighted by the window overlap at its lag
            double p = 1.0;
            for (size_t a = 0; a < echoes.size(); a++) {
                p += echoes[a].amp * echoes[a].amp + 2.0 * echoes[a].amp * overlapAt(std::abs(echoes[a].tau)) * std::cos(wv * echoes[a].tau);
                for (size_t b = 0; b < a; b++) {
                    const double d = echoes[a].tau - echoes[b].tau;
                    p += 2.0 * echoes[a].amp * echoes[b].amp * overlapAt(std::abs(d)) * std::cos(wv * d);
                }
            }
            v[i] = logPower[i] - std::log(std::max(p, 1e-6));
        }
        for (const auto &b : basis) {
            double d = 0.0;
            for (qint32 i = 0; i < m; i++) d += v[i] * b[i];
            for (qint32 i = 0; i < m; i++) v[i] -= d * b[i];
        }
        double e = 0.0;
        for (double x : v) e += x * x;
        return e / m;
    }

    // Shape of the spectrum over the band with its cubic trend taken out: the neural detector's input
    std::vector<float> bandResidual() const
    {
        std::vector<double> v = logPower;
        for (const auto &b : basis) {
            double d = 0.0;
            for (size_t i = 0; i < v.size(); i++) d += v[i] * b[i];
            for (size_t i = 0; i < v.size(); i++) v[i] -= d * b[i];
        }
        return std::vector<float>(v.begin(), v.end());
    }

    qint32 lines = 0;
    std::vector<double> averageLine;   // mean of the picture lines: sync edge and back porch

private:
    double overlapAt(double lag) const
    {
        const qint32 i = static_cast<qint32>(lag);
        if (i + 1 >= static_cast<qint32>(overlap.size())) return 0.0;
        const double f = lag - i;
        return overlap[i] * (1.0 - f) + overlap[i + 1] * f;
    }
    std::vector<double> overlap;
    qint32 n = 0;
    std::vector<double> power;
    std::vector<qint32> bins;
    std::vector<double> logPower;
    std::vector<std::vector<double>> basis;
};

// Blanking level from the back porch of the picture lines
double backPorchReference(RawTbcReader &reader, const Geometry &g, qint32 f0, qint32 f1)
{
    f0 = std::max(0, f0);
    f1 = std::min(f1 < 0 ? reader.numberOfFields() : f1, reader.numberOfFields());
    const qint32 count = f1 - f0;
    if (count <= 0) return 0.0;
    std::vector<double> v;
    std::vector<float> field;
    const qint32 want = std::min(20, count);
    const qint32 xa = std::max(0, g.activeVideoStart - 24), xb = std::max(xa + 1, g.activeVideoStart - 4);
    for (qint32 k = 0; k < want; k++) {
        if (!reader.readField(f0 + static_cast<qint32>((static_cast<qint64>(k) * count) / want), field)) continue;
        for (qint32 y = g.fieldHeight / 10; y < g.fieldHeight - 4; y += 3) {
            for (qint32 x = xa; x < xb; x += 2) v.push_back(field[static_cast<qint64>(y) * g.fieldWidth + x]);
        }
    }
    return v.empty() ? 0.0 : median(v);
}

EstimateResult estimateFromPicture(RawTbcReader &reader, const Geometry &g, qint32 firstField, qint32 lastField,
                                   const EstimateOptions &options)
{
    EstimateResult result;
    result.wholePicture = true;
    PictureSpectrum spec;
    if (!spec.build(reader, g, firstField, lastField, std::max(60, options.pictureFields))) {
        result.message = QStringLiteral("Not enough picture in this range");
        return result;
    }
    result.reference = backPorchReference(reader, g, firstField, lastField);
    result.linesUsed = spec.lines;

    // The end of the horizontal sync is in every line, VBI or not: after it the signal should
    // stay flat at blanking until the picture starts. A short echo and the shape of the VHS
    // response look alike in the spectrum, so an echo also has to flatten this edge.
    const qint32 w = g.fieldWidth;
    const std::vector<double> &avg = spec.averageLine;
    const float ref = static_cast<float>(result.reference);
    qint32 i = static_cast<qint32>(std::min_element(avg.begin(), avg.begin() + std::min(60, w)) - avg.begin());
    const double mid = (avg[i] + result.reference) / 2.0;
    while (i < g.activeVideoStart && avg[i] < mid) i++;
    const qint32 e0 = i + 4;
    const qint32 e1 = g.activeVideoStart - 2;
    // Start of the sync pulse, for the front porch before it (where a pre-echo of it lands)
    qint32 fall = 0;
    while (fall < std::min(60, w) && avg[fall] >= mid) fall++;
    // Copies of the line give the inverse filters history to settle: the forward one runs from the
    // first copy, the backward one (pre-echoes) from the last, and the third copy is measured
    constexpr qint32 kEdgeLines = 4;
    // The edge only judges short echoes; a long one would need far more history to settle
    constexpr double kEdgeTauMax = 200.0;
    std::vector<float> stream(kEdgeLines * w);
    for (qint32 k = 0; k < kEdgeLines * w; k++) stream[k] = static_cast<float>(avg[k % w]);
    auto edgeError = [&](const std::vector<Echo> &echoes) {
        std::vector<float> st = stream;
        std::vector<Kernel> ks;
        for (const Echo &e : echoes) {
            if (std::abs(e.tau) <= kEdgeTauMax) ks.push_back(kernelFromEcho(e));
        }
        applyDeghost(st.data(), static_cast<qint64>(st.size()), ks, ref);
        // Flatness of each porch around its own level: the measured reference itself is off when
        // a pre-echo copies the start of the picture onto the back porch
        auto spread = [&](qint32 a, qint32 b) {
            if (b - a < 2) return 0.0;
            double m = 0.0;
            for (qint32 n = a; n < b; n++) m += st[n];
            m /= (b - a);
            double e = 0.0;
            for (qint32 n = a; n < b; n++) e += (st[n] - m) * (st[n] - m);
            return e;
        };
        const qint32 mid3 = 2 * w;
        return spread(mid3 + e0, mid3 + e1) + spread(mid3 + g.activeVideoEnd + 3, mid3 + w + fall - 3);
    };
    // A long echo copies the whole sync pulse into the picture, and the averaged line keeps that
    // copy sharp: the height of its edges against the real ones gives the amplitude directly,
    // where the spectrum only sees a weak ripple. Returns 0 when the copy is not inside the picture.
    auto syncCopyAmp = [&](double tau) {
        // Each edge of the sync pulse on its own, wherever its copy lands inside the picture.
        // A pre-echo (negative tau) puts the copy of the next line's sync near the end of this one.
        const double pos = tau < 0.0 ? w + tau : tau;
        const qint32 base = 2 * w;
        const qint32 ti = static_cast<qint32>(std::floor(tau));
        const double f = tau - ti;
        auto at = [&](qint32 n) { return stream[n] * (1.0 - f) + stream[n + 1] * f; };
        double num = 0.0, den = 0.0;
        for (const qint32 edge : {fall, e0 - 4}) {
            constexpr qint32 kHalf = 10;
            if (pos + edge - kHalf < g.activeVideoStart + 4 || pos + edge + kHalf + 1 > g.activeVideoEnd - 4) continue;
            for (qint32 k = edge - kHalf; k < edge + kHalf; k++) {
                const double dt = stream[base + k + 1] - stream[base + k];
                const double da = at(base + ti + k + 1) - at(base + ti + k);
                num += da * dt;
                den += dt * dt;
            }
        }
        return den > 0.0 ? num / den : 0.0;
    };
    const bool haveEdge = e1 - e0 >= 16;
    const double rawRipple = spec.ripple({});
    const double rawEdge = haveEdge ? std::max(1.0, edgeError({})) : 1.0;
    auto score = [&](const std::vector<Echo> &echoes) {
        double v = spec.ripple(echoes) / rawRipple;
        if (haveEdge) v += edgeError(echoes) / rawEdge;
        return v;
    };
    const double raw = score({});
    double cur = raw;
    // Stages after the first measure a residual: look from ~0.85 us, as on the VBI
    const double tauMin = options.before.empty() ? SINC_BEFORE + 2 : 12;
    // An echo leaves a ripple of period fs/tau in the spectrum of a ~760-sample line: about half the line is the most it resolves
    const double tauMax = 360.0;

    // Neural detector: the network proposes echoes, the same score as below checks and refines each
    std::vector<DeghostNet::Candidate> candidates;
    QString neuralNote;
    if (options.neural) {
        // Same features as tools/deghost-net/features.py
        std::vector<float> line(w);
        const qint32 xa = std::max(0, g.activeVideoStart - 24), xb = std::max(xa + 1, g.activeVideoStart - 4);
        std::vector<double> porch(avg.begin() + xa, avg.begin() + xb);
        std::sort(porch.begin(), porch.end());
        const double lref = porch[(porch.size() - 1) / 2];
        const double tip = *std::min_element(avg.begin(), avg.begin() + std::min(60, w));
        for (qint32 k = 0; k < w; k++) line[k] = static_cast<float>((avg[k] - lref) / std::max(lref - tip, 1.0));
        candidates = DeghostNet::propose(line, spec.bandResidual(), 0.2, &neuralNote);
        if (!neuralNote.isEmpty()) neuralNote += QStringLiteral("; used the classical detector");
    }
    const bool useNet = options.neural && neuralNote.isEmpty();
    std::vector<bool> candidateUsed(candidates.size(), false);
    // The network also finds weaker echoes, and several in one pass
    const qint32 maxEchoes = useNet ? std::max(options.maxEchoes, 4) : options.maxEchoes;
    std::vector<Echo> found;
    for (qint32 echo = 0; echo < maxEchoes;) {   // counts echoes taken: a rejected candidate does not use one up
        struct Best {
            double e = std::numeric_limits<double>::max();
            double tau = 0.0, amp = 0.0;
        };
        Best best;
        double probability = 0.0;
        if (useNet) {
            // Each candidate not taken yet: tau +/- 0.5 in 0.05, amp +/- 0.06 in 0.004 around the network's guess
            const qint32 nc = std::min<qint32>(8, static_cast<qint32>(candidates.size()));
            std::vector<Best> perCand(nc * 21);
            parallelFor(nc * 21, [&](qint32 idx) {
                const qint32 c = idx / 21;
                Best b;
                const double tau = candidates[c].tau + (idx % 21 - 10) * 0.05;
                if (candidateUsed[c] || std::abs(tau) < tauMin || (tau < 0.0 && -tau < kPreMin)) { perCand[idx] = b; return; }
                std::vector<Echo> e = found;
                e.push_back({tau, 0.0});
                for (qint32 ai = -15; ai <= 15; ai++) {
                    e.back().amp = std::clamp(candidates[c].amp + ai * 0.004, -kMaxAmp, kMaxAmp);
                    if (e.back().amp == 0.0) continue;
                    const double v = score(e);
                    if (v < b.e) b = {v, tau, e.back().amp};
                }
                perCand[idx] = b;
            });
            qint32 bestCand = -1;
            for (qint32 idx = 0; idx < nc * 21; idx++) {
                if (perCand[idx].e < best.e) { best = perCand[idx]; bestCand = idx / 21; }
            }
            if (bestCand < 0) break;
            candidateUsed[bestCand] = true;
            probability = candidates[bestCand].probability;
        } else {
        // Both signs: a negative delay is a pre-echo. The spectrum cannot tell them apart, the edges
        // of the sync pulse can (and, further out, the copy of the sync pulse in the picture)
        const qint32 half = static_cast<qint32>((tauMax - tauMin) / 0.25) + 1;
        const qint32 nt = 2 * half;
        std::vector<Best> perTau(nt);
        parallelFor(nt, [&](qint32 ti) {
            std::vector<Echo> e = found;
            const double mag = tauMin + (ti % half) * 0.25;
            // A pre-echo closer than ~0.85 us looks just like the VHS response's own pre-shoot
            if (ti >= half && mag < kPreMin) { perTau[ti] = Best(); return; }
            e.push_back({ti < half ? mag : -mag, 0.0});
            Best b;
            for (qint32 ai = -47; ai <= 47; ai++) {
                if (ai == 0) continue;
                e.back().amp = ai * 0.02;
                const double v = score(e);
                if (v < b.e) b = {v, e.back().tau, e.back().amp};
            }
            perTau[ti] = b;
        });
        best = Best();
        for (const Best &b : perTau) {
            if (b.e < best.e) best = b;
        }
        // Fine: tau +/- 0.5 in 0.05, amp +/- 0.03 in 0.002
        std::vector<Best> fine(21);
        parallelFor(21, [&](qint32 ti) {
            Best b = best;
            const double tau = best.tau + (ti - 10) * 0.05;
            if (std::abs(tau) < tauMin) {
                fine[ti] = b;
                return;
            }
            std::vector<Echo> e = found;
            e.push_back({tau, 0.0});
            for (qint32 ai = -15; ai <= 15; ai++) {
                e.back().amp = std::clamp(best.amp + ai * 0.002, -kMaxAmp, kMaxAmp);
                const double v = score(e);
                if (v < b.e) b = {v, tau, e.back().amp};
            }
            fine[ti] = b;
        });
        for (const Best &b : fine) {
            if (b.e < best.e) best = b;
        }
        }
        double sumAbs = std::abs(best.amp);
        for (const Echo &e : found) sumAbs += std::abs(e.amp);
        // Needs to take away a clear part of the ripple, and keep the inverse stable. An echo the
        // network is sure of needs less proof, which is how it gets the subtle ones.
        const double minGain = !useNet ? 1.15 : probability >= 0.5 ? 1.02 : 1.10;
        const double minAmp = useNet ? 0.012 : 0.03;
        if (cur / best.e < minGain || std::abs(best.amp) < minAmp || sumAbs > kMaxAmp + 1e-9) {
            if (useNet) continue;   // the next candidate may still be real
            break;
        }
        // A short echo must also clean the sync edge, not only the spectrum
        if (haveEdge && std::abs(best.tau) < e1 - e0) {
            std::vector<Echo> with = found;
            with.push_back({best.tau, best.amp});
            if (edgeError(with) > (useNet ? 0.98 : 0.9) * edgeError(found)) {
                if (useNet) continue;
                break;
            }
        }
        // Past where the edges judge it, the side the copy of the sync pulse is on gives the sign of
        // the delay (echo or pre-echo), and its height the amplitude. The network already chose the side.
        if (!useNet && std::abs(best.tau) > e1 - e0) {
            const double sp = syncCopyAmp(std::abs(best.tau)), sn = syncCopyAmp(-std::abs(best.tau));
            if (std::abs(sn) > std::abs(sp)) best.tau = -std::abs(best.tau);
            else if (std::abs(sp) > std::abs(sn)) best.tau = std::abs(best.tau);
        }
        const double fromSync = syncCopyAmp(best.tau);
        if (std::abs(best.tau) > 150.0 && (fromSync > 0) == (best.amp > 0)
            && std::abs(fromSync) > std::abs(best.amp) && sumAbs - std::abs(best.amp) + std::abs(fromSync) < kMaxAmp) {
            best.amp = fromSync;
        }
        found.push_back({best.tau, best.amp});
        cur = score(found);
        echo++;
    }

    // Joint refinement: each echo again with the others in place (they were found one at a time).
    // Long ones keep the amplitude from the sync copy, which the spectrum underestimates.
    for (qint32 sweep = 0; sweep < 2 && found.size() > 1; sweep++) {
        for (size_t k = 0; k < found.size(); k++) {
            Echo bestEcho = found[k];
            double bestScore = cur;
            const bool keepAmp = std::abs(found[k].tau) > 150.0;
            for (qint32 ti = -10; ti <= 10; ti++) {
                std::vector<Echo> e = found;
                e[k].tau = found[k].tau + ti * 0.05;
                if (std::abs(e[k].tau) < tauMin) continue;
                for (qint32 ai = keepAmp ? 0 : -15; ai <= (keepAmp ? 0 : 15); ai++) {
                    e[k].amp = std::clamp(found[k].amp + ai * 0.002, -kMaxAmp, kMaxAmp);
                    const double v = score(e);
                    if (v < bestScore) { bestScore = v; bestEcho = e[k]; }
                }
            }
            found[k] = bestEcho;
            cur = bestScore;
        }
    }

    for (const Echo &e : found) {
        result.kernels.push_back(kernelFromEcho(e));
        result.echoes.push_back(e);
    }
    // The reference these kernels work against: the level the back porch settles at once they are
    // removed. The corrected porch level is affine in the reference used, so two runs solve it.
    if (!found.empty()) {
        auto porchAfter = [&](double r) {
            std::vector<float> st = stream;
            applyDeghost(st.data(), static_cast<qint64>(st.size()), result.kernels, static_cast<float>(r));
            double m = 0.0;
            for (qint32 n = 2 * w + e0; n < 2 * w + e1; n++) m += st[n];
            return m / std::max(1, e1 - e0);
        };
        const double r1 = result.reference, r2 = result.reference + 1000.0;
        const double m1 = porchAfter(r1), m2 = porchAfter(r2);
        const double slope = (m2 - m1) / (r2 - r1);
        if (std::abs(1.0 - slope) > 1e-3) {
            const double r = (m1 - slope * r1) / (1.0 - slope);
            if (std::isfinite(r) && r > 0.0 && r < 65535.0) result.reference = r;
        }
    }
    result.residualPercent = raw > 0.0 ? 100.0 * cur / raw : 100.0;
    result.ok = true;
    result.message = found.empty() ? QStringLiteral("No significant ghost found") : QStringLiteral("OK");
    if (!neuralNote.isEmpty()) result.message += QStringLiteral(" (") + neuralNote + QStringLiteral(")");
    return result;
}

} // namespace

// ---------------------------------------------------------------------------

double Kernel::gain() const
{
    double s = 0.0;
    for (float t : taps) s += t;
    return s;
}

double Kernel::delay() const
{
    double w = 0.0, m = 0.0;
    for (size_t j = 0; j < taps.size(); j++) {
        w += std::abs(taps[j]);
        m += (start + static_cast<double>(j)) * std::abs(taps[j]);
    }
    return w > 0.0 ? m / w : 0.0;
}

Kernel kernelFromEcho(const Echo &echo)
{
    // Negative delay: a pre-echo, the copy of what comes |tau| samples later. Built as the
    // mirror image of the echo at +|tau| (taps on samples after n); applyDeghost runs it backwards.
    if (echo.tau < 0.0) {
        if (-echo.tau < SINC_BEFORE + 2) return Kernel();   // too close to the picture itself
        Kernel k = kernelFromEcho({-echo.tau, echo.amp});
        std::reverse(k.taps.begin(), k.taps.end());
        k.start = -k.start - static_cast<qint32>(k.taps.size()) + 1;
        return k;
    }
    const double tau = std::max<double>(echo.tau, SINC_BEFORE + 2);
    const qint32 whole = static_cast<qint32>(std::floor(tau));
    const auto h = sincTaps(tau - whole);
    Kernel k;
    // taps[j] multiplies y[n - start - j] with start = whole - SINC_BEFORE, k = j - SINC_BEFORE
    // y[n - whole - k] sits (k - fr) away from n - tau, matching sincTaps
    k.start = whole - SINC_BEFORE;
    k.taps.resize(SINC_TAPS);
    for (qint32 j = 0; j < SINC_TAPS; j++) k.taps[j] = static_cast<float>(h[j] * echo.amp);
    return k;
}

void processField(QVector<quint16> &field, qint32 fieldWidth, const Settings &settings)
{
    if (!settings.deghostActive() || field.isEmpty() || fieldWidth <= 0) return;

    std::vector<float> buf(field.size());
    for (qsizetype i = 0; i < field.size(); i++) buf[i] = field[i];

    applyDeghost(buf.data(), static_cast<qint64>(buf.size()), settings.kernels,
                 static_cast<float>(settings.reference));
    for (qsizetype i = 0; i < field.size(); i++) {
        field[i] = static_cast<quint16>(std::clamp(std::lround(buf[i]), 0L, 65535L));
    }
}

bool isIdentity(const Chain &chain)
{
    for (const Settings &s : chain) {
        if (!s.isIdentity()) return false;
    }
    return true;
}

QString chainToString(const Chain &chain)
{
    QStringList stages;
    for (const Settings &s : chain) {
        if (!s.deghostActive()) continue;
        QStringList parts{QString::number(s.reference, 'g', 9)};
        for (const Kernel &k : s.kernels) {
            QStringList taps;
            for (float t : k.taps) taps << QString::number(t, 'g', 9);
            parts << QString::number(k.start) + QLatin1Char(':') + taps.join(QLatin1Char(','));
        }
        stages << parts.join(QLatin1Char(';'));
    }
    return stages.join(QLatin1Char('|'));
}

Chain chainFromString(const QString &text)
{
    Chain chain;
    for (const QString &stage : text.split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
        const QStringList parts = stage.split(QLatin1Char(';'));
        bool ok = false;
        Settings s;
        s.reference = parts.value(0).toDouble(&ok);
        if (!ok || s.reference <= 0.0) return {};
        for (qint32 i = 1; i < parts.size(); i++) {
            const qsizetype colon = parts[i].indexOf(QLatin1Char(':'));
            if (colon < 1) return {};
            Kernel k;
            k.start = parts[i].left(colon).toInt(&ok);
            if (!ok) return {};
            for (const QString &t : parts[i].mid(colon + 1).split(QLatin1Char(','))) {
                k.taps.push_back(t.toFloat(&ok));
                if (!ok) return {};
            }
            s.kernels.push_back(std::move(k));
        }
        s.deghostEnabled = !s.kernels.empty();
        if (s.deghostEnabled) chain.push_back(std::move(s));
    }
    return chain;
}

void processField(QVector<quint16> &field, qint32 fieldWidth, const Chain &chain)
{
    for (const Settings &s : chain) processField(field, fieldWidth, s);
}

// ---------------------------------------------------------------------------

struct RawTbcReader::Impl {
    QFile file;
    uchar *map = nullptr;
    qint64 fieldBytes = 0;
    qint32 fields = 0;
    qint32 width = 0;
    Chain preprocess;
};

void RawTbcReader::setPreprocess(const Chain &chain)
{
    d->preprocess = isIdentity(chain) ? Chain() : chain;
}

RawTbcReader::RawTbcReader(const QString &fileName, qint32 fieldWidth, qint32 fieldHeight)
    : d(new Impl)
{
    d->file.setFileName(fileName);
    d->fieldBytes = static_cast<qint64>(fieldWidth) * fieldHeight * 2;
    d->width = fieldWidth;
    if (d->fieldBytes <= 0 || !d->file.open(QIODevice::ReadOnly)) return;
    const qint64 size = d->file.size();
    d->fields = static_cast<qint32>(size / d->fieldBytes);
    if (d->fields > 0) d->map = d->file.map(0, static_cast<qint64>(d->fields) * d->fieldBytes);
}

RawTbcReader::~RawTbcReader()
{
    if (d->map) d->file.unmap(d->map);
    delete d;
}

bool RawTbcReader::isOpen() const { return d->map != nullptr; }
qint32 RawTbcReader::numberOfFields() const { return d->map ? d->fields : 0; }

bool RawTbcReader::readField(qint32 index, std::vector<float> &out)
{
    if (!d->map || index < 0 || index >= d->fields) return false;
    const qint64 n = d->fieldBytes / 2;
    const uchar *p = d->map + static_cast<qint64>(index) * d->fieldBytes;
    if (!d->preprocess.empty()) {
        QVector<quint16> raw;
        readFieldRaw(index, raw);
        out.assign(raw.begin(), raw.end());
        return true;
    }
    out.resize(n);
    for (qint64 i = 0; i < n; i++) out[i] = static_cast<float>(p[2 * i] | (p[2 * i + 1] << 8));
    return true;
}

bool RawTbcReader::readFieldRaw(qint32 index, QVector<quint16> &out)
{
    if (!d->map || index < 0 || index >= d->fields) return false;
    const qint64 n = d->fieldBytes / 2;
    const uchar *p = d->map + static_cast<qint64>(index) * d->fieldBytes;
    out.resize(n);
    for (qint64 i = 0; i < n; i++) out[i] = static_cast<quint16>(p[2 * i] | (p[2 * i + 1] << 8));
    if (!d->preprocess.empty()) processField(out, d->width, d->preprocess);
    return true;
}

// ---------------------------------------------------------------------------

double measureReference(const QString &tbcFileName, const Geometry &geometry, qint32 firstField, qint32 lastField)
{
    RawTbcReader reader(tbcFileName, geometry.fieldWidth, geometry.fieldHeight);
    if (!reader.isOpen()) return 0.0;
    Template t;
    if (!buildTemplate(reader, geometry, firstField, lastField, 60, t)) return 0.0;
    return templateReference(t, geometry);
}

EstimateResult estimate(const QString &tbcFileName, const Geometry &g, qint32 firstField, qint32 lastField,
                        const EstimateOptions &options)
{
    EstimateResult result;
    RawTbcReader reader(tbcFileName, g.fieldWidth, g.fieldHeight);
    reader.setPreprocess(options.before);
    if (!reader.isOpen()) {
        result.message = QStringLiteral("Could not open %1").arg(QFileInfo(tbcFileName).fileName());
        return result;
    }
    // No blank VBI lines, or lines the decoder blanked (no noise at all, so no signal to measure):
    // measure on the whole picture instead
    Template t;
    // The neural detector works on the whole picture (its features come from there)
    if (options.wholePictureOnly || options.neural
        || !buildTemplate(reader, g, firstField, lastField, options.sampleFields, t)
        || t.noise < 15.0) {
        return estimateFromPicture(reader, g, firstField, lastField, options);
    }
    const qint32 w = g.fieldWidth;
    const double reference = templateReference(t, g);
    const float ref = static_cast<float>(reference);
    result.reference = reference;
    result.linesUsed = t.lines;

    // End of the sync pulse: first rise above halfway between sync tip and blanking
    const qint32 head = std::min(60, w);
    qint32 i = static_cast<qint32>(std::min_element(t.line.begin(), t.line.begin() + head) - t.line.begin());
    const double tip = t.line[i];
    const double mid = (tip + reference) / 2.0;
    while (i < g.activeVideoStart && t.line[i] < mid) i++;
    const qint32 e0 = i + 12;
    const qint32 e1 = g.activeVideoEnd;

    // Three copies of the template: the forward IIR gets a past, the backward one (pre-echoes) a
    // future, and the middle copy is measured
    std::vector<float> stream(3 * w);
    for (qint32 k = 0; k < w; k++) stream[k] = stream[w + k] = stream[2 * w + k] = static_cast<float>(t.line[k]);

    auto run = [&](const std::vector<Kernel> &ks) {
        std::vector<float> s = stream;
        applyDeghost(s.data(), static_cast<qint64>(s.size()), ks, ref);
        return s;
    };
    auto err = [&](const std::vector<Kernel> &ks) {
        const std::vector<float> s = run(ks);
        double e = 0.0;
        for (qint32 n = w + e0; n < w + e1; n++) e += (s[n] - reference) * (s[n] - reference);
        return e;
    };

    const double raw = err({});
    double cur = raw;
    std::vector<Kernel> ks;
    // A later stage measures a small residual, where the shape of the signal's own edges would
    // pass for a short, strong echo: stages after the first only look from ~0.85 us (12 samples)
    const qint32 tauMin = options.before.empty() ? SINC_BEFORE + 2 : 12;
    const qint32 tauMax = std::max(tauMin + 1, (e1 - e0) - 40);

    for (qint32 echo = 0; echo < options.maxEchoes; echo++) {
        // Coarse grid: integer delays, amplitude in 0.01 steps up to kMaxAmp
        struct Best {
            double e = std::numeric_limits<double>::max();
            double tau = 0.0, amp = 0.0;
        };
        // Both signs: negative delays are pre-echoes. Amplitude in 0.02 steps here; the fine pass
        // below covers the step
        const qint32 span = tauMax - tauMin;
        std::vector<Best> perTau(2 * span);
        parallelFor(2 * span, [&](qint32 idx) {
            const double tau = idx < span ? tauMin + idx : -(tauMin + (idx - span));
            Best b;
            if (tau < 0.0 && -tau < kPreMin) { perTau[idx] = b; return; }   // VHS pre-shoot, not a pre-echo
            std::vector<Kernel> e = ks;
            e.push_back(Kernel());
            for (qint32 ai = -47; ai <= 47; ai++) {
                const double amp = ai * 0.02;
                e.back() = kernelFromEcho({tau, amp});
                const double v = err(e);
                if (v < b.e) b = {v, tau, amp};
            }
            perTau[idx] = b;
        });
        Best coarse;
        for (const Best &b : perTau) {
            if (b.e < coarse.e) coarse = b;
        }

        // Fine: tau ± 1.5 in 0.05, amp ± 0.02 in 0.001
        std::vector<Best> fine(61);
        parallelFor(61, [&](qint32 ti) {
            const double tau = coarse.tau + (ti - 30) * 0.05;
            Best b = coarse;
            if (std::abs(tau) < tauMin) {
                fine[ti] = b;
                return;
            }
            std::vector<Kernel> e = ks;
            e.push_back(Kernel());
            for (qint32 ai = -20; ai <= 20; ai++) {
                const double amp = std::clamp(coarse.amp + ai * 0.001, -kMaxAmp, kMaxAmp);
                e.back() = kernelFromEcho({tau, amp});
                const double v = err(e);
                if (v < b.e) b = {v, tau, amp};
            }
            fine[ti] = b;
        });
        Best best = coarse;
        for (const Best &b : fine) {
            if (b.e < best.e) best = b;
        }

        if (cur / best.e < 1.25 || std::abs(best.amp) < 0.02) break;
        ks.push_back(kernelFromEcho({best.tau, best.amp}));
        result.echoes.push_back({best.tau, best.amp});
        cur = best.e;
    }

    // FIR refinement by least squares (all echoes jointly); its taps only look back, so not with pre-echoes
    bool anyPre = false;
    for (const Echo &e : result.echoes) anyPre = anyPre || e.tau < 0.0;
    if (options.firHalfWidth > 0 && !ks.empty() && !anyPre) {
        const qint32 m = options.firHalfWidth;
        const qint32 l = 2 * m + 1;
        std::vector<qint32> starts;
        for (const Kernel &k : ks) starts.push_back(std::max(1, static_cast<qint32>(std::lround(k.delay())) - m));
        const qint32 nu = static_cast<qint32>(starts.size()) * l;
        std::vector<Kernel> fir = ks;
        for (qint32 iter = 0; iter < 4; iter++) {
            const std::vector<float> y = run(fir);
            std::vector<std::vector<double>> ata(nu, std::vector<double>(nu, 0.0));
            std::vector<double> atb(nu, 0.0), row(nu);
            for (qint32 n = w + e0; n < w + e1; n++) {
                for (size_t ei = 0; ei < starts.size(); ei++) {
                    for (qint32 j = 0; j < l; j++) row[ei * l + j] = y[n - starts[ei] - j] - reference;
                }
                const double dv = stream[n] - reference;
                for (qint32 a = 0; a < nu; a++) {
                    atb[a] += row[a] * dv;
                    for (qint32 b = a; b < nu; b++) ata[a][b] += row[a] * row[b];
                }
            }
            double tr = 0.0;
            for (qint32 a = 0; a < nu; a++) tr += ata[a][a];
            tr /= nu;
            for (qint32 a = 0; a < nu; a++) {
                for (qint32 b = 0; b < a; b++) ata[a][b] = ata[b][a];
                ata[a][a] += 1e-3 * tr;
            }
            std::vector<double> gsol;
            if (!solve(ata, atb, gsol)) break;
            std::vector<Kernel> cand;
            for (size_t ei = 0; ei < starts.size(); ei++) {
                Kernel k;
                k.start = starts[ei];
                for (qint32 j = 0; j < l; j++) k.taps.push_back(static_cast<float>(gsol[ei * l + j]));
                cand.push_back(k);
            }
            const double v = err(cand);
            if (absTapSum(cand) >= 0.95 || v >= cur) break;
            cur = v;
            fir = cand;
        }
        ks = fir;
    }

    // Echoes that are only in the picture (not in the VBI)
    if (options.pictureFields > 0) {
        PictureData pic;
        pic.w = w;
        pic.h = g.fieldHeight;
        pic.x0 = g.activeVideoStart + 4;
        pic.x1 = g.activeVideoEnd - 4;
        pic.y0 = std::max(10, g.fieldHeight / 10);
        pic.y1 = g.fieldHeight - 4;
        const qint32 last = (lastField < 0 ? reader.numberOfFields() : std::min(lastField, reader.numberOfFields())) - 1;
        const qint32 first = std::max(0, firstField);
        const qint32 count = std::max(0, last - first + 1);
        const qint32 want = std::min(options.pictureFields, count);
        for (qint32 k = 0; k < want; k++) {
            std::vector<float> f;
            const qint32 index = first + static_cast<qint32>((static_cast<qint64>(k) * count) / want);
            if (reader.readField(index, f)) pic.fields.push_back(std::move(f));
        }
        // Short delays are the picture's own sharpness and the VHS response (and the
        // VBI measures short echoes well), so the picture search starts at ~3.4 µs
        const qint32 pictureTauMin = std::max(tauMin, 48);
        const std::vector<Echo> extra = findPictureEchoes(pic, ks, result.echoes, ref, pictureTauMin);
        for (const Echo &e : extra) {
            ks.push_back(kernelFromEcho(e));
            result.echoes.push_back(e);
            result.pictureEchoes++;
        }
        if (absTapSum(ks) >= 0.95) {
            for (qint32 k = 0; k < result.pictureEchoes; k++) {
                ks.pop_back();
                result.echoes.pop_back();
            }
            result.pictureEchoes = 0;
        }
    }

    result.kernels = ks;
    result.residualPercent = raw > 0.0 ? 100.0 * cur / raw : 100.0;
    result.ok = true;
    result.message = ks.empty() ? QStringLiteral("No significant ghost found") : QStringLiteral("OK");
    return result;
}

std::vector<EstimateResult> autoDeghost(const QString &tbcFileName, const Geometry &g,
                                        qint32 firstField, qint32 lastField, const EstimateOptions &options,
                                        qint32 maxStages)
{
    std::vector<EstimateResult> stages;
    EstimateOptions o = options;
    for (qint32 s = 0; s < maxStages; s++) {
        const EstimateResult r = estimate(tbcFileName, g, firstField, lastField, o);
        if (!r.ok || r.kernels.empty()) break;
        stages.push_back(r);
        Settings st;
        st.deghostEnabled = true;
        st.kernels = r.kernels;
        st.reference = r.reference;
        o.before.push_back(st);
    }
    return stages;
}

bool writeCorrectedTbc(const QString &inputTbc, const QString &outputTbc, const Geometry &g,
                       const Chain &settings,
                       const std::function<bool(qint32, qint32)> &progress, QString *errorMessage,
                       qint32 firstField, qint32 lastField)
{
    auto fail = [&](const QString &msg) {
        if (errorMessage) *errorMessage = msg;
        return false;
    };
    if (QFileInfo(inputTbc).canonicalFilePath() == QFileInfo(outputTbc).absoluteFilePath()) {
        return fail(QStringLiteral("The output file must be different from the input file"));
    }
    RawTbcReader reader(inputTbc, g.fieldWidth, g.fieldHeight);
    if (!reader.isOpen()) return fail(QStringLiteral("Could not open %1").arg(inputTbc));
    QFile out(outputTbc);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return fail(QStringLiteral("Could not create %1").arg(outputTbc));
    }

    const qint32 available = reader.numberOfFields();
    const qint32 rangeStart = std::clamp(firstField, 0, available);
    const qint32 rangeEnd = lastField < 0 ? available : std::clamp(lastField, rangeStart, available);
    const qint32 total = rangeEnd - rangeStart;
    const qint32 chunk = 64;
    for (qint32 c0 = rangeStart; c0 < rangeEnd; c0 += chunk) {
        const qint32 c1 = std::min(rangeEnd, c0 + chunk);
        std::vector<QByteArray> bytes(c1 - c0);
        parallelFor(c1 - c0, [&](qint32 idx) {
            QVector<quint16> field;
            reader.readFieldRaw(c0 + idx, field);
            processField(field, g.fieldWidth, settings);
            QByteArray &b = bytes[idx];
            b.resize(field.size() * 2);
            for (qsizetype i = 0; i < field.size(); i++) {
                b[2 * i] = static_cast<char>(field[i] & 0xff);
                b[2 * i + 1] = static_cast<char>(field[i] >> 8);
            }
        });
        for (const QByteArray &b : bytes) {
            if (out.write(b) != b.size()) {
                out.close();
                out.remove();
                return fail(QStringLiteral("Write error on %1").arg(outputTbc));
            }
        }
        if (progress && !progress(c1 - rangeStart, total)) {
            out.close();
            out.remove();
            return fail(QStringLiteral("Cancelled"));
        }
    }
    out.close();
    return true;
}

} // namespace Deghost

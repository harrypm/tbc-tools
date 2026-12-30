/************************************************************************

    deghost.h

    tbc-analyse - TBC output analysis GUI
    Multipath ghost cancellation

    Ghost model (per field, lines treated as one continuous stream):
        x[n] = s[n] + sum_j g[j] * (s[n - start - j] - ref)
    Inverse (IIR):
        s[n] = x[n] - sum_j g[j] * (s[n - start - j] - ref)

    This file is part of tbc-tools.
    SPDX-License-Identifier: GPL-3.0-or-later

************************************************************************/

#ifndef DEGHOST_H
#define DEGHOST_H

#include <QString>
#include <QVector>
#include <atomic>
#include <functional>
#include <vector>

namespace Deghost {

// One echo as a short FIR kernel around its delay
struct Kernel {
    qint32 start = 0;           // y[n - start - j] multiplies taps[j]
    std::vector<float> taps;

    double gain() const;        // sum of taps (≈ echo amplitude)
    double delay() const;       // centre of mass of |taps| (≈ echo delay in samples)
};

// Simple echo description: fractional delay (samples) and amplitude
struct Echo {
    double tau = 0.0;
    double amp = 0.0;
};

Kernel kernelFromEcho(const Echo &echo);

struct Settings {
    // Deghost
    bool deghostEnabled = false;
    std::vector<Kernel> kernels;
    double reference = 0.0;     // 16-bit level the ghost is referenced to (blanking)

    bool deghostActive() const { return deghostEnabled && !kernels.empty(); }
    bool isIdentity() const { return !deghostActive(); }
};

// Several deghost stages applied one after the other (each on the result of the previous one)
using Chain = std::vector<Settings>;
bool isIdentity(const Chain &chain);

// The chain as text for the metadata ("deghost"), and back; an empty or unreadable text gives no stages.
// Format: stages split by '|', each "reference;start:tap,tap,...;start:tap,..."
QString chainToString(const Chain &chain);
Chain chainFromString(const QString &text);

// In-place processing of one field of samples
void processField(QVector<quint16> &field, qint32 fieldWidth, const Settings &settings);
void processField(QVector<quint16> &field, qint32 fieldWidth, const Chain &chain);

// Geometry needed for estimation
struct Geometry {
    qint32 fieldWidth = 0;
    qint32 fieldHeight = 0;
    qint32 activeVideoStart = 0;
    qint32 activeVideoEnd = 0;
};

struct EstimateOptions {
    qint32 maxEchoes = 2;
    qint32 firHalfWidth = 6;    // 0 = plain delay + gain
    qint32 sampleFields = 300;
    qint32 pictureFields = 120;  // fields searched for echoes that are only in the picture (0 = off)
    Chain before;                // stages already applied: measure what is left after them
    bool wholePictureOnly = false;  // skip the VBI and measure on the whole picture
    bool neural = false;            // neural detector proposes the echoes (whole picture only)
};

struct EstimateResult {
    bool ok = false;
    QString message;
    std::vector<Echo> echoes;       // from the grid search
    std::vector<Kernel> kernels;    // refined (FIR) kernels
    double reference = 0.0;
    double residualPercent = 100.0;
    qint32 linesUsed = 0;
    qint32 pictureEchoes = 0;       // how many of the echoes were found in the picture, not the VBI
    bool wholePicture = false;      // no usable VBI: measured on the whole picture instead
};

// Reads raw fields (0-based index) of a .tbc file. Thread-safe: opens its own handle.
class RawTbcReader {
public:
    RawTbcReader(const QString &fileName, qint32 fieldWidth, qint32 fieldHeight);
    ~RawTbcReader();
    bool isOpen() const;
    qint32 numberOfFields() const;
    bool readField(qint32 index, std::vector<float> &out);
    bool readFieldRaw(qint32 index, QVector<quint16> &out);
    // Fields are returned with these stages applied
    void setPreprocess(const Chain &chain);

private:
    struct Impl;
    Impl *d;
};

// Measures the ghost from the blank VBI lines of fields [firstField, lastField)
EstimateResult estimate(const QString &tbcFileName, const Geometry &geometry,
                        qint32 firstField, qint32 lastField, const EstimateOptions &options);

// Auto deghost: measures, adds a stage with what it found, measures what is left after it, and
// so on until nothing significant is left or maxStages is reached. One result per stage found.
std::vector<EstimateResult> autoDeghost(const QString &tbcFileName, const Geometry &geometry,
                                        qint32 firstField, qint32 lastField, const EstimateOptions &options,
                                        qint32 maxStages = 5);

// Measures only the reference (blanking) level, fast
double measureReference(const QString &tbcFileName, const Geometry &geometry,
                        qint32 firstField, qint32 lastField);

// Writes a corrected copy of a luma (or composite) .tbc file.
// progress(done, total) is called periodically; return false from it to cancel.
// Only fields [firstField, lastField) are written (0-based; lastField < 0 = to the end), which
// also makes this a cutter. With identity settings it is a plain copy of that range.
bool writeCorrectedTbc(const QString &inputTbc, const QString &outputTbc, const Geometry &geometry,
                       const Chain &chain,
                       const std::function<bool(qint32, qint32)> &progress, QString *errorMessage,
                       qint32 firstField = 0, qint32 lastField = -1);

} // namespace Deghost

#endif // DEGHOST_H

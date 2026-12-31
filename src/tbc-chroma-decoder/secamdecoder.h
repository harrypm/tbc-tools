/************************************************************************

    secamdecoder.h

    tbc-chroma-decoder - Colourisation filter for the tbc format.

    Copyright (C) 2026 Harry Munday

    This file is part of tbc-tools.

    tbc-chroma-decoder is free software: you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation, either version 3 of the
    License, or (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.

************************************************************************/

#ifndef SECAMDECODER_H
#define SECAMDECODER_H

#include <QObject>
#include <QAtomicInt>
#include <QThread>
#include <QDebug>
#include <QMutex>

#include <complex>
#include <vector>

#include <fftw3.h>

#include "componentframe.h"
#include "tbcmetadata.h"
#include "sourcevideo.h"

#include "decoder.h"
#include "secambleed.h"
#include "sourcefield.h"

class DecoderPool;

// Decoder for SECAM sources whose chroma TBC carries a restored studio SECAM
// FM chroma block, as produced by vhs-decode's --system SECAM (method 1, the
// standard divide-by-4 recording used in France) and --system MESECAM paths.
// Both restore the block to the same studio rest carriers, foB = 4.25 MHz and
// foR = 4.40625 MHz.
//
// The demodulation pipeline is the one vapoursynth-analog's SECAM decoder
// uses (libchromadec v0.1.0, chd::decoders::secam::SecamDecoder): a
// block-FFT analytic signal per row with the receiver's HF "bell" (cloche)
// network (the closed-form inverse of the encoder's anti-bell
// pre-correction) applied in the frequency domain, a designed
// differentiating-FIR discriminator on the baseband-mixed analytic signal
// (the exact phase derivative Im(conj(a) * a') / |a|^2), per-field carrier
// calibration and D'R/D'B line identification from the back-porch reference
// carriers (measured on a bell-free band response so the bell's noise
// shaping cannot bias the carrier estimates), mask recentring when the
// measured FM block sits away from the nominal carriers (VHS colour-under
// converters translate the whole block, anti-bell included -- MESECAM's
// ~+90 kHz offset), the exact inverse of the LF pre-correction, and
// colour-difference scaling to the ComponentFrame's composite-domain U/V.
// FM click ("SECAM fire") concealment and the deviation rail run on the raw
// per-sample deviation in D'B/D'R units before de-emphasis.
//
// Integration contract kept from the previous tbc-tools decoder (see the
// 2026-09-13 dev note + the pre-port restore point in development-logs):
// SecamConfiguration's fields and all GUI/CLI wiring, ComponentFrame U/V
// pre-scaled by OutputWriter's fixed matrix constants, the one-line hold
// fill to a full U/V raster, the post-demodulation hue rotation, the colour
// killer, V-interval neutralization below nominalFirstActiveFieldLine, and
// the SECAMCFG/SECAMPROBE/SECAMDIAG stderr diagnostics.
class SecamDecoder : public Decoder {
public:

    struct SecamConfiguration {
        double chromaGain = 1.0;
        double chromaPhase = 0.0;  // hue rotation of (D'B, D'R) in degrees
        // FM click ("SECAM fire") concealment level. 0 bypasses the stage;
        // 1.0 is the default. Higher = more aggressive detection.
        double clickNrLevel = 1.0;
        // Colour step restoration on a composite input with a clean carrier
        // (see restoreColourSteps): 0 disables, 1 is the full correction.
        double stepRestore = 1.0;
        // Delay of the colour against the luma on a direct composite capture
        // with a clean carrier, in nanoseconds (see decodeField, phase D).
        double compositeColourDelay = 140.0;
        // Set when the delay was asked for by name: it then applies in full
        // to any input, tape and separate luma and chroma TBCs included.
        bool colourDelayExplicit = false;
        // Extra LF shelf de-emphasis on top of the standard one, for tapes
        // whose decoded colour still carries some LF pre-correction (the
        // colour overshoots after every colour edge, then settles over a few
        // microseconds: a halo). Same form as the standard network,
        // H(f) = (1 + jf/(ratio*break)) / (1 + jf/break). 0 disables.
        double lfExtraBreak = 0.0;
        double lfExtraRatio = 3.0;
        // Per-component ratios (D'B / D'R lines); 0 = use lfExtraRatio.
        double lfExtraRatioDb = 0.0;
        double lfExtraRatioDr = 0.0;
        // Chroma repairs where the SECAM / VHS chain is known to leave no
        // valid colour (all 0 = off, the default):
        // - topFix: frame lines at the top of the active picture whose chroma
        //   is copied from the first good line of the same field. The first
        //   SECAM lines of a field have no previous line of the other
        //   component for the one-line hold.
        // - repairFromBottom / repairCount: head-switching lines. Frame lines
        //   [lastActiveFrameLine - repairFromBottom, + repairCount) get their
        //   chroma interpolated per field from the good lines above and below.
        // - rightEdgeFix: over the last N samples of the line, fade the colour
        //   toward the line's own value just before that zone (end-of-line
        //   settling transient of the recorder's colour-under divider).
        qint32 topFix = 0;
        qint32 repairFromBottom = 0;
        qint32 repairCount = 0;
        qint32 rightEdgeFix = 0;
        // Luma-guided chroma reconstruction (guided filter, He, Sun & Tang):
        // needs a luma TBC as guide (DecoderPool::setGuideFile). Window radii
        // in samples / frame lines; eps on the normalised (0..1) luma scale.
        // guideRadiusX = 0 disables the stage.
        qint32 guideRadiusX = 0;
        qint32 guideRadiusY = 3;
        double guideEps = 1e-4;
        // Colour-bleed reconstruction from the tape's measured responses
        // (secambleed.h), after the guided filter; needs the luma guide.
        // Disabled while no response is loaded.
        SecamBleed::Params bleed;
        // Measure the responses instead (one frame in kBleedMeasureStride);
        // written by writeBleedResponses() at the end. Needs the luma guide.
        bool bleedMeasure = false;
        // Collect the colour step profiles that set the extra LF shelf
        // (lfMeasuredRatio), on the chroma after the guided filter.
        bool lfMeasure = false;
        // Measure one frame in measureStride (bleedMeasure / lfMeasure).
        qint32 measureStride = 5;
        // Original first active field line before any full-frame widening.
        // Rows below this are V-interval (bottles/test lines) and must
        // render neutral in full-frame mode even though they carry carrier;
        // -1 means use videoParameters.firstActiveFieldLine as-is.
        qint32 nominalFirstActiveFieldLine = -1;
        TbcMetaData::VideoParameters videoParameters;
    };

    SecamDecoder();
    SecamDecoder(const SecamDecoder::SecamConfiguration &config);
    ~SecamDecoder() override;
    bool updateConfiguration(const TbcMetaData::VideoParameters &videoParameters,
                             const SecamDecoder::SecamConfiguration &configuration);
    bool configure(const TbcMetaData::VideoParameters &videoParameters) override;
    QThread *makeThread(QAtomicInt& abort, DecoderPool& decoderPool) override;

    /// Synchronously decode SECAM chroma fields into component frames
    void decodeFrames(const QVector<SourceField>& inputFields,
                    qint32 startIndex,
                    qint32 endIndex,
                    QVector<ComponentFrame>& componentFrames);

    // With bleedMeasure: writes the measured D'B / D'R responses to
    // <prefix>_db.txt and <prefix>_dr.txt. Returns false (and prints why)
    // on failure.
    bool writeBleedResponses(const QString &prefix);

    // With lfMeasure: the extra LF shelf ratio (at breakHz) measured for the
    // D'B or D'R lines, 0 if too few clean colour edges were found.
    double lfMeasuredRatio(bool red, double breakHz);

    // With bleedMeasure: the measured responses, as the bleed stage takes them.
    // False (and a message) if too few clean colour edges were found.
    bool bleedMeasuredResponses(SecamBleed::Params &params);

    // With lfMeasure: the picture-border repairs the tape needs (topFix,
    // repairFromBottom / repairCount, rightEdgeFix), from the lines that stand
    // out from their same-field neighbours at the top and bottom of the
    // picture and the colour shift along the right edge. 0 where none is needed.
    void bordersMeasured(qint32 &topFix, qint32 &repairFromBottom, qint32 &repairCount, qint32 &rightEdgeFix);

private:
    // Per-call working buffers for one field's demodulation. Everything the
    // libchromadec pipeline mutates per field lives here, because the
    // DecoderPool runs concurrent SecamThreads that all call the shared
    // decoder's decodeFrames -- the decoder object itself stays immutable
    // (plans/taps/masks built once in configure) so no locking is needed.
    //
    // The `Ref` pair is the bell-free band path feeding carrier calibration
    // and line identification; the bell-filtered pair feeds the picture
    // demodulation (libchromadec keeps the bell's noise shaping out of the
    // porch estimates, which would otherwise bias the carrier medians).
    struct FieldWork {
        // FFT scratch (fftw-aligned), sized blockSize
        fftw_complex *fftIn = nullptr;
        fftw_complex *fftFreq = nullptr;
        fftw_complex *fftWork = nullptr;
        fftw_complex *fftOut = nullptr;

        std::vector<std::complex<double>> analytic;    // bell+band, mixed down
        std::vector<std::complex<double>> analyticRef; // band only, mixed down
        std::vector<double> fInst;                     // Hz, bell path
        std::vector<double> fInstRef;                  // Hz, bell-free path
        std::vector<double> demod;      // deviation in D'B/D'R units, pre-concealment
        std::vector<double> deemph;     // after the exact LF de-emphasis
        std::vector<double> lumaFiltered; // luma of a combined input: the composite without the FM block (separateLuma)
        std::vector<double> dr;         // (R'-Y'), filled to every line
        std::vector<double> db;         // (B'-Y'), filled to every line
        std::vector<bool> lineIsRed;

        // Frequency-domain masks (one value per FFT bin), built for the
        // current carrierOffset and rebuilt when calibration recentres
        std::vector<std::complex<double>> maskChroma;  // analytic x band x bell
        std::vector<double> maskBand;                  // analytic x band (bell-free)
        std::vector<double> maskLuma;                  // low-pass below the block (combined luma)
        std::vector<double> maskLumaNarrow;            // narrower low-pass, at colour transitions
        std::vector<double> maskLumaWide;              // low-pass the carrier is subtracted under
        std::vector<std::complex<double>> maskLumaCarrier; // carrier estimate back into the composite
        std::vector<double> maskLumaPairBand;          // the band two matching lines are averaged over

        // Combined-input luma with a clean carrier (separateLuma); the
        // field-sized ones are only sized when that path runs
        std::vector<std::complex<float>> lumaCarrier;  // carrier estimate, mixed down
        std::vector<float> lumaWeight;                 // 0 = carrier subtracted ... 1 = narrow low-pass
        std::vector<float> lumaPairWeight;             // the core of a transition: line-pair cancellation
        std::vector<float> lumaScratchA;
        double lumaTrust = 0.0;                        // how far the carrier is trusted (separateLuma), 0..1
        std::vector<double> stepGradient;              // restoreColourSteps: the deviation's step measure
        std::vector<double> stepDecay;                 // its decay table, per time constant
        std::vector<float> lumaScratchB;
        std::vector<float> lumaScratchC;
        double carrierOffset = 0.0;                    // Hz from nominal block centre
        double mixFrequency = 0.0;                     // baseband mix, follows the offset

        // Per-field carrier calibration + line identification
        std::vector<double> porchFreq;     // median discriminated porch Hz per row
        std::vector<double> porchEnvelope; // mean analytic-ref envelope per row
        std::vector<bool> rowValid;        // porch envelope over the validity gate
        double fob = 0.0;                  // measured (or fallback) Db carrier
        double for_ = 0.0;                 // measured (or fallback) Dr carrier
        bool calibrated = false;
        double lastGoodFob = 0.0;
        double lastGoodFor = 0.0;
        bool haveLastGoodCalibration = false;

        // Input type (detected once per call from sync-tip presence): a
        // combined luma+chroma TBC starts on libchromadec's wide band and
        // falls back to the narrow block-centred band only when the porch
        // fit fails on it (a weak-block capture whose discriminator the
        // luma HF would own); a split chroma TBC always uses the wide band.
        bool combinedInput = false;
        bool useNarrowBand = false;
        bool inputChecked = false;

        // TEMP diagnostic (SECAMDIAG)
        qint32 parityEvenIsRed = 0;
        qint32 parityPicture = 0;
        bool parityDrOnEven = false;
        double parityConfidence = 0.0;
        double noiseMadHz = 0.0;
        qint32 identSource = 0;  // 0 = porch fit, 1 = content-statistics fallback

        void init(qint32 blockSize, qint32 fieldHeight, qint32 fieldWidth);
        ~FieldWork();
        FieldWork() = default;
        FieldWork(const FieldWork &) = delete;
        FieldWork &operator=(const FieldWork &) = delete;
    };

    /// FFT one row into the bell+band and bell-free mixed-down analytic signals
    void filterRowAnalytic(const quint16 *fieldData, qint32 numSamples, qint32 row,
                           FieldWork &work) const;

    /// FFT one row and notch the FM block band out of it (combined-input luma:
    /// the composite with the subcarrier block removed, so no luma dots)
    void filterRowLuma(const quint16 *fieldData, qint32 numSamples, qint32 row,
                       FieldWork &work) const;

    /// Luma of a combined input for the whole field into work.lumaFiltered:
    /// the low-pass of filterRowLuma, or with a clean carrier the composite
    /// with the carrier subtracted, narrowed at colour transitions
    void separateLuma(const quint16 *fieldData, qint32 numSamples, FieldWork &work) const;

    /// Instantaneous frequency (Hz) over one row of an analytic signal via
    /// the differentiating FIR on the mixed-down analytic signal
    void discriminateRow(const std::complex<double> *analyticData, qint32 numSamples,
                         qint32 row, double *fInstRow, FieldWork &work) const;

    /// Apply the exact LF de-emphasis mask to one row of the deviation signal
    void filterRowDeemphasis(FieldWork &work, qint32 numSamples, qint32 row, bool isRed) const;

    /// Raise one de-emphasised row to the level its deviation settles at
    /// after a large colour step (the encoder's limiter left it short)
    void restoreColourSteps(FieldWork &work, qint32 row, double strength) const;

    /// (Re)build maskChroma/maskBand and mixFrequency for work.carrierOffset
    /// and work.useNarrowBand
    void buildChromaMasks(FieldWork &work) const;

    /// Demodulate a field and reconstruct simultaneous D'R/D'B in work.dr/work.db
    void decodeField(const SourceVideo::Data &data, FieldWork &work) const;

    // Immutable after configure() (shared read-only by all decoder threads)
    qint32 blockSize = 0;      // power of two >= fieldWidth + 512
    qint32 fftMargin = 0;      // (blockSize - fieldWidth) / 2 context samples
    double sampleRate = 0.0;
    fftw_plan forwardPlan = nullptr;
    fftw_plan inversePlan = nullptr;
    fftw_complex *planScratchIn = nullptr;   // plan-time arrays only
    fftw_complex *planScratchOut = nullptr;
    std::vector<double> diffTaps;            // maximally-flat central difference
    std::vector<std::complex<double>> maskDeemphasis;   // exact LF inverse, offset-independent (D'B lines)
    std::vector<std::complex<double>> maskDeemphasisDr; // same for D'R lines (differs only with lfExtraRatioDr)
    std::vector<double> maskColourLpf;               // colour-difference bandwidth filter
    qint32 porchStart = 0;                   // back-porch measurement window
    qint32 porchEnd = 0;

    void freeFftwState();

    SecamConfiguration secamConfig;

    // Colour step profiles collected for the bleed measurement
    QMutex bleedMutex;
    std::vector<float> bleedStepsDb;
    std::vector<float> bleedStepsDr;
    std::vector<float> lfStepsDb;
    std::vector<float> lfStepsDr;
    // Per measured frame: line anomaly (one value per active frame line) and
    // the D'B / D'R shift of the last kEdgeColumns samples of the line.
    std::vector<std::vector<float>> borderRows;
    std::vector<std::vector<float>> borderEdgeDb;
    std::vector<std::vector<float>> borderEdgeDr;
};

class SecamThread : public DecoderThread
{
    Q_OBJECT
public:
    explicit SecamThread(QAtomicInt &abort, DecoderPool &decoderPool,
                       const SecamDecoder::SecamConfiguration &secamConfig,
                       QObject *parent = nullptr);

protected:
    void decodeFrames(const QVector<SourceField> &inputFields, qint32 startIndex, qint32 endIndex,
                      QVector<ComponentFrame> &componentFrames) override;

private:
    // Settings
    const SecamDecoder::SecamConfiguration &secamConfig;
};

#endif // SECAMDECODER_H

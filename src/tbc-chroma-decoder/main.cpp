/************************************************************************

    main.cpp

    tbc-chroma-decoder - Colourisation filter for ld-decode
    Copyright (C) 2018-2025 Simon Inns
    Copyright (C) 2019-2022 Adam Sampson
    Copyright (C) 2021 Chad Page
    Copyright (C) 2021 Phillip Blucas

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

#include <QCoreApplication>
#include <QDebug>
#include <QtGlobal>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QDir>
#include <QThread>
#include <QTemporaryDir>
#include <fstream>
#include <memory>

#include "decoderpool.h"
#include "tbcmetadata.h"
#include "tbc/logging.h"

#include "comb.h"
#include "monodecoder.h"
#include "secamdecoder.h"
#include "secampredemoddecoder.h"
#include "ntscdecoder.h"
#include "outputwriter.h"
#include "palcolour.h"
#include "paldecoder.h"
#include "transformpal.h"

// Load the thresholds file for the Transform decoders, if specified. We must
// do this after PalColour has been configured, so we know how many values to
// expect.
//
// Return true on success; on failure, print a message and return false.
static bool loadTransformThresholds(QCommandLineParser &parser, QCommandLineOption &transformThresholdsOption, PalColour::Configuration &palConfig)
{
    if (!parser.isSet(transformThresholdsOption)) {
        // Nothing to load
        return true;
    }

    // Open the file
    QString filename = parser.value(transformThresholdsOption);
    std::ifstream thresholdsFile(filename.toStdString());
    if (thresholdsFile.fail()) {
        qCritical() << "Transform thresholds file could not be opened:" << filename;
        return false;
    }

    // Read threshold values from the file
    palConfig.transformThresholds.clear();
    while (true) {
        double value;
        thresholdsFile >> value;
        if (thresholdsFile.eof()) {
            break;
        }
        if (value < 0.0 || value > 1.0) {
            qCritical() << "Values in Transform thresholds file must be between 0 and 1:" << filename;
            return false;
        }
        if (thresholdsFile.fail()) {
            qCritical() << "Couldn't parse Transform thresholds file:" << filename;
            return false;
        }
        palConfig.transformThresholds.push_back(value);
    }

    // Check we've read the right number
    if (palConfig.transformThresholds.size() != palConfig.getThresholdsSize()) {
        qCritical() << "Transform thresholds file contained" << palConfig.transformThresholds.size()
                    << "values, expecting" << palConfig.getThresholdsSize() << "values:" << filename;
        return false;
    }

    thresholdsFile.close();
    return true;
}

static void appendMetadataCandidate(QStringList &candidates, const QString &candidate)
{
    if (candidate.isEmpty()) {
        return;
    }
    if (!candidates.contains(candidate)) {
        candidates << candidate;
    }
}

static QStringList metadataCandidatesForInput(const QString &inputFilename)
{
    QStringList candidates;
    appendMetadataCandidate(candidates, inputFilename + QStringLiteral(".db"));
    appendMetadataCandidate(candidates, inputFilename + QStringLiteral(".json"));

    const QFileInfo inputInfo(inputFilename);
    const QString basePath = QDir(inputInfo.absolutePath()).filePath(inputInfo.completeBaseName());
    appendMetadataCandidate(candidates, basePath + QStringLiteral(".db"));
    appendMetadataCandidate(candidates, basePath + QStringLiteral(".json"));

    const QString suffix = inputInfo.suffix().toLower();
    if (suffix == QStringLiteral("ytbc")
        || suffix == QStringLiteral("ctbc")
        || suffix == QStringLiteral("tbcy")
        || suffix == QStringLiteral("tbcc")) {
        appendMetadataCandidate(candidates, basePath + QStringLiteral(".tbc.db"));
        appendMetadataCandidate(candidates, basePath + QStringLiteral(".tbc.json"));
    }

    return candidates;
}

static QString resolveDefaultMetadataFilename(const QString &inputFilename)
{
    const QStringList candidates = metadataCandidatesForInput(inputFilename);
    for (const QString &candidate : candidates) {
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return candidates.isEmpty() ? (inputFilename + QStringLiteral(".db")) : candidates.first();
}

int main(int argc, char *argv[])
{
    // Set 'binary mode' for stdin and stdout on Windows
    setBinaryMode();

    // Install the local debug message handler
    setDebug(true);
    qInstallMessageHandler(debugOutputHandler);

    QCoreApplication a(argc, argv);

    // Set application name and version
    QCoreApplication::setApplicationName("tbc-chroma-decoder");
    QCoreApplication::setApplicationVersion(QString("tbc-tools - Branch: %1 / Commit: %2").arg(APP_BRANCH, APP_COMMIT));
    QCoreApplication::setOrganizationDomain("domesday86.com");

    // Set up the command line parser
    QCommandLineParser parser;
    parser.setApplicationDescription(
                "tbc-chroma-decoder - Colourisation filter for ld-decode\n"
                "\n"
                "(c)2018-2020 Simon Inns\n"
                "(c)2019-2021 Adam Sampson\n"
                "(c)2018-2021 Chad Page\n"
                "(c)2021 Phillip Blucas\n"
                "Contains PALcolour: Copyright (c)2018 William Andrew Steer\n"
                "Contains Transform PAL: Copyright (c)2014 Jim Easterbrook\n"
                "GPLv3 Open-Source - github: https://github.com/happycube/ld-decode");
    parser.addHelpOption();
    parser.addVersionOption();

    // -- General options --

    // Add the standard debug options --debug and --quiet
    addStandardDebugOptions(parser);

    // Option to specify a different metadata input file
    QCommandLineOption inputMetadataOption(QStringList() << "input-metadata",
                                       QCoreApplication::translate("main", "Specify the input metadata file (default input.db or input.json)"),
                                       QCoreApplication::translate("main", "filename"));
    parser.addOption(inputMetadataOption);
    QCommandLineOption inputJsonOption(QStringList() << "input-json",
                                       QCoreApplication::translate("main", "Specify the input metadata file (legacy alias for --input-metadata)"),
                                       QCoreApplication::translate("main", "filename"));
    parser.addOption(inputJsonOption);

    // Option to select start frame (sequential) (-s)
    QCommandLineOption startFrameOption(QStringList() << "s" << "start",
                                        QCoreApplication::translate("main", "Specify the start frame number"),
                                        QCoreApplication::translate("main", "number"));
    parser.addOption(startFrameOption);

    // Option to select length (-l)
    QCommandLineOption lengthOption(QStringList() << "l" << "length",
                                        QCoreApplication::translate("main", "Specify the length (number of frames to process)"),
                                        QCoreApplication::translate("main", "number"));
    parser.addOption(lengthOption);

    // Piped input that starts mid-TBC (tbc-dropout-correct --start)
    QCommandLineOption inputStartFrameOption(QStringList() << "input-start-frame",
                                             QCoreApplication::translate("main", "The piped input begins at this frame (default 1)"),
                                             QCoreApplication::translate("main", "frame"));
    parser.addOption(inputStartFrameOption);

    // Option to reverse the field order (-r)
    QCommandLineOption setReverseOption(QStringList() << "r" << "reverse",
                                       QCoreApplication::translate("main", "Reverse the field order to second/first (default first/second)"));
    parser.addOption(setReverseOption);

    // Option to specify chroma gain
    QCommandLineOption chromaGainOption(QStringList() << "chroma-gain",
                                        QCoreApplication::translate("main", "Gain factor applied to chroma components (default 1.0)"),
                                        QCoreApplication::translate("main", "number"));
    parser.addOption(chromaGainOption);

    // Options for Y/C delay (moves the decoded chroma against the luma)
    QCommandLineOption chromaShiftXOption(QStringList() << "chroma-shift-x",
                                          QCoreApplication::translate("main", "Y/C delay: move the chroma right by this many samples (default: metadata, else 0)"),
                                          QCoreApplication::translate("main", "samples"));
    parser.addOption(chromaShiftXOption);
    QCommandLineOption chromaShiftYOption(QStringList() << "chroma-shift-y",
                                          QCoreApplication::translate("main", "Y/C delay: move the chroma down by this many field lines (default: metadata, else 0)"),
                                          QCoreApplication::translate("main", "lines"));
    parser.addOption(chromaShiftYOption);
    QCommandLineOption chromaHueOption(QStringList() << "chroma-hue",
                                       QCoreApplication::translate("main", "Hue: rotate the decoded colours by this many degrees (default: metadata, else 0)"),
                                       QCoreApplication::translate("main", "degrees"));
    parser.addOption(chromaHueOption);
    QCommandLineOption lumaGainOption(QStringList() << "luma-gain",
                                      QCoreApplication::translate("main", "Luma gain around the black level (default: metadata, else 1.0)"),
                                      QCoreApplication::translate("main", "gain"));
    parser.addOption(lumaGainOption);
    QCommandLineOption chromaDeflickerOption(QStringList() << "chroma-deflicker",
                                             QCoreApplication::translate("main", "Chroma deflicker: steady the hue and chroma level of each field (N-Linha and similar tapes; default: metadata)"));
    parser.addOption(chromaDeflickerOption);
    QCommandLineOption noChromaDeflickerOption(QStringList() << "no-chroma-deflicker",
                                               QCoreApplication::translate("main", "Turn the chroma deflicker off even if the metadata asks for it"));
    parser.addOption(noChromaDeflickerOption);

    // Option to specify chroma phase
    QCommandLineOption chromaPhaseOption(QStringList() << "chroma-phase",
                                        QCoreApplication::translate("main", "Phase rotation applied to chroma components (degrees; default 0.0)"),
                                        QCoreApplication::translate("main", "number"));
    parser.addOption(chromaPhaseOption);

    // Option to select the output format (-p)
    QCommandLineOption outputFormatOption(QStringList() << "p" << "output-format",
                                       QCoreApplication::translate("main", "Output format (rgb, yuv, y4m; default rgb); RGB48, YUV444P16, GRAY16 pixel formats are supported"),
                                       QCoreApplication::translate("main", "output-format"));
    parser.addOption(outputFormatOption);

    // Option to set the black and white output flag (causes output to be black and white) (-b)
    QCommandLineOption setBwModeOption(QStringList() << "b" << "blackandwhite",
                                       QCoreApplication::translate("main", "Output in black and white"));
    parser.addOption(setBwModeOption);

    // Option to select output padding (-pad)
    QCommandLineOption outputPaddingOption(QStringList() << "pad" << "output-padding",
                                       QCoreApplication::translate("main", "Pad the output frame to a multiple of this many pixels on both axes (1 means no padding, maximum is 32)"),
                                       QCoreApplication::translate("main", "number"));
    parser.addOption(outputPaddingOption);

    // Options to put black lines above and below the active lines (D1 framing)
    QCommandLineOption padTopOption(QStringList() << "pad_top",
                                    QCoreApplication::translate("main", "Black lines to output above the active lines (before any --pad padding)"),
                                    QCoreApplication::translate("main", "number"));
    parser.addOption(padTopOption);

    QCommandLineOption padBottomOption(QStringList() << "pad_bottom",
                                       QCoreApplication::translate("main", "Black lines to output below the active lines (before any --pad padding)"),
                                       QCoreApplication::translate("main", "number"));
    parser.addOption(padBottomOption);

    // Option to output full-frame 4fSC without trimming to active video
    QCommandLineOption fullFrameOption(QStringList() << "4fsc" << "full-frame",
                                       QCoreApplication::translate("main", "Output full-frame 4fSC dimensions without active-area trimming"));
    parser.addOption(fullFrameOption);

    // Option to select which decoder to use (-f)
    QCommandLineOption decoderOption(QStringList() << "f" << "decoder",
                                     QCoreApplication::translate("main", "Decoder to use (pal2d, transform2d, transform3d, secam, secam-predemod, ntsc1d, ntsc2d, ntsc3d, nntransform3d, nntsc3d, nnTransform3D, ntsc3dnoadapt, mono; default automatic)"),
                                     QCoreApplication::translate("main", "decoder"));
    parser.addOption(decoderOption);

    // Option to select the number of threads (-t)
    QCommandLineOption threadsOption(QStringList() << "t" << "threads",
                                     QCoreApplication::translate("main", "Specify the number of concurrent threads (default number of logical CPUs)"),
                                     QCoreApplication::translate("main", "number"));
    parser.addOption(threadsOption);

    // Option to override calculated firstActiveFieldLine in our video parameters (-ffll)
    QCommandLineOption firstFieldLineOption(QStringList() << "ffll" << "first_active_field_line",
                                            QCoreApplication::translate("main", "The first visible line of a field. Range 1-259 for NTSC (default: 20), 2-308 for PAL (default: 22)"),
                                            QCoreApplication::translate("main", "number"));
    parser.addOption(firstFieldLineOption);

    // Option to override calculated lastActiveFieldLine in our video parameters (-lfll)
    QCommandLineOption lastFieldLineOption(QStringList() << "lfll" << "last_active_field_line",
                                           QCoreApplication::translate("main", "The last visible line of a field. Range 1-259 for NTSC (default: 259), 2-308 for PAL (default: 308)"),
                                           QCoreApplication::translate("main", "number"));
    parser.addOption(lastFieldLineOption);

    // Option to override calculated firstActiveFrameLine in our video parameters (-ffrl)
    QCommandLineOption firstFrameLineOption(QStringList() << "ffrl" << "first_active_frame_line",
                                            QCoreApplication::translate("main", "The first visible line of a frame. Range 1-525 for NTSC (default: 40), 1-620 for PAL (default: 44)"),
                                            QCoreApplication::translate("main", "number"));
    parser.addOption(firstFrameLineOption);

    // Option to override calculated lastActiveFieldLine in our video parameters (-lfll)
    QCommandLineOption lastFrameLineOption(QStringList() << "lfrl" << "last_active_frame_line",
                                           QCoreApplication::translate("main", "The last visible line of a frame. Range 1-525 for NTSC (default: 525), 1-620 for PAL (default: 620)"),
                                           QCoreApplication::translate("main", "number"));
    parser.addOption(lastFrameLineOption);

    // Options to override the horizontal active region from the metadata
    QCommandLineOption activeVideoStartOption(QStringList() << "active_video_start",
                                              QCoreApplication::translate("main", "The first sample of a line to output (default: activeVideoStart from the metadata)"),
                                              QCoreApplication::translate("main", "number"));
    parser.addOption(activeVideoStartOption);

    QCommandLineOption activeVideoEndOption(QStringList() << "active_video_end",
                                            QCoreApplication::translate("main", "The sample after the last sample of a line to output (default: activeVideoEnd from the metadata)"),
                                            QCoreApplication::translate("main", "number"));
    parser.addOption(activeVideoEndOption);

    // -- NTSC decoder options --

    // Option to overlay the adaptive filter map
    QCommandLineOption showMapOption(QStringList() << "o" << "oftest",
                                     QCoreApplication::translate("main", "NTSC: Overlay the adaptive filter map (only used for testing)"));
    parser.addOption(showMapOption);

    // Option to set the chroma noise reduction level
    QCommandLineOption chromaNROption(QStringList() << "chroma-nr",
                                      QCoreApplication::translate("main", "NTSC: Chroma noise reduction level in dB (default 0.0)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(chromaNROption);

    // Option to set the luma noise reduction level
    QCommandLineOption lumaNROption(QStringList() << "luma-nr",
                                    QCoreApplication::translate("main", "Luma noise reduction level in dB (default 0.0)"),
                                    QCoreApplication::translate("main", "number"));
    parser.addOption(lumaNROption);

    // Option to use phase compensating decoder
    QCommandLineOption ntscPhaseCompOption(QStringList() << "ntsc-phase-comp",
                                           QCoreApplication::translate("main", "NTSC: Adjust phase per-line using burst phase"));
    parser.addOption(ntscPhaseCompOption);

    // Option to set the 3D adaptive filter threshold
    QCommandLineOption adaptThresholdOption(QStringList() << "adapt-threshold",
                                            QCoreApplication::translate("main", "NTSC: 3D adaptive filter threshold (default 1.0, higher = more 3D)"),
                                            QCoreApplication::translate("main", "number"));
    parser.addOption(adaptThresholdOption);

    // Option to set the chroma weight for 3D adaptive filter
    QCommandLineOption chromaWeightOption(QStringList() << "chroma-weight",
                                          QCoreApplication::translate("main", "NTSC: Chroma weight for 3D adaptive filter (default 1.0, higher = more 2D)"),
                                          QCoreApplication::translate("main", "number"));
    parser.addOption(chromaWeightOption);

    // -- PAL decoder options --

    // Option to use Simple PAL UV filter
    QCommandLineOption simplePALOption(QStringList() << "simple-pal",
                                           QCoreApplication::translate("main", "Transform: Use 1D UV filter (default 2D)"));
    parser.addOption(simplePALOption);

    // Option to select the Transform PAL threshold
    QCommandLineOption transformThresholdOption(QStringList() << "transform-threshold",
                                                QCoreApplication::translate("main", "Transform: Uniform similarity threshold (default 0.4)"),
                                                QCoreApplication::translate("main", "number"));
    parser.addOption(transformThresholdOption);

    // Option to select the Transform PAL thresholds file
    QCommandLineOption transformThresholdsOption(QStringList() << "transform-thresholds",
                                                 QCoreApplication::translate("main", "Transform: File containing per-bin similarity thresholds"),
                                                 QCoreApplication::translate("main", "file"));
    parser.addOption(transformThresholdsOption);

    // Option to overlay the FFTs
    QCommandLineOption showFFTsOption(QStringList() << "show-ffts",
                                      QCoreApplication::translate("main", "Transform: Overlay the input and output FFTs"));
    parser.addOption(showFFTsOption);

    // -- SECAM decoder options --

    // Option to force the SECAM pre-demod decoder's first-line identity
    QCommandLineOption secamFirstLineIsRedOption(QStringList() << "secam-first-line-is-red",
                                      QCoreApplication::translate("main", "SECAM pre-demod: force first active line identity (auto uses per-field secamFirstLineIsRed metadata; true/red = D'R first; false/blue = D'B first; default auto)"),
                                      QCoreApplication::translate("main", "auto|true|false"));
    parser.addOption(secamFirstLineIsRedOption);

    // Option to set the SECAM FM click ("SECAM fire") concealment level
    QCommandLineOption secamClickNrOption(QStringList() << "secam-click-nr",
                                      QCoreApplication::translate("main", "SECAM: FM click concealment level (0 bypasses; default 1.0, higher = more aggressive)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamClickNrOption);

    // Options for an extra SECAM LF shelf de-emphasis
    QCommandLineOption secamLfExtraBreakOption(QStringList() << "secam-lf-extra-break",
                                      QCoreApplication::translate("main", "SECAM: extra LF shelf de-emphasis break frequency in Hz, on top of the standard one (default 0 = off)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamLfExtraBreakOption);

    QCommandLineOption secamLfExtraRatioOption(QStringList() << "secam-lf-extra-ratio",
                                      QCoreApplication::translate("main", "SECAM: extra LF shelf ratio, high-frequency attenuation = 1/ratio (default 3, as the standard network)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamLfExtraRatioOption);

    QCommandLineOption secamLfExtraRatioDbOption(QStringList() << "secam-lf-extra-ratio-db",
                                      QCoreApplication::translate("main", "SECAM: extra LF shelf ratio for D'B lines only (default: --secam-lf-extra-ratio)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamLfExtraRatioDbOption);

    QCommandLineOption secamLfExtraRatioDrOption(QStringList() << "secam-lf-extra-ratio-dr",
                                      QCoreApplication::translate("main", "SECAM: extra LF shelf ratio for D'R lines only (default: --secam-lf-extra-ratio)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamLfExtraRatioDrOption);

    // Options for the SECAM picture-border chroma repairs
    QCommandLineOption secamTopFixOption(QStringList() << "secam-top-fix",
                                      QCoreApplication::translate("main", "SECAM: frame lines at the top of the active picture whose chroma is copied from the first good line of the same field (default 0 = off)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamTopFixOption);

    QCommandLineOption secamRepairLinesOption(QStringList() << "secam-repair-lines",
                                      QCoreApplication::translate("main", "SECAM: head-switching repair FROM:COUNT -- COUNT frame lines starting FROM lines above the end of the active picture get their chroma interpolated per field from the good lines around (default off)"),
                                      QCoreApplication::translate("main", "from:count"));
    parser.addOption(secamRepairLinesOption);

    QCommandLineOption secamRightEdgeFixOption(QStringList() << "secam-right-edge-fix",
                                      QCoreApplication::translate("main", "SECAM: fade the colour over the last N samples of the line toward the picture (end-of-line transient; default 0 = off)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamRightEdgeFixOption);

    // Options for the SECAM luma-guided chroma reconstruction
    QCommandLineOption secamLumaGuideOption(QStringList() << "secam-luma-guide",
                                      QCoreApplication::translate("main", "SECAM: luma TBC of the same capture, used to guide the chroma edges (luma-guided CTI; enables the stage)"),
                                      QCoreApplication::translate("main", "file"));
    parser.addOption(secamLumaGuideOption);

    QCommandLineOption secamGuideRxOption(QStringList() << "secam-guide-rx",
                                      QCoreApplication::translate("main", "SECAM: luma guide horizontal window radius in samples (default 16; 0 disables)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamGuideRxOption);

    QCommandLineOption secamGuideRyOption(QStringList() << "secam-guide-ry",
                                      QCoreApplication::translate("main", "SECAM: luma guide vertical window radius in frame lines (default 3)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamGuideRyOption);

    QCommandLineOption secamGuideEpsOption(QStringList() << "secam-guide-eps",
                                      QCoreApplication::translate("main", "SECAM: luma guide regularisation, on the 0..1 luma scale (default 1e-4)"),
                                      QCoreApplication::translate("main", "number"));
    parser.addOption(secamGuideEpsOption);

    // Options for the SECAM colour-bleed measurement and reconstruction
    QCommandLineOption secamAutoOption(QStringList() << "secam-auto",
                                      QCoreApplication::translate("main", "SECAM: measure the tape before decoding (needs --secam-luma-guide) and set the extra LF shelf and the colour-bleed reconstruction from it; also enables the luma guide"));
    parser.addOption(secamAutoOption);

    QCommandLineOption secamBleedMeasureOption(QStringList() << "secam-bleed-measure",
                                      QCoreApplication::translate("main", "SECAM: measure the tape's colour-bleed responses (needs --secam-luma-guide) and write them to <prefix>_db.txt / <prefix>_dr.txt"),
                                      QCoreApplication::translate("main", "prefix"));
    parser.addOption(secamBleedMeasureOption);

    QCommandLineOption secamBleedDbOption(QStringList() << "secam-bleed-db",
                                      QCoreApplication::translate("main", "SECAM: measured D'B colour-bleed response (from --secam-bleed-measure); with --secam-bleed-dr, enables the colour-bleed reconstruction (needs --secam-luma-guide)"),
                                      QCoreApplication::translate("main", "file"));
    parser.addOption(secamBleedDbOption);

    QCommandLineOption secamBleedDrOption(QStringList() << "secam-bleed-dr",
                                      QCoreApplication::translate("main", "SECAM: measured D'R colour-bleed response (from --secam-bleed-measure)"),
                                      QCoreApplication::translate("main", "file"));
    parser.addOption(secamBleedDrOption);

    // -- Positional arguments --

    // Positional argument to specify input video file
    parser.addPositionalArgument("input", QCoreApplication::translate("main", "Specify input TBC file (- for piped input)"));

    // Positional argument to specify output video file
    parser.addPositionalArgument("output", QCoreApplication::translate("main", "Specify output file (omit or - for piped output)"));

    // Process the command line options and arguments given by the user
    parser.process(a);

    // Standard logging options
    processStandardDebugOptions(parser);

    // Get the arguments from the parser
    QString inputFileName;
    QString outputFileName = "-";
    QStringList positionalArguments = parser.positionalArguments();
    if (positionalArguments.count() == 2) {
        inputFileName = positionalArguments.at(0);
        outputFileName = positionalArguments.at(1);
    } else if (positionalArguments.count() == 1) {
        inputFileName = positionalArguments.at(0);
    } else {
        // Quit with error
        qCritical("You must specify the input TBC and output files");
        return -1;
    }

    // Check filename arguments are reasonable
    if (inputFileName == "-" && !parser.isSet(inputMetadataOption) && !parser.isSet(inputJsonOption)) {
        // Quit with error
        qCritical("With piped input, you must also specify the input metadata file");
        return -1;
    }
    if (inputFileName == outputFileName && outputFileName != "-") {
        // Quit with error
        qCritical("Input and output files cannot be the same");
        return -1;
    }

    qint32 startFrame = -1;
    qint32 length = -1;
    qint32 maxThreads = QThread::idealThreadCount();
    PalColour::Configuration palConfig;
    Comb::Configuration combConfig;
    MonoDecoder::MonoConfiguration monoConfig;
    SecamDecoder::SecamConfiguration secamConfig;
    SecamPredemodDecoder::SecamConfiguration secamPredemodConfig;
    OutputWriter::Configuration outputConfig;

    if (parser.isSet(startFrameOption)) {
        startFrame = parser.value(startFrameOption).toInt();

        if (startFrame < 1) {
            // Quit with error
            qCritical("Specified startFrame must be at least 1");
            return -1;
        }
    }

    if (parser.isSet(lengthOption)) {
        length = parser.value(lengthOption).toInt();

        if (length < 1) {
            // Quit with error
            qCritical("Specified length must be greater than zero frames");
            return -1;
        }
    }

    if (parser.isSet(threadsOption)) {
        maxThreads = parser.value(threadsOption).toInt();

        if (maxThreads < 1) {
            // Quit with error
            qCritical("Specified number of threads must be greater than zero");
            return -1;
        }
    }

    if (parser.isSet(chromaGainOption)) {
        const double value = parser.value(chromaGainOption).toDouble();
        palConfig.chromaGain = value;
        combConfig.chromaGain = value;
        secamConfig.chromaGain = value;
        secamPredemodConfig.chromaGain = value;

        if (value < 0.0) {
            // Quit with error
            qCritical("Chroma gain must not be less than 0");
            return -1;
        }
    }

    if (parser.isSet(chromaPhaseOption)) {
        const double value = parser.value(chromaPhaseOption).toDouble();
        palConfig.chromaPhase = value;
        combConfig.chromaPhase = value;
        secamConfig.chromaPhase = value;
    }

    if (parser.isSet(secamClickNrOption)) {
        const double value = parser.value(secamClickNrOption).toDouble();
        if (value < 0.0) {
            qCritical("SECAM click NR level cannot be negative");
            return -1;
        }
        secamConfig.clickNrLevel = value;
    }

    if (parser.isSet(secamLfExtraBreakOption)) {
        const double value = parser.value(secamLfExtraBreakOption).toDouble();
        if (value < 0.0) {
            qCritical("SECAM extra LF shelf break frequency cannot be negative");
            return -1;
        }
        secamConfig.lfExtraBreak = value;
    }

    if (parser.isSet(secamLfExtraRatioOption)) {
        const double value = parser.value(secamLfExtraRatioOption).toDouble();
        if (value < 1.0) {
            qCritical("SECAM extra LF shelf ratio must be at least 1");
            return -1;
        }
        secamConfig.lfExtraRatio = value;
    }

    for (const auto &[option, target] : {std::pair{&secamLfExtraRatioDbOption, &secamConfig.lfExtraRatioDb},
                                         std::pair{&secamLfExtraRatioDrOption, &secamConfig.lfExtraRatioDr}}) {
        if (parser.isSet(*option)) {
            const double value = parser.value(*option).toDouble();
            if (value < 1.0) {
                qCritical("SECAM extra LF shelf ratio must be at least 1");
                return -1;
            }
            *target = value;
        }
    }

    if (parser.isSet(secamTopFixOption)) {
        const qint32 value = parser.value(secamTopFixOption).toInt();
        if (value < 0) {
            qCritical("SECAM top fix line count cannot be negative");
            return -1;
        }
        secamConfig.topFix = value;
    }

    if (parser.isSet(secamRepairLinesOption)) {
        const QStringList values = parser.value(secamRepairLinesOption).split(':');
        bool fromOk = false, countOk = false;
        const qint32 from = values.size() == 2 ? values[0].toInt(&fromOk) : 0;
        const qint32 count = values.size() == 2 ? values[1].toInt(&countOk) : 0;
        if (!fromOk || !countOk || from <= 0 || count <= 0 || count > from) {
            qCritical("SECAM repair lines must be FROM:COUNT with 0 < COUNT <= FROM");
            return -1;
        }
        secamConfig.repairFromBottom = from;
        secamConfig.repairCount = count;
    }

    if (parser.isSet(secamRightEdgeFixOption)) {
        const qint32 value = parser.value(secamRightEdgeFixOption).toInt();
        if (value < 0) {
            qCritical("SECAM right edge fix length cannot be negative");
            return -1;
        }
        secamConfig.rightEdgeFix = value;
    }

    QString secamLumaGuideFile;
    if (parser.isSet(secamLumaGuideOption)) {
        secamLumaGuideFile = parser.value(secamLumaGuideOption);
        secamConfig.guideRadiusX = 16;
    }

    if (parser.isSet(secamGuideRxOption)) {
        const qint32 value = parser.value(secamGuideRxOption).toInt();
        if (value < 0) {
            qCritical("SECAM luma guide radius cannot be negative");
            return -1;
        }
        secamConfig.guideRadiusX = value;
    }

    if (parser.isSet(secamGuideRyOption)) {
        const qint32 value = parser.value(secamGuideRyOption).toInt();
        if (value < 0) {
            qCritical("SECAM luma guide radius cannot be negative");
            return -1;
        }
        secamConfig.guideRadiusY = value;
    }

    if (parser.isSet(secamGuideEpsOption)) {
        const double value = parser.value(secamGuideEpsOption).toDouble();
        if (value <= 0.0) {
            qCritical("SECAM luma guide regularisation must be greater than 0");
            return -1;
        }
        secamConfig.guideEps = value;
    }

    if (secamConfig.guideRadiusX > 0 && secamLumaGuideFile.isEmpty()) {
        qCritical("--secam-guide-rx needs --secam-luma-guide");
        return -1;
    }

    if (parser.isSet(secamBleedDbOption) != parser.isSet(secamBleedDrOption)) {
        qCritical("--secam-bleed-db and --secam-bleed-dr must be given together");
        return -1;
    }

    if (parser.isSet(secamBleedDbOption)) {
        std::string error;
        secamConfig.bleed.kernelDb = SecamBleed::readKernel(parser.value(secamBleedDbOption).toStdString(), error);
        if (error.empty()) {
            secamConfig.bleed.kernelDr = SecamBleed::readKernel(parser.value(secamBleedDrOption).toStdString(), error);
        }
        if (!error.empty()) {
            qCritical().noquote() << QString::fromStdString(error);
            return -1;
        }
    }

    QString secamBleedMeasurePrefix;
    if (parser.isSet(secamBleedMeasureOption)) {
        secamBleedMeasurePrefix = parser.value(secamBleedMeasureOption);
        secamConfig.bleedMeasure = true;
    }

    const bool secamAuto = parser.isSet(secamAutoOption);
    if (secamAuto && secamLumaGuideFile.isEmpty()) {
        qCritical("--secam-auto needs --secam-luma-guide");
        return -1;
    }

    if ((secamConfig.bleed.enabled() || secamConfig.bleedMeasure) && secamLumaGuideFile.isEmpty()) {
        qCritical("The SECAM colour-bleed measurement and reconstruction need --secam-luma-guide");
        return -1;
    }

    bool bwMode = parser.isSet(setBwModeOption);
    if (bwMode) {
        palConfig.chromaGain = 0.0;
        combConfig.chromaGain = 0.0;
        secamConfig.chromaGain = 0.0;
        secamPredemodConfig.chromaGain = 0.0;
    }

    if (parser.isSet(showMapOption)) {
        combConfig.showMap = true;
    }

    if (parser.isSet(chromaNROption)) {
        combConfig.cNRLevel = parser.value(chromaNROption).toDouble();

        if (combConfig.cNRLevel < 0.0) {
            // Quit with error
            qCritical("Chroma noise reduction cannot be negative");
            return -1;
        }
    }

    if (parser.isSet(lumaNROption)) {
        combConfig.yNRLevel = parser.value(lumaNROption).toDouble();
        palConfig.yNRLevel = parser.value(lumaNROption).toDouble();
        monoConfig.yNRLevel = parser.value(lumaNROption).toDouble();

        if (combConfig.yNRLevel < 0.0) {
            // Quit with error
            qCritical("Luma noise reduction cannot be negative");
            return -1;
        }
    }

    if (parser.isSet(ntscPhaseCompOption)) {
        combConfig.phaseCompensation = true;
    }

    if (parser.isSet(adaptThresholdOption)) {
        combConfig.adaptThreshold = parser.value(adaptThresholdOption).toDouble();

        if (combConfig.adaptThreshold <= 0.0) {
            qCritical("Adapt threshold must be greater than 0");
            return -1;
        }
    }

    if (parser.isSet(chromaWeightOption)) {
        combConfig.chromaWeight = parser.value(chromaWeightOption).toDouble();

        if (combConfig.chromaWeight < 0.0) {
            qCritical("Chroma weight must be greater than or equal to 0");
            return -1;
        }
    }

    if (parser.isSet(simplePALOption)) {
        palConfig.simplePAL = true;
    }

    if (parser.isSet(transformThresholdOption)) {
        palConfig.transformThreshold = parser.value(transformThresholdOption).toDouble();

        if (palConfig.transformThreshold < 0.0 || palConfig.transformThreshold > 1.0) {
            // Quit with error
            qCritical("Transform threshold must be between 0 and 1");
            return -1;
        }
    }

    // SECAM pre-demod decoder: optional first-line identity override
    if (parser.isSet(secamFirstLineIsRedOption)) {
        const QString value = parser.value(secamFirstLineIsRedOption).trimmed().toLower();
        if (value == QStringLiteral("auto") || value.isEmpty()) {
            secamPredemodConfig.firstLineIsRedOverride = -1;
        } else if (value == QStringLiteral("true") || value == QStringLiteral("1") || value == QStringLiteral("red")) {
            secamPredemodConfig.firstLineIsRedOverride = 1;
        } else if (value == QStringLiteral("false") || value == QStringLiteral("0") || value == QStringLiteral("blue")) {
            secamPredemodConfig.firstLineIsRedOverride = 0;
        } else {
            qCritical("--secam-first-line-is-red must be one of: auto, true, false");
            return -1;
        }
    }

    TbcMetaData::LineParameters lineParameters;
    if (parser.isSet(firstFieldLineOption)) {
        lineParameters.firstActiveFieldLine = parser.value(firstFieldLineOption).toInt();
    }
    
    if (parser.isSet(lastFieldLineOption)) {
        lineParameters.lastActiveFieldLine = parser.value(lastFieldLineOption).toInt();
    }
    
    if (parser.isSet(firstFrameLineOption)) {
        lineParameters.firstActiveFrameLine = parser.value(firstFrameLineOption).toInt();
    }
    
    if (parser.isSet(lastFrameLineOption)) {
        lineParameters.lastActiveFrameLine = parser.value(lastFrameLineOption).toInt();
    }

    // Work out the metadata filename
    QString inputMetadataFileName;
    if (parser.isSet(inputMetadataOption) && parser.isSet(inputJsonOption)) {
        qCritical("Specify only one of --input-metadata or --input-json");
        return -1;
    }
    if (parser.isSet(inputMetadataOption)) {
        inputMetadataFileName = parser.value(inputMetadataOption);
    } else if (parser.isSet(inputJsonOption)) {
        inputMetadataFileName = parser.value(inputJsonOption);
    } else {
        inputMetadataFileName = resolveDefaultMetadataFilename(inputFileName);
    }

    // Load the source video metadata
    TbcMetaData metaData;
    if (!metaData.read(inputMetadataFileName)) {
        qCritical() << "Unable to open ld-decode metadata file:" << inputMetadataFileName;
        return -1;
    }
    
    metaData.processLineParameters(lineParameters);

    if (parser.isSet(activeVideoStartOption) || parser.isSet(activeVideoEndOption)) {
        TbcMetaData::VideoParameters adjusted = metaData.getVideoParameters();
        if (parser.isSet(activeVideoStartOption)) {
            adjusted.activeVideoStart = parser.value(activeVideoStartOption).toInt();
        }
        if (parser.isSet(activeVideoEndOption)) {
            adjusted.activeVideoEnd = parser.value(activeVideoEndOption).toInt();
        }
        if (adjusted.activeVideoStart < 0 || adjusted.activeVideoEnd > adjusted.fieldWidth
            || adjusted.activeVideoStart >= adjusted.activeVideoEnd) {
            qCritical().nospace() << "--active_video_start/--active_video_end must give a range inside the line (0 to "
                                  << adjusted.fieldWidth << "); got " << adjusted.activeVideoStart << " to "
                                  << adjusted.activeVideoEnd;
            return -1;
        }
        metaData.setVideoParameters(adjusted);
    }

    // Reverse field order if required
    if (parser.isSet(setReverseOption)) {
        qInfo() << "Expected field order is reversed to second field/first field";
        metaData.setIsFirstFieldFirst(false);
    }
    if (parser.isSet(chromaDeflickerOption) || parser.isSet(noChromaDeflickerOption)) {
        TbcMetaData::VideoParameters adjusted = metaData.getVideoParameters();
        adjusted.chromaDeflicker = parser.isSet(chromaDeflickerOption) && !parser.isSet(noChromaDeflickerOption);
        metaData.setVideoParameters(adjusted);
    }
    const TbcMetaData::VideoParameters &videoParameters = metaData.getVideoParameters();
    if (!parser.isSet(chromaGainOption) && !bwMode && videoParameters.chromaGain >= 0.0) {
        palConfig.chromaGain = videoParameters.chromaGain;
        combConfig.chromaGain = videoParameters.chromaGain;
        secamConfig.chromaGain = videoParameters.chromaGain;
        secamPredemodConfig.chromaGain = videoParameters.chromaGain;
    }
    if (!parser.isSet(chromaPhaseOption) && videoParameters.chromaPhase != -1.0) {
        palConfig.chromaPhase = videoParameters.chromaPhase;
        combConfig.chromaPhase = videoParameters.chromaPhase;
        secamConfig.chromaPhase = videoParameters.chromaPhase;
    }
    outputConfig.chromaShiftX = parser.isSet(chromaShiftXOption) ? parser.value(chromaShiftXOption).toDouble()
                                                                 : videoParameters.ycDelayX;
    outputConfig.chromaShiftY = parser.isSet(chromaShiftYOption) ? parser.value(chromaShiftYOption).toDouble()
                                                                 : videoParameters.ycDelayY;
    outputConfig.chromaHue = parser.isSet(chromaHueOption) ? parser.value(chromaHueOption).toDouble()
                                                           : videoParameters.chromaHue;
    if (outputConfig.chromaHue != 0.0) {
        qInfo() << "Hue: colours rotated" << outputConfig.chromaHue << "degrees";
    }
    outputConfig.lumaGain = parser.isSet(lumaGainOption) ? parser.value(lumaGainOption).toDouble()
                                                         : videoParameters.lumaGain;
    outputConfig.lumaBlack = videoParameters.black16bIre;
    if (outputConfig.lumaGain != 1.0) {
        qInfo() << "Luma gain:" << outputConfig.lumaGain;
    }
    if (outputConfig.chromaShiftX != 0.0 || outputConfig.chromaShiftY != 0.0) {
        qInfo() << "Y/C delay: chroma moved" << outputConfig.chromaShiftX << "samples right and"
                << outputConfig.chromaShiftY << "field lines down";
    }
    if (!parser.isSet(lumaNROption) && videoParameters.lumaNR >= 0.0) {
        palConfig.yNRLevel = videoParameters.lumaNR;
        combConfig.yNRLevel = videoParameters.lumaNR;
        monoConfig.yNRLevel = videoParameters.lumaNR;
    }
    if (!parser.isSet(ntscPhaseCompOption) && videoParameters.ntscPhaseCompensation != -1) {
        combConfig.phaseCompensation = (videoParameters.ntscPhaseCompensation == 1);
    }
    if (!parser.isSet(adaptThresholdOption) && videoParameters.ntscAdaptThreshold >= 0.0) {
        combConfig.adaptThreshold = videoParameters.ntscAdaptThreshold;
    }
    if (!parser.isSet(chromaWeightOption) && videoParameters.ntscChromaWeight >= 0.0) {
        combConfig.chromaWeight = videoParameters.ntscChromaWeight;
    }
    if (!parser.isSet(decoderOption) && videoParameters.ntscAdaptive != -1) {
        combConfig.adaptive = (videoParameters.ntscAdaptive == 1);
    }
    if (!parser.isSet(transformThresholdOption) && videoParameters.palTransformThreshold >= 0.0) {
        palConfig.transformThreshold = videoParameters.palTransformThreshold;
    }

    // SECAM: capture the original first active field line before any
    // full-frame widening (which happens later in DecoderPool::process).
    // The decoder uses it to zero V-interval chroma in full-frame mode.
    secamConfig.nominalFirstActiveFieldLine = videoParameters.firstActiveFieldLine;

    // Work out which decoder to use
    QString decoderName;
    if (parser.isSet(decoderOption)) {
        decoderName = parser.value(decoderOption);
    } else if (!videoParameters.chromaDecoder.isEmpty()) {
        const QString metadataDecoder = videoParameters.chromaDecoder.toLower();
        const QStringList validDecoders = { "pal2d", "transform2d", "transform3d", "ntsc1d", "ntsc2d", "ntsc3d", "nntransform3d", "nntsc3d", "ntsc3dnoadapt", "mono", "secam", "secam-predemod" };
        if (validDecoders.contains(metadataDecoder)) {
            decoderName = metadataDecoder;
        } else {
            qWarning() << "Unknown metadata chroma decoder value:" << videoParameters.chromaDecoder;
        }
    } else {
        // Check if video parameters are valid before accessing them
        try {
            const VideoSystem system = metaData.getVideoParameters().system;
            if (system == NTSC) {
                decoderName = "ntsc2d";
            } else if (system == SECAM || system == MESECAM) {
                // SECAM/MESECAM carry an FM chroma block that the PAL/NTSC
                // QAM decoders cannot read -- they emit neutral chroma (i.e.
                // mono output). Default to the SECAM FM decoder so a source
                // whose metadata has no chromaDecoder string still decodes in
                // colour. Matches tbc-video-export's video_system_secam default.
                decoderName = "secam";
            } else {
                decoderName = "pal2d";
            }
        } catch (const std::exception& e) {
            qCritical() << "Failed to access video parameters from metadata file:" << e.what();
            return -1;
        }
    }

    // Require ntsc3d if the map overlay is selected
    if (combConfig.showMap && decoderName != "ntsc3d") {
        qCritical() << "Can only show adaptive filter map with the ntsc3d decoder";
        return -1;
    }

    // Require transform2d/3d if the FFT overlay is selected
    if (palConfig.showFFTs && decoderName != "transform2d" && decoderName != "transform3d") {
        qCritical() << "Can only show FFTs with the transform2d/transform3d decoders";
        return -1;
    }

    // Select the decoder
    std::unique_ptr<Decoder> decoder;
    if (decoderName == "pal2d") {
        decoder = std::make_unique<PalDecoder>(palConfig);
    } else if (decoderName == "transform2d") {
        palConfig.chromaFilter = PalColour::transform2DFilter;
        if (!loadTransformThresholds(parser, transformThresholdsOption, palConfig)) {
            return -1;
        }
        decoder = std::make_unique<PalDecoder>(palConfig);
    } else if (decoderName == "transform3d") {
        palConfig.chromaFilter = PalColour::transform3DFilter;
        if (!loadTransformThresholds(parser, transformThresholdsOption, palConfig)) {
            return -1;
        }
        decoder = std::make_unique<PalDecoder>(palConfig);
    } else if (decoderName == "ntsc1d") {
        combConfig.dimensions = 1;
        decoder = std::make_unique<NtscDecoder>(combConfig);
    } else if (decoderName == "ntsc2d") {
        combConfig.dimensions = 2;
        decoder = std::make_unique<NtscDecoder>(combConfig);
    } else if (decoderName == "ntsc3d") {
        combConfig.dimensions = 3;
        decoder = std::make_unique<NtscDecoder>(combConfig);
    } else if (decoderName == "nntransform3d" || decoderName == "nntsc3d") {
        combConfig.dimensions = 3;
        combConfig.nnTransform3D = true;
        decoder = std::make_unique<NtscDecoder>(combConfig);
    } else if (decoderName == "ntsc3dnoadapt") {
        combConfig.dimensions = 3;
        combConfig.adaptive = false;
        decoder = std::make_unique<NtscDecoder>(combConfig);
    } else if (decoderName == "nnTransform3D") {
        combConfig.dimensions = 3;
        combConfig.useNNTransform3D = true; 
        decoder = std::make_unique<NtscDecoder>(combConfig);
        
        
        if (!parser.isSet(threadsOption)) {
            qInfo() << "==========================================================";
            qInfo() << "[Auto-Config] NNTransform3D (GPU) filter is active.";
            qInfo() << "[Auto-Config] Automatically clamping to 1 thread to prevent VRAM overflow.";
            qInfo() << "==========================================================";
            maxThreads = 1; 
        } else if (maxThreads > 3) {
            
            qWarning() << "[DANGER] You forced" << maxThreads << "threads with GPU acceleration.";
            qWarning() << "[DANGER] Your VRAM will likely explode (OOM). Safe limit is 1~2.";
        }
        

    } else if (decoderName == "mono") {
        decoder = std::make_unique<MonoDecoder>(monoConfig);
    } else if (decoderName == "secam") {
        decoder = std::make_unique<SecamDecoder>(secamConfig);
    } else if (decoderName == "secam-predemod") {
        decoder = std::make_unique<SecamPredemodDecoder>(secamPredemodConfig);
    } else {
        qCritical() << "Unknown decoder" << decoderName;
        return -1;
    }

    // Select the output format
    QString outputFormatName;
    if (parser.isSet(outputFormatOption)) {
        outputFormatName = parser.value(outputFormatOption);
    } else {
        outputFormatName = "rgb";
    }
    if (outputFormatName == "yuv" || outputFormatName == "y4m") {
        if (outputFormatName == "y4m") {
            outputConfig.outputY4m = true;
        }
        if (bwMode || decoderName == "mono") {
            outputConfig.pixelFormat = OutputWriter::PixelFormat::GRAY16;
        } else {
            outputConfig.pixelFormat = OutputWriter::PixelFormat::YUV444P16;
        }
    } else if (outputFormatName == "rgb") {
        outputConfig.pixelFormat = OutputWriter::PixelFormat::RGB48;
    } else {
        qCritical() << "Unknown output format" << outputFormatName;
        return -1;
    }

    if (parser.isSet(outputPaddingOption)) {
        outputConfig.paddingAmount = parser.value(outputPaddingOption).toInt();
        if (outputConfig.paddingAmount < 1 || outputConfig.paddingAmount > 32) {
            qInfo() << "Invalid value" << outputConfig.paddingAmount << "specified for padding amount, defaulting to 8.";
            outputConfig.paddingAmount = 8;
        }
    }

    outputConfig.padTopLines = parser.value(padTopOption).toInt();
    outputConfig.padBottomLines = parser.value(padBottomOption).toInt();
    if (outputConfig.padTopLines < 0 || outputConfig.padBottomLines < 0) {
        qCritical("--pad_top and --pad_bottom must not be negative");
        return -1;
    }

    if (parser.isSet(fullFrameOption)) {
        outputConfig.trimToActiveRegion = false;
        outputConfig.fullFrameDecode = true;
    }
    
    // --secam-auto: measure the tape on short chunks spread over the requested
    // range (output discarded), then decode with what was measured.
    if (secamAuto) {
        if (decoderName != "secam") {
            qCritical("--secam-auto needs the secam decoder");
            return -1;
        }
        QTemporaryDir measureDir;
        if (!measureDir.isValid()) {
            qCritical("--secam-auto: cannot create a temporary directory");
            return -1;
        }
        const qint32 first = startFrame == -1 ? 1 : startFrame;
        const qint32 count = length == -1 ? metaData.getNumberOfFrames() - (first - 1) : length;
        // Up to kMeasureFrames frames, in chunks of kChunkFrames spread evenly
        // (all of them on a short capture)
        constexpr qint32 kMeasureFrames = 600;
        constexpr qint32 kChunkFrames = 10;
        const qint32 kChunks = kMeasureFrames / kChunkFrames;
        const auto measure = [&](const SecamDecoder::SecamConfiguration &config) -> std::unique_ptr<SecamDecoder> {
            auto measurer = std::make_unique<SecamDecoder>(config);
            const qint32 chunks = std::max(1, std::min(kChunks, count / kChunkFrames));
            for (qint32 k = 0; k < chunks; k++) {
                const qint32 chunkStart = first + static_cast<qint32>((static_cast<qint64>(count - kChunkFrames) * (2 * k + 1)) / (2 * chunks));
                OutputWriter::Configuration measureOutput = outputConfig;
                DecoderPool pool(*measurer, inputFileName, metaData, measureOutput, measureDir.filePath("measure"),
                                 std::max(first, chunkStart), std::min(kChunkFrames, count), maxThreads);
                pool.setGuideFile(secamLumaGuideFile);
                if (!pool.process()) return nullptr;
            }
            return measurer;
        };

        // 1. The extra LF shelf, from the colour steps of the decode without it
        //    (after the guided filter, which sharpens the steps the same way
        //    with or without the shelf).
        constexpr double kAutoLfBreak = 50000.0;
        SecamDecoder::SecamConfiguration lfConfig = secamConfig;
        lfConfig.lfExtraBreak = 0.0;
        lfConfig.bleed = SecamBleed::Params();
        lfConfig.lfMeasure = true;
        lfConfig.topFix = lfConfig.repairFromBottom = lfConfig.repairCount = lfConfig.rightEdgeFix = 0;
        lfConfig.measureStride = 1;
        std::unique_ptr<SecamDecoder> lfMeasurer = measure(lfConfig);
        if (!lfMeasurer) return -1;
        const bool lfGiven = parser.isSet(secamLfExtraBreakOption) || parser.isSet(secamLfExtraRatioOption)
                             || parser.isSet(secamLfExtraRatioDbOption) || parser.isSet(secamLfExtraRatioDrOption);
        const double ratioDb = lfMeasurer->lfMeasuredRatio(false, kAutoLfBreak);
        const double ratioDr = lfMeasurer->lfMeasuredRatio(true, kAutoLfBreak);
        if (lfGiven) {
            qInfo("SECAM auto: extra LF shelf given on the command line, not measured");
        } else if (ratioDb > 0.0 && ratioDr > 0.0) {
            secamConfig.lfExtraBreak = kAutoLfBreak;
            secamConfig.lfExtraRatioDb = ratioDb;
            secamConfig.lfExtraRatioDr = ratioDr;
            qInfo().noquote() << "SECAM auto: extra LF shelf" << kAutoLfBreak << "Hz, ratio D'B" << ratioDb << "D'R" << ratioDr;
        } else {
            qInfo("SECAM auto: too few clean colour edges for the LF shelf, left off");
        }

        // The picture-border repairs, from the same plain decode (an option
        // given on the command line wins).
        {
            qint32 topFix = 0, repairFrom = 0, repairCount = 0, rightEdge = 0;
            lfMeasurer->bordersMeasured(topFix, repairFrom, repairCount, rightEdge);
            if (!parser.isSet(secamTopFixOption)) secamConfig.topFix = topFix;
            if (!parser.isSet(secamRepairLinesOption)) {
                secamConfig.repairFromBottom = repairFrom;
                secamConfig.repairCount = repairCount;
            }
            if (!parser.isSet(secamRightEdgeFixOption)) secamConfig.rightEdgeFix = rightEdge;
            qInfo().noquote() << "SECAM auto: top fix" << secamConfig.topFix << "lines, head-switching repair"
                              << secamConfig.repairFromBottom << ":" << secamConfig.repairCount
                              << ", right edge fix" << secamConfig.rightEdgeFix << "samples";
        }

        // 2. The colour-bleed responses, on the decode with the shelf and the guide
        //    (unless given on the command line).
        if (parser.isSet(secamBleedDbOption) || parser.isSet(secamBleedDrOption)) {
            qInfo("SECAM auto: colour-bleed responses given on the command line, not measured");
        } else {
            SecamDecoder::SecamConfiguration bleedConfig = secamConfig;
            bleedConfig.bleed = SecamBleed::Params();
            bleedConfig.bleedMeasure = true;
            bleedConfig.measureStride = 1;
            std::unique_ptr<SecamDecoder> bleedMeasurer = measure(bleedConfig);
            if (!bleedMeasurer) return -1;
            SecamBleed::Params measured = secamConfig.bleed;
            if (bleedMeasurer->bleedMeasuredResponses(measured)) {
                secamConfig.bleed = measured;
                qInfo().noquote() << "SECAM auto: colour-bleed responses" << measured.kernelDb.size() << "/" << measured.kernelDr.size() << "taps";
            } else {
                qInfo("SECAM auto: colour-bleed reconstruction left off");
            }
        }
        decoder = std::make_unique<SecamDecoder>(secamConfig);
    }

    // Perform the processing
    DecoderPool decoderPool(*decoder, inputFileName, metaData, outputConfig, outputFileName, startFrame, length, maxThreads);
    if (parser.isSet(inputStartFrameOption)) {
        decoderPool.setInputStartFrame(parser.value(inputStartFrameOption).toInt());
    }
    if (!secamLumaGuideFile.isEmpty()) {
        decoderPool.setGuideFile(secamLumaGuideFile);
    }
    if (!decoderPool.process()) {
        return -1;
    }

    if (!secamBleedMeasurePrefix.isEmpty()) {
        auto *secamDecoder = dynamic_cast<SecamDecoder *>(decoder.get());
        if (secamDecoder == nullptr) {
            qCritical("--secam-bleed-measure needs the secam decoder");
            return -1;
        }
        if (!secamDecoder->writeBleedResponses(secamBleedMeasurePrefix)) {
            return -1;
        }
    }

    // Quit with success
    return 0;
}

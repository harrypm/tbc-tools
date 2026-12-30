/************************************************************************

    main.cpp

    tbc-chroma-encoder - Composite video encoder
    Copyright (C) 2019-2022 Adam Sampson
    Copyright (C) 2025 Simon Inns
    Copyright (C) 2026 Harry Munday

    This file is part of tbc-tools.

    tbc-chroma-encoder is free software: you can redistribute it and/or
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

// Single binary with two modes:
//  - CLI: encode one file (any video file ffmpeg reads, or raw RGB48/YUV444P16
//    frames) to a TBC, with VITC and CTA-608 captions in its VBI.
//  - GUI: a window to queue files (drag and drop) and choose every option,
//    used when the binary is launched bare or with --gui (or, on Windows, when
//    files are dropped on it in Explorer). The GUI runs this same binary in
//    CLI mode for each file, so both always behave the same.

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QProcess>
#include <QSize>
#include <QtGlobal>
#include <cstdio>
#include <memory>

#include "tbcmetadata.h"
#include "tbc/logging.h"
#include "tbc/uistyle.h"

#include "encoderdialog.h"
#include "mediainput.h"
#include "ntscencoder.h"
#include "palencoder.h"

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

// The window's icon: the desktop theme's (installed with the desktop entry
// on Linux), otherwise the one built in (Graphics/make_icon.py draws it on
// tbc-analyse's). The Windows executable carries it as well (appicon.rc).
static QIcon applicationIcon()
{
    QIcon icon = QIcon::fromTheme(QStringLiteral("tbc-chroma-encoder"));
    if (icon.isNull()) {
        for (const int size : {16, 32, 64, 128, 256}) {
            icon.addFile(QStringLiteral(":/icons/Graphics/%1-encoder.png").arg(size), QSize(size, size));
        }
    }
    return icon;
}

static int run(int argc, char *argv[], bool guiMode)
{
    std::unique_ptr<QCoreApplication> app;
    if (guiMode) {
        tbc::ui::prepareStockThemeEnvironment();
        app.reset(new tbc::ui::ThemedApplication(argc, argv));
    } else {
        app.reset(new QCoreApplication(argc, argv));
    }

    // Set application name and version
    QCoreApplication::setApplicationName("tbc-chroma-encoder");
    QCoreApplication::setApplicationVersion(QString("tbc-tools - Branch: %1 / Commit: %2").arg(APP_BRANCH, APP_COMMIT));
    QCoreApplication::setOrganizationDomain("domesday86.com");

    // Set up the command line parser
    QCommandLineParser parser;
    parser.setApplicationDescription(
                "tbc-chroma-encoder - Composite video encoder\n"
                "\n"
                "Encodes video to a PAL or NTSC composite TBC. The input can be any\n"
                "video file the bundled ffmpeg reads (timecode and CTA-608 captions it\n"
                "carries go into the VBI as VITC and line 21/22 data; text subtitles\n"
                "can become pop-on captions), or raw RGB48 or YUV444P16 frames of the\n"
                "active area (-p, or - for piped input).\n"
                "Run with no arguments, or --gui, for the drag-and-drop window.\n"
                "\n"
                "(c)2019-2022 Adam Sampson\n"
                "(c)2022 Phillip Blucas\n"
                "(c)2026 Harry Munday\n"
                "GPLv3 Open-Source - github: https://github.com/harrypm/tbc-tools");
    parser.addHelpOption();
    parser.addVersionOption();

    // -- General options --

    // Add the standard debug options --debug and --quiet
    addStandardDebugOptions(parser);

    QCommandLineOption guiOption(QStringList() << "gui",
                                 QCoreApplication::translate("main", "Open the encoder window (input files given are queued; other options are set in the window)"));
    parser.addOption(guiOption);
    QCommandLineOption forceDarkThemeOption(QStringList() << "force-dark-theme",
                                            QCoreApplication::translate("main", "GUI: pin the dark theme instead of following the system setting"));
    parser.addOption(forceDarkThemeOption);
    QCommandLineOption lightThemeOption(QStringList() << "light-theme",
                                        QCoreApplication::translate("main", "GUI: pin the light theme instead of following the system setting"));
    parser.addOption(lightThemeOption);

    // Option to select video system (-f)
    QCommandLineOption systemOption(QStringList() << "f" << "system",
                                    QCoreApplication::translate("main", "Video system (auto, PAL, NTSC; default auto: from the frame rate of a video file, PAL for raw input)"),
                                    QCoreApplication::translate("main", "system"));
    parser.addOption(systemOption);

    // Option to select the input format (-p)
    QCommandLineOption inputFormatOption(QStringList() << "p" << "input-format",
                                       QCoreApplication::translate("main", "Raw input format (rgb, yuv): RGB48 or YUV444P16 frames of the active area. Without it, any video file ffmpeg reads is converted; .rgb/.yuv files and - are raw RGB48/YUV444P16"),
                                       QCoreApplication::translate("main", "input-format"));
    parser.addOption(inputFormatOption);

    // Option to specify where to start in the field sequence (--field-offset)
    QCommandLineOption fieldOffsetOption(QStringList() << "field-offset",
                                         QCoreApplication::translate("main", "Offset of the first output field within the field sequence (0, 2 for NTSC; 0, 2, 4, 6 for PAL; default: 0)"),
                                         QCoreApplication::translate("main", "offset"));
    parser.addOption(fieldOffsetOption);

    QCommandLineOption threadsOption(QStringList() << "t" << "threads",
                                     QCoreApplication::translate("main", "Number of encoding threads (default: one per logical CPU)"),
                                     QCoreApplication::translate("main", "number"));
    parser.addOption(threadsOption);

    QCommandLineOption framesOption(QStringList() << "frames",
                                    QCoreApplication::translate("main", "Encode at most this many frames (default: all)"),
                                    QCoreApplication::translate("main", "number"));
    parser.addOption(framesOption);

    // -- Output options --

    QCommandLineOption outputModeOption(QStringList() << "output-mode",
                                        QCoreApplication::translate("main", "Output signal: cvbs (or composite), one composite TBC; svideo (or yc), luma with syncs and VBI in the TBC and chroma in <output>_chroma.tbc or the chroma file given (default cvbs, or svideo when a chroma file is given)"),
                                        QCoreApplication::translate("main", "mode"));
    parser.addOption(outputModeOption);

    QCommandLineOption metadataFormatOption(QStringList() << "metadata-format",
                                            QCoreApplication::translate("main", "Metadata written beside the TBC: json (<output>.json) or db (<output>.db, SQLite); default json"),
                                            QCoreApplication::translate("main", "format"));
    parser.addOption(metadataFormatOption);

    // -- Video file options --

    QCommandLineOption aspectOption(QStringList() << "aspect",
                                    QCoreApplication::translate("main", "Non-4:3 video: auto (fit, or keep anamorphic 16:9 SD as it is), fit (letterbox/pillarbox), crop (fill), stretch (anamorphic); default auto"),
                                    QCoreApplication::translate("main", "mode"));
    parser.addOption(aspectOption);

    QCommandLineOption fieldOrderOption(QStringList() << "field-order",
                                        QCoreApplication::translate("main", "Field order of the input video (auto, tff, bff, progressive; default auto: as flagged)"),
                                        QCoreApplication::translate("main", "order"));
    parser.addOption(fieldOrderOption);

    // -- VBI options --

    QCommandLineOption vitcOption(QStringList() << "vitc",
                                  QCoreApplication::translate("main", "VITC timecode (auto: when the input has timecode or --timecode-start is given; on; off; default auto)"),
                                  QCoreApplication::translate("main", "mode"));
    parser.addOption(vitcOption);

    QCommandLineOption vitcLinesOption(QStringList() << "vitc-lines",
                                       QCoreApplication::translate("main", "Field lines to carry VITC, comma-separated (default 14,16 for NTSC; 19,21 for PAL)"),
                                       QCoreApplication::translate("main", "lines"));
    parser.addOption(vitcLinesOption);

    QCommandLineOption timecodeStartOption(QStringList() << "timecode-start",
                                           QCoreApplication::translate("main", "Timecode of the first frame, HH:MM:SS:FF (HH:MM:SS;FF for drop frame), counting on from there instead of using the input's timecode"),
                                           QCoreApplication::translate("main", "timecode"));
    parser.addOption(timecodeStartOption);

    QCommandLineOption captionsOption(QStringList() << "cc",
                                      QCoreApplication::translate("main", "CTA-608 captions on line 21 (NTSC) or 22 (PAL) (auto: when the input has captions, a caption file beside it, or text subtitles; on; off; default auto)"),
                                      QCoreApplication::translate("main", "mode"));
    parser.addOption(captionsOption);

    QCommandLineOption captionFileOption(QStringList() << "cc-file",
                                         QCoreApplication::translate("main", "Caption file: Scenarist SCC, or text subtitles as pop-on captions (.srt, .ass, .ssa, .vtt, or a video file's first subtitle track) (default: <input>.scc, then <input>.srt/.ass/.ssa/.vtt beside the input, if the input has no captions of its own)"),
                                         QCoreApplication::translate("main", "file"));
    parser.addOption(captionFileOption);

    QCommandLineOption subtitlesOption(QStringList() << "cc-subtitles",
                                       QCoreApplication::translate("main", "Text subtitle track (SRT, ASS, WebVTT, MP4 timed text) to send as pop-on captions: auto (when the input has no captions and no caption file is beside it, a text track: complete rather than forced-only, then English, SDH, the default), off, or a track number as --dry-run lists them (1 = the first); default auto"),
                                       QCoreApplication::translate("main", "track"));
    parser.addOption(subtitlesOption);

    QCommandLineOption processVbiOption(QStringList() << "process-vbi",
                                        QCoreApplication::translate("main", "Run tbc-process-vbi on the TBC afterwards, so its metadata holds the VITC and captions read back from the signal"));
    parser.addOption(processVbiOption);

    QCommandLineOption dryRunOption(QStringList() << "dry-run",
                                    QCoreApplication::translate("main", "Describe the input and how it would be converted, without encoding"));
    parser.addOption(dryRunOption);

    // -- NTSC options --

    // Option to select chroma mode (--chroma-mode)
    QCommandLineOption chromaOption(QStringList() << "chroma-mode",
                                     QCoreApplication::translate("main", "NTSC: Chroma encoder mode to use (wideband-yuv, wideband-yiq, narrowband-q; default: wideband-yuv)"),
                                     QCoreApplication::translate("main", "chroma-mode"));
    parser.addOption(chromaOption);

    // Option to disable 7.5 IRE setup, as in NTSC-J (--no-setup)
    QCommandLineOption setupOption(QStringList() << "no-setup",
                                   QCoreApplication::translate("main", "NTSC: Output NTSC-J, without 7.5 IRE setup"));
    parser.addOption(setupOption);

    // -- PAL options --

    // Option to produce subcarrier-locked output (-c)
    QCommandLineOption scLockedOption(QStringList() << "c" << "sc-locked",
                                      QCoreApplication::translate("main", "PAL: Output samples are subcarrier-locked (default: line-locked)"));
    parser.addOption(scLockedOption);

    // -- Positional arguments --

    // Positional argument to specify input video file
    parser.addPositionalArgument("input", QCoreApplication::translate("main", "Specify input video file, or raw RGB/YCbCr file (- for piped input)"));

    // Positional argument to specify output video file
    parser.addPositionalArgument("output", QCoreApplication::translate("main", "Specify output TBC file (default for a video file: <input>.tbc)"),
                                 "[output]");

    // Positional argument to specify chroma output video file
    parser.addPositionalArgument("chroma", QCoreApplication::translate("main", "Specify chroma output TBC file (S-Video; default for --output-mode svideo: <output>_chroma.tbc)"),
                                 "[chroma]");

    // Process the command line options and arguments given by the user
    parser.process(*app);

    // Standard logging options
    processStandardDebugOptions(parser);

    if (guiMode) {
        auto *themedApp = static_cast<tbc::ui::ThemedApplication *>(app.get());
        // Follow the OS light/dark colour scheme by default (dark when
        // unknown), or pin light/dark via the explicit flags
        if (parser.isSet(lightThemeOption)) {
            themedApp->applyStockLightTheme();
        } else if (parser.isSet(forceDarkThemeOption)) {
            themedApp->applyStockDarkTheme();
        } else {
            themedApp->applyStockThemeFollowingSystem();
        }
        tbc::ui::enforceInputWidgetContrast(*themedApp);

        // The desktop entry's name lets Wayland desktops show its icon
        QGuiApplication::setDesktopFileName(QStringLiteral("tbc-chroma-encoder"));
        QGuiApplication::setWindowIcon(applicationIcon());

        EncoderDialog dialog;
        dialog.addFiles(parser.positionalArguments());
        dialog.show();
        return app->exec();
    }

    // Get the arguments from the parser
    QString inputFileName;
    QString outputFileName;
    QString chromaFileName;
    const QStringList positionalArguments = parser.positionalArguments();
    if (positionalArguments.count() >= 1 && positionalArguments.count() <= 3) {
        inputFileName = positionalArguments.at(0);
        if (positionalArguments.count() > 1) {
            outputFileName = positionalArguments.at(1);
        }
        if (positionalArguments.count() > 2) {
            chromaFileName = positionalArguments.at(2);
        }
    } else {
        // Quit with error
        qCritical("You must specify the input file (and optionally the output TBC file)");
        return -1;
    }

    // Raw frames: asked for, piped, or named as such. Anything else is
    // a video file for ffmpeg.
    const QString inputSuffix = QFileInfo(inputFileName).suffix().toLower();
    bool rawInput = parser.isSet(inputFormatOption) || inputFileName == "-"
                    || inputSuffix == "rgb" || inputSuffix == "yuv" || inputSuffix == "raw";

    QString systemName = parser.isSet(systemOption) ? parser.value(systemOption) : QString("auto");
    VideoSystem system = PAL;
    const bool systemAuto = (systemName.toLower() == "auto");
    if (!systemAuto && (!parseVideoSystemName(systemName.toUpper(), system) || (system != NTSC && system != PAL))) {
        // Quit with error
        qCritical("Unsupported color system");
        return -1;
    }

    const auto checkChoice = [&parser](const QCommandLineOption &option, const QStringList &choices) {
        const QString value = parser.isSet(option) ? parser.value(option).toLower() : choices.first();
        if (!choices.contains(value)) {
            qCritical().noquote() << QString("--%1 must be one of: %2").arg(option.names().last(), choices.join(", "));
            return QString();
        }
        return value;
    };
    MediaInput::Options mediaOptions;
    mediaOptions.fileName = inputFileName;
    mediaOptions.systemAuto = systemAuto;
    mediaOptions.system = system;
    mediaOptions.aspect = checkChoice(aspectOption, {"auto", "fit", "crop", "stretch"});
    mediaOptions.fieldOrder = checkChoice(fieldOrderOption, {"auto", "tff", "bff", "progressive"});
    mediaOptions.vitc = checkChoice(vitcOption, {"auto", "on", "off"});
    mediaOptions.captions = checkChoice(captionsOption, {"auto", "on", "off"});
    mediaOptions.captionFile = parser.value(captionFileOption);
    mediaOptions.timecodeStart = parser.value(timecodeStartOption);
    if (mediaOptions.aspect.isEmpty() || mediaOptions.fieldOrder.isEmpty()
        || mediaOptions.vitc.isEmpty() || mediaOptions.captions.isEmpty()) {
        return -1;
    }
    const QString outputMode = checkChoice(outputModeOption, {"cvbs", "composite", "svideo", "yc"});
    const QString metadataFormat = checkChoice(metadataFormatOption, {"json", "db"});
    if (outputMode.isEmpty() || metadataFormat.isEmpty()) {
        return -1;
    }
    // S-Video when asked for, or when a chroma file is named
    const bool sVideo = parser.isSet(outputModeOption) ? (outputMode == "svideo" || outputMode == "yc") : !chromaFileName.isEmpty();
    if (!sVideo && !chromaFileName.isEmpty()) {
        qCritical("A chroma TBC is written in S-Video mode only (--output-mode svideo)");
        return -1;
    }
    const bool jsonMetadata = (metadataFormat == "json");
    if (parser.isSet(subtitlesOption)) {
        mediaOptions.subtitles = parser.value(subtitlesOption).trimmed().toLower();
        bool isNumber = false;
        const qint32 track = mediaOptions.subtitles.toInt(&isNumber);
        if (mediaOptions.subtitles != "auto" && mediaOptions.subtitles != "off" && (!isNumber || track < 1)) {
            qCritical("--cc-subtitles must be auto, off, or a subtitle track number from 1");
            return -1;
        }
    }
    if (parser.isSet(framesOption)) {
        mediaOptions.maxFrames = parser.value(framesOption).toLongLong();
        if (mediaOptions.maxFrames < 1) {
            qCritical("--frames must be at least 1");
            return -1;
        }
    }
    qint32 threads = 0;
    if (parser.isSet(threadsOption)) {
        threads = parser.value(threadsOption).toInt();
        if (threads < 1) {
            qCritical("Specified number of threads must be greater than zero");
            return -1;
        }
    }

    // Probe a video file; one ffprobe cannot read is taken as raw frames, as
    // this tool always used to
    MediaInput media(mediaOptions);
    if (!rawInput) {
        bool toolsMissing = false;
        if (!media.probe(toolsMissing)) {
            if (toolsMissing) {
                qCritical() << "ffmpeg/ffprobe not found: they are bundled with tbc-tools (use -p rgb|yuv for raw input)";
                return -1;
            }
            if (!QFileInfo::exists(inputFileName)) {
                qCritical() << "Cannot open input file:" << inputFileName;
                return -1;
            }
            qWarning().noquote() << inputFileName << "is not a video file ffprobe can read; encoding it as raw RGB48 frames";
            rawInput = true;
        } else {
            system = media.system();
        }
    }

    int fieldOffset = 0;
    if (parser.isSet(fieldOffsetOption)) {
        fieldOffset = parser.value(fieldOffsetOption).toInt();
        if ((fieldOffset % 2) != 0
            || fieldOffset < 0
            || (system == PAL && fieldOffset > 7)
            || (system == NTSC && fieldOffset > 3)) {
            // Quit with error
            qCritical("Field offset must be 0 or 2 for NTSC, or 0, 2, 4 or 6 for PAL");
            return -1;
        }
    }

    bool addSetup = !parser.isSet(setupOption);

    // Select the input format: the converted video is always YUV444P16
    bool isComponent = !rawInput;
    if (rawInput) {
        const QString inputFormatName = parser.isSet(inputFormatOption) ? parser.value(inputFormatOption)
                                        : (inputSuffix == "yuv" ? QString("yuv") : QString("rgb"));
        if (inputFormatName == "yuv") {
            isComponent = true;
        } else if (inputFormatName != "rgb") {
            qCritical() << "Unknown input format" << inputFormatName;
            return -1;
        }
    }

    ChromaMode chromaMode = WIDEBAND_YUV;
    if (parser.isSet(chromaOption)) {
        const QString chromaName = parser.value(chromaOption);
        if (chromaName == "wideband-yiq") {
            chromaMode = WIDEBAND_YIQ;
        } else if (chromaName == "narrowband-q") {
            chromaMode = NARROWBAND_Q;
        } else if (chromaName == "wideband-yuv") {
            chromaMode = WIDEBAND_YUV;
        } else {
            // Quit with error
            qCritical("Unsupported chroma encoder mode");
            return -1;
        }
    }

    const bool scLocked = parser.isSet(scLockedOption);

    // VBI lines: VITC where the standards recommend [ITU-R BR.780-2 6.20],
    // captions on line 21 [CTA-608-E], or 22 for 625-line systems
    const qint32 captionLine = (system == NTSC) ? 21 : 22;
    std::vector<qint32> vitcLines = (system == NTSC) ? std::vector<qint32> {14, 16} : std::vector<qint32> {19, 21};
    if (parser.isSet(vitcLinesOption)) {
        vitcLines.clear();
        const qint32 lowest = (system == NTSC) ? 10 : 6;
        const qint32 highest = (system == NTSC) ? 20 : 22;
        for (const QString &field : parser.value(vitcLinesOption).split(',', Qt::SkipEmptyParts)) {
            bool ok = false;
            const qint32 line = field.trimmed().toInt(&ok);
            if (!ok || line < lowest || line > highest || line == captionLine) {
                qCritical().noquote() << QString("VITC lines must be %1-%2 for %3, and not the caption line (%4)")
                                             .arg(lowest).arg(highest).arg(system == NTSC ? "NTSC" : "PAL").arg(captionLine);
                return -1;
            }
            vitcLines.push_back(line);
        }
        if (vitcLines.empty()) {
            qCritical("No VITC lines given");
            return -1;
        }
    }

    // A video file's output defaults to beside it
    if (outputFileName.isEmpty()) {
        if (rawInput) {
            qCritical("You must specify the output TBC file for raw input");
            return -1;
        }
        const QFileInfo inputInfo(inputFileName);
        outputFileName = QDir(inputInfo.absolutePath()).filePath(inputInfo.completeBaseName() + ".tbc");
    }
    if (QFileInfo(inputFileName).absoluteFilePath() == QFileInfo(outputFileName).absoluteFilePath()) {
        // Quit with error
        qCritical("Input and output files cannot be the same");
        return -1;
    }

    // S-Video: the chroma TBC goes beside the luma one, named as vhs-decode
    // names it. Files an earlier encode to this TBC left, which other tools
    // would read with the new one: metadata in the other format, and a chroma
    // TBC this encode does not write.
    const QString outputStem = outputFileName.endsWith(".tbc", Qt::CaseInsensitive) ? outputFileName.chopped(4) : outputFileName;
    const QString pairedChromaFileName = outputStem + "_chroma.tbc";
    if (sVideo && chromaFileName.isEmpty()) {
        chromaFileName = pairedChromaFileName;
    }
    if (sVideo && (QFileInfo(chromaFileName).absoluteFilePath() == QFileInfo(outputFileName).absoluteFilePath()
                   || QFileInfo(chromaFileName).absoluteFilePath() == QFileInfo(inputFileName).absoluteFilePath())) {
        qCritical("The chroma TBC cannot be the input or the output TBC");
        return -1;
    }
    const QString metadataFileName = outputFileName + (jsonMetadata ? ".json" : ".db");
    QStringList staleFileNames {outputFileName + (jsonMetadata ? ".db" : ".json")};
    if (!sVideo || QFileInfo(chromaFileName).absoluteFilePath() != QFileInfo(pairedChromaFileName).absoluteFilePath()) {
        staleFileNames << pairedChromaFileName;
    }
    QStringList outputFiles {QFileInfo(outputFileName).fileName() + (sVideo ? " (luma, syncs and VBI)" : " (composite)")};
    if (sVideo) {
        outputFiles << QFileInfo(chromaFileName).fileName() + " (chroma)";
    }
    outputFiles << QFileInfo(metadataFileName).fileName() + (jsonMetadata ? " (JSON metadata)" : " (SQLite metadata)");
    QString outputSummary = "Output files: " + outputFiles.join(", ");
    QStringList staleFound;
    for (const QString &stale : staleFileNames) {
        if (QFileInfo::exists(stale)) {
            staleFound << QFileInfo(stale).fileName();
        }
    }
    if (!staleFound.isEmpty()) {
        outputSummary += "; removes " + staleFound.join(", ") + ", left from an earlier encode";
    }

    const bool dryRun = parser.isSet(dryRunOption);

    // Open the input file
    QFile inputFile(inputFileName);
    if (rawInput && !dryRun) {
        if (inputFileName == "-") {
            if (!inputFile.open(stdin, QFile::ReadOnly)) {
                qCritical("Cannot open stdin");
                return -1;
            }
        } else {
            if (!inputFile.open(QFile::ReadOnly)) {
                qCritical() << "Cannot open input file:" << inputFileName;
                return -1;
            }
        }
    }

    // Open the main output file
    QFile tbcFile(outputFileName);
    if (!dryRun && !tbcFile.open(QFile::WriteOnly)) {
        qCritical() << "Cannot open output file:" << outputFileName;
        return -1;
    }

    // Open the chroma output file, if specified
    QFile chromaFile(chromaFileName);
    if (!dryRun && chromaFileName != "" && !chromaFile.open(QFile::WriteOnly)) {
        qCritical() << "Cannot open chroma output file:" << chromaFileName;
        return -1;
    }

    // Set up the encoder
    QIODevice &input = rawInput ? static_cast<QIODevice &>(inputFile) : media.device();
    TbcMetaData metaData;
    std::unique_ptr<Encoder> encoder;
    if (system == NTSC) {
        encoder.reset(new NTSCEncoder(input, tbcFile, chromaFile, metaData, fieldOffset, isComponent, chromaMode, addSetup));
    } else {
        encoder.reset(new PALEncoder(input, tbcFile, chromaFile, metaData, fieldOffset, isComponent, scLocked));
    }
    if (rawInput) {
        media.planRaw(system);
    } else {
        media.plan(*encoder);
        encoder->setRaster(media.rasterTop(), media.rasterHeight());
        encoder->setWidescreen(media.isWidescreen());
    }

    // What will be written comes first (the window shows the dry run's
    // first lines without scrolling)
    qInfo().noquote() << outputSummary;
    if (dryRun) {
        if (rawInput) {
            qInfo().noquote() << "Source: raw" << (isComponent ? "YUV444P16" : "RGB48") << "frames,"
                              << (system == NTSC ? "NTSC 758x486" : "PAL 928x576");
        }
        media.printSummary();
        return 0;
    }

    // Timecode and captions for the VBI
    if (!media.readVbiSources()) {
        return -1;
    }
    encoder->setVbi(media.vitcEnabled() ? vitcLines : std::vector<qint32> {},
                    media.captionsEnabled() ? captionLine : -1,
                    [&media](qint32 frameNo, FrameVbi &vbi) { media.frameVbi(frameNo, vbi); });
    encoder->setThreads(threads);
    encoder->setExpectedFrames(media.expectedFrames());
    encoder->setFrameLimit(mediaOptions.maxFrames);
    media.printSummary();

    // Encode the data
    if (!rawInput && !media.start()) {
        return -1;
    }
    const bool encoded = encoder->encode();
    if (!rawInput && !media.finish(encoder->framesEncoded())) {
        return -1;
    }
    if (!encoded) {
        return -1;
    }

    // Write the metadata
    tbcFile.close();
    chromaFile.close();
    if (!metaData.write(metadataFileName)) {
        return -1;
    }
    for (const QString &stale : staleFileNames) {
        if (!QFileInfo::exists(stale)) {
            continue;
        }
        if (QFile::remove(stale)) {
            qInfo().noquote() << "Removed" << QDir::toNativeSeparators(stale) << "(left from an earlier encode to this TBC)";
        } else {
            qWarning().noquote() << "Could not remove" << QDir::toNativeSeparators(stale)
                                 << "(left from an earlier encode to this TBC): other tools may read it with the new one";
        }
    }
    QString written = QDir::toNativeSeparators(outputFileName);
    if (sVideo) {
        written += " and " + QDir::toNativeSeparators(chromaFileName);
    }
    qInfo().noquote() << "Wrote" << encoder->framesEncoded() << "frames to" << written
                      << "with metadata in" << QFileInfo(metadataFileName).fileName();

    // Read the VBI back into the metadata
    if (parser.isSet(processVbiOption)) {
        const QString processVbi = MediaInput::findTool("tbc-process-vbi");
        if (processVbi.isEmpty()) {
            qCritical() << "tbc-process-vbi not found";
            return -1;
        }
        qInfo() << "Running tbc-process-vbi...";
        QProcess process;
        process.setProcessChannelMode(QProcess::MergedChannels);
        process.start(processVbi, {"-n", "--input-metadata", metadataFileName, outputFileName});
        const bool processed = process.waitForStarted(-1) && process.waitForFinished(-1)
                               && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
        // Its progress lines (thousands in a long file) would bury the rest:
        // show its warnings and how it ended, or everything if it failed
        for (const QString &line : QString::fromUtf8(process.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QString text = line.trimmed();
            if (!text.contains(QStringLiteral("Processing field"))
                && (!processed || !text.startsWith(QStringLiteral("Info:")) || text.contains(QStringLiteral(" fields in ")))) {
                qInfo().noquote() << "tbc-process-vbi:"
                                  << (text.startsWith(QStringLiteral("Info: ")) ? text.mid(6) : text);
            }
        }
        if (!processed) {
            qCritical() << "tbc-process-vbi failed";
            return -1;
        }
    }

    // Quit with success
    return 0;
}

int main(int argc, char *argv[])
{
    // Set 'binary mode' for stdin and stdout on Windows
    setBinaryMode();

    // Install the local debug message handler
    setDebug(true);
    qInstallMessageHandler(debugOutputHandler);

    // GUI when launched bare or with --gui
    bool guiMode = (argc <= 1);
    for (int i = 1; i < argc; ++i) {
        if (QString::fromLocal8Bit(argv[i]) == QLatin1String("--gui")) {
            guiMode = true;
            break;
        }
    }

#if defined(Q_OS_WIN)
    // Started from Explorer (by double-clicking, or by dropping files on the
    // program), the console window belongs to this process alone. Files
    // dropped on it, and nothing else, open the GUI with them queued, and the
    // console window is closed.
    DWORD consoleProcesses[2];
    const bool ownConsole = GetConsoleProcessList(consoleProcesses, 2) == 1;
    if (ownConsole && !guiMode) {
        int wideCount = 0;
        LPWSTR *wideArguments = CommandLineToArgvW(GetCommandLineW(), &wideCount);
        bool onlyFiles = wideArguments != nullptr && wideCount > 1;
        for (int i = 1; onlyFiles && i < wideCount; ++i) {
            const QString argument = QString::fromWCharArray(wideArguments[i]);
            onlyFiles = !argument.startsWith('-') && QFileInfo(argument).isFile();
        }
        LocalFree(wideArguments);
        guiMode = onlyFiles;
    }
    if (guiMode && ownConsole) {
        FreeConsole();
    }
#endif

    return run(argc, argv, guiMode);
}

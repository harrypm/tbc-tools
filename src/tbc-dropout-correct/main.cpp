/************************************************************************

    main.cpp

    tbc-dropout-correct - Dropout correction for ld-decode
    Copyright (C) 2018-2025 Simon Inns
    Copyright (C) 2019-2020 Adam Sampson

    This file is part of tbc-tools.

    tbc-dropout-correct is free software: you can redistribute it and/or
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

#include "tbc/logging.h"
#include "cvbsfile.h"
#include "correctorpool.h"
namespace {
void appendMetadataCandidate(QStringList &candidates, const QString &candidate)
{
    if (candidate.isEmpty()) {
        return;
    }
    if (!candidates.contains(candidate)) {
        candidates << candidate;
    }
}

QStringList metadataCandidatesForInput(const QString &inputFilename)
{
    QStringList candidates;
    appendMetadataCandidate(candidates, inputFilename + QStringLiteral(".db"));
    appendMetadataCandidate(candidates, inputFilename + QStringLiteral(".json"));
    // A CVBS file (<name>.cvbs, see cvbsfile.h): its own <name>.meta, after tbc-tools' <name>.cvbs.db
    appendMetadataCandidate(candidates, CvbsFile::metaFileFor(inputFilename));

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

QString resolveDefaultMetadataFilename(const QString &inputFilename)
{
    const QStringList candidates = metadataCandidatesForInput(inputFilename);
    for (const QString &candidate : candidates) {
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    return candidates.isEmpty() ? (inputFilename + QStringLiteral(".db")) : candidates.first();
}
} // namespace

int main(int argc, char *argv[])
{
    // Set 'binary mode' for stdin and stdout on Windows
    setBinaryMode();

    // Install the local debug message handler
    setDebug(true);
    qInstallMessageHandler(debugOutputHandler);

    QCoreApplication a(argc, argv);

    // Set application name and version
    QCoreApplication::setApplicationName("tbc-dropout-correct");
    QCoreApplication::setApplicationVersion(QString("tbc-tools - Branch: %1 / Commit: %2").arg(APP_BRANCH, APP_COMMIT));
    QCoreApplication::setOrganizationDomain("domesday86.com");

    // Set up the command line parser ---------------------------------------------------------------------------------
    QCommandLineParser parser;
    parser.setApplicationDescription(
                "tbc-dropout-correct - Multi-source dropout correction for ld-decode\n"
                "\n"
                "(c)2018-2025 Simon Inns\n"
                "(C)2019-2020 Adam Sampson\n"
                "GPLv3 Open-Source - github: https://github.com/happycube/ld-decode");
    parser.addHelpOption();
    parser.addVersionOption();

    // Add the standard debug options --debug and --quiet
    addStandardDebugOptions(parser);

    // Option to specify a different metadata input file
    QCommandLineOption inputMetadataOption(QStringList() << "input-metadata",
                                       QCoreApplication::translate("main", "Specify the input metadata file for the first input file (default auto-detect .db/.json)"),
                                       QCoreApplication::translate("main", "filename"));
    parser.addOption(inputMetadataOption);
    QCommandLineOption inputJsonOption(QStringList() << "input-json",
                                       QCoreApplication::translate("main", "Specify the input metadata file for the first input file (legacy alias for --input-metadata)"),
                                       QCoreApplication::translate("main", "filename"));
    parser.addOption(inputJsonOption);

    // Option to specify a different metadata output file
    QCommandLineOption outputMetadataOption(QStringList() << "output-metadata",
                                        QCoreApplication::translate("main", "Specify the output metadata file (default output.db)"),
                                        QCoreApplication::translate("main", "filename"));
    parser.addOption(outputMetadataOption);
    QCommandLineOption outputJsonOption(QStringList() << "output-json",
                                        QCoreApplication::translate("main", "Specify the output metadata file (legacy alias for --output-metadata)"),
                                        QCoreApplication::translate("main", "filename"));
    parser.addOption(outputJsonOption);

    // Option to reverse the field order (-r)
    QCommandLineOption setReverseOption(QStringList() << "r" << "reverse",
                                       QCoreApplication::translate("main", "Reverse the field order to second/first (default first/second)"));
    parser.addOption(setReverseOption);

    // Option to select over correct mode (-o)
    QCommandLineOption setOverCorrectOption(QStringList() << "o" << "overcorrect",
                                       QCoreApplication::translate("main", "Over correct mode (use on heavily damaged single sources)"));
    parser.addOption(setOverCorrectOption);

    // Force intra-field correction only
    QCommandLineOption setIntrafieldOption(QStringList() << "i" << "intra",
                                       QCoreApplication::translate("main", "Force intrafield correction (default interfield)"));
    parser.addOption(setIntrafieldOption);

    QCommandLineOption chromaOnlyOption("chroma-only",
        QCoreApplication::translate("main", "Copy phase-matched samples directly for a separate chroma TBC"));
    parser.addOption(chromaOnlyOption);

    // Option to select the number of threads (-t)
    QCommandLineOption threadsOption(QStringList() << "t" << "threads",
                                        QCoreApplication::translate(
                                         "main", "Specify the number of concurrent threads (default is the number of logical CPUs)"),
                                        QCoreApplication::translate("main", "number"));
    parser.addOption(threadsOption);

    // Frame range (sequential frames), so a ranged export only corrects what it uses
    QCommandLineOption startFrameOption(QStringList() << "s" << "start",
                                        QCoreApplication::translate("main", "Specify the start frame number"),
                                        QCoreApplication::translate("main", "frame"));
    parser.addOption(startFrameOption);
    QCommandLineOption lengthOption(QStringList() << "l" << "length",
                                    QCoreApplication::translate("main", "Specify the number of frames to process"),
                                    QCoreApplication::translate("main", "frames"));
    parser.addOption(lengthOption);

    // Positional argument to specify input video file
    parser.addPositionalArgument("inputs", QCoreApplication::translate(
                                     "main", "Specify input TBC files (- as first source for piped input)"));

    // Positional argument to specify output video file
    parser.addPositionalArgument("output", QCoreApplication::translate(
                                     "main", "Specify output TBC file (omit or - for piped output)"));

    // Process the command line options and arguments given by the user -----------------------------------------------
    parser.process(a);

    // Standard logging options
    processStandardDebugOptions(parser);

    // Get the options from the parser
    bool reverse = parser.isSet(setReverseOption);
    bool intraField = parser.isSet(setIntrafieldOption);
    bool overCorrect = parser.isSet(setOverCorrectOption);

    // Get the arguments from the parser
    qint32 maxThreads = QThread::idealThreadCount();
    if (parser.isSet(threadsOption)) {
        maxThreads = parser.value(threadsOption).toInt();

        if (maxThreads < 1) {
            // Quit with error
            qCritical("Specified number of threads must be greater than zero");
            return -1;
        }
    }

    // Require source and target filenames
    QVector<QString> inputFilenames;
    QString outputFilename = "-";
    QStringList positionalArguments = parser.positionalArguments();
    qint32 totalNumberOfInputFiles = positionalArguments.count() - 1;

    // Ensure we don't have more than 32 sources
    if (totalNumberOfInputFiles > 32) {
        qCritical() << "A maximum of 32 input TBC files are supported";
        return -1;
    }

    // Get the input TBC sources
    if (positionalArguments.count() >= 2) {
        // Resize the input filenames vector according to the number of input files supplied
        inputFilenames.resize(totalNumberOfInputFiles);

        for (qint32 i = 0; i < positionalArguments.count() - 1; i++) {
            inputFilenames[i] = positionalArguments.at(i);
        }
    } else {
        // Quit with error
        qCritical("You must specify at least 1 input and 1 output TBC file");
        return -1;
    }

    // Get the output TBC (should be the last argument of the command line
    outputFilename = positionalArguments.at(positionalArguments.count() - 1);

    // Validate mutually exclusive metadata options
    if (parser.isSet(inputMetadataOption) && parser.isSet(inputJsonOption)) {
        qCritical("Specify only one of --input-metadata or --input-json");
        return -1;
    }
    if (parser.isSet(outputMetadataOption) && parser.isSet(outputJsonOption)) {
        qCritical("Specify only one of --output-metadata or --output-json");
        return -1;
    }

    // If the first input filename is "-" (piped input) - verify a metadata file has been specified
    if (inputFilenames[0] == "-" && !parser.isSet(inputMetadataOption) && !parser.isSet(inputJsonOption)) {
        // Quit with error
        qCritical("With piped input, you must also specify the input metadata file with --input-metadata or --input-json");
        return -1;
    }

    // If the output filename is "-" (piped output) - verify a metadata file has been specified
    if (outputFilename == "-" && !parser.isSet(outputMetadataOption) && !parser.isSet(outputJsonOption)) {
        // Quit with error
        qCritical("With piped output, you must also specify the output metadata file with --output-metadata or --output-json");
        return -1;
    }

    // Check that none of the input filenames are used as the output file
    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) {
        if (inputFilenames[i] == outputFilename) {
            // Quit with error
            qCritical("Input and output files cannot have the same filenames");
            return -1;
        }
    }

    // Check that none of the input filenames are repeated
    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) {
        for (qint32 j = 0; j < totalNumberOfInputFiles; j++) {
            if (i != j) {
                if (inputFilenames[i] == inputFilenames[j]) {
                    // Quit with error
                    qCritical("Each input file should only be specified once - some filenames were repeated");
                    return -1;
                }
            }
        }
    }

    // Check that the output file does not already exist
    if (outputFilename != "-") {
        QFileInfo outputFileInfo(outputFilename);
        if (outputFileInfo.exists()) {
            // Quit with error
            qCritical("Specified output file already exists - will not overwrite");
            return -1;
        }
    }

    // Metadata filename for output TBC
    QString outputMetadataFilename = outputFilename + ".db";
    if (parser.isSet(outputMetadataOption)) {
        outputMetadataFilename = parser.value(outputMetadataOption);
    } else if (parser.isSet(outputJsonOption)) {
        outputMetadataFilename = parser.value(outputJsonOption);
    }

    // Prepare for DOC process ----------------------------------------------------------------------------------------

    qInfo() << "Starting preparation for dropout correction processes...";
    // Open the source video metadata
    tbcDebugStream() << "main(): Opening source video metadata files..";
    QVector<TbcMetaData *> metaData;
    metaData.resize(totalNumberOfInputFiles);
    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) {
        // Create an object for the source video
        metaData[i] = new TbcMetaData;
    }

    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) {
        // Work out the metadata filename
        QString metadataFilename = resolveDefaultMetadataFilename(inputFilenames[i]);
        if (i == 0) {
            if (parser.isSet(inputMetadataOption)) {
                metadataFilename = parser.value(inputMetadataOption);
            } else if (parser.isSet(inputJsonOption)) {
                metadataFilename = parser.value(inputJsonOption);
            }
        }
        qInfo().nospace().noquote() << "Reading input #" << i << " metadata from " << metadataFilename;

        // Open it
        if (!metaData[i]->read(metadataFilename)) {
            qCritical() << "Unable to open TBC metadata file - cannot continue";
            return -1;
        }
    }

    // Reverse field order if required
    if (reverse) {
        qInfo() << "Expected field order is reversed to second field/first field";
        for (qint32 i = 0; i < totalNumberOfInputFiles; i++)
            metaData[i]->setIsFirstFieldFirst(false);
    }

    // Intrafield only correction if required
    if (intraField) {
        qInfo() << "Using intra-field correction only - dropouts will only be corrected within the affected field";
    }

    // Overcorrection if required
    if (overCorrect) {
        qInfo() << "Using over correction mode - dropout lengths will be extended to compensate for slow ramping start and end points";
    }

    // Show and open input source TBC files
    tbcDebugStream() << "main(): Opening source video files...";
    QVector<SourceVideo *> sourceVideos;
    sourceVideos.resize(totalNumberOfInputFiles);
    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) {
        // Create an object for the source video
        sourceVideos[i] = new SourceVideo;
    }

    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) {
        TbcMetaData::VideoParameters videoParameters = metaData[i]->getVideoParameters();

        qInfo().nospace() << "Opening input #" << i << ": " << videoParameters.fieldWidth << "x" << videoParameters.fieldHeight <<
                    " - input filename is " << inputFilenames[i];

        // Open the source TBC
        if (!sourceVideos[i]->open(inputFilenames[i], videoParameters.fieldWidth * videoParameters.fieldHeight)) {
            // Could not open source video file
            qInfo() << "Unable to open input source" << i;
            qInfo() << "Please verify that the specified source video files exist with the correct file permissions";
            return 1;
        }
        // A single source is read straight through: read it in shared-disk blocks
        if (totalNumberOfInputFiles == 1) sourceVideos[i]->setChunkedReads(true);

        // Verify TBC and metadata input fields match
        if (sourceVideos[i]->getNumberOfAvailableFields() != metaData[i]->getNumberOfFields()) {
            qInfo() << "Warning: TBC file contains" << sourceVideos[i]->getNumberOfAvailableFields() <<
                       "fields but the metadata indicates" << metaData[i]->getNumberOfFields() <<
                       "fields - some fields will be ignored";
            qInfo() << "Update your copy of ld-decode and try again, this shouldn't happen unless the metadata has been corrupted";
        }

        // Additional checks when using multiple input sources
        if (totalNumberOfInputFiles > 1) {
            // Ensure source video has VBI data
            if (!metaData[i]->getFieldVbi(1).inUse) {
                qInfo() << "Source video" << i << "does not appear to have valid VBI data in the metadata.";
                qInfo() << "Please try running tbc-process-vbi on the source video and then try again";
                return 1;
            }

            // Ensure that the video source standard matches the primary source
            if (metaData[0]->getVideoParameters().system != videoParameters.system) {
                qInfo() << "All additional input sources must have the same video system as the initial source!";
                return 1;
            }

            if (!videoParameters.isMapped) {
                qInfo() << "Source video" << i << "has not been mapped - run ld-discmap on all source videos and try again";
                qInfo() << "Multi-source dropout correction relies on accurate VBI frame numbering to match source frames together";
                return 1;
            }
        }
    }

    // Perform the DOC process ----------------------------------------------------------------------------------------
    qInfo() << "Initial source checks are ok and sources are loaded";
    qint32 result = 0;
    CorrectorPool correctorPool(outputFilename, outputMetadataFilename, maxThreads,
                                metaData, sourceVideos,
                                reverse, intraField, overCorrect, parser.isSet(chromaOnlyOption));
    correctorPool.setFrameRange(parser.isSet(startFrameOption) ? parser.value(startFrameOption).toInt() : 1,
                                parser.isSet(lengthOption) ? parser.value(lengthOption).toInt() : -1);
    if (!correctorPool.process()) result = 1;

    // Report on the result of the correction process
    if (totalNumberOfInputFiles > 1) {
        // Multisource correction report
        qInfo() << "Multi-source correction from" << totalNumberOfInputFiles << "sources:";
        qInfo() << "   Concealments (same source):" << correctorPool.getSameSourceConcealmentTotal();
        qInfo() << "  Concealments (multi-source):" << correctorPool.getMultiSourceConcealmentTotal();
        qInfo() << "   Corrections (multi-source):" << correctorPool.getMultiSourceCorrectionTotal();
        qInfo() << "                        Total:" << correctorPool.getSameSourceConcealmentTotal() +
                   correctorPool.getMultiSourceConcealmentTotal() +
                   correctorPool.getMultiSourceCorrectionTotal();
    } else {
        // Single source correction report
        qInfo() << "Single source correction:";
        qInfo() << "  Total concealments:" << correctorPool.getSameSourceConcealmentTotal() +
                   correctorPool.getMultiSourceConcealmentTotal() +
                   correctorPool.getMultiSourceCorrectionTotal();
    }

    // Close open source video files
    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) sourceVideos[i]->close();

    // Remove metadata objects
    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) delete metaData[i];

    // Remove source video objects
    for (qint32 i = 0; i < totalNumberOfInputFiles; i++) delete sourceVideos[i];

    // Quit
    return result;
}

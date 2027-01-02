/******************************************************************************
 * cvbsfile.h
 * tbc-tools TBC library
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2027 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#ifndef CVBSFILE_H
#define CVBSFILE_H

#include <QString>
#include <QVector>

#include "dropouts.h"
#include "tbcmetadata.h"

// A CVBS file, as ld-decode 8.0 writes by default (CVBS file format
// specification, metadata schema user_version 11-12): <base>.cvbs holds whole
// 4fSC composite frames back to back (16-bit little-endian words, no headers)
// and <base>.meta is an SQLite file whose cvbs_file row gives the video
// standard, the sample encoding and the number of frames. Optional sidecars:
// <base>.dropouts.meta (dropout runs per frame), <base>_audio_N.wav, <base>.efm.
//
// tbc-tools reads it as a TBC: every frame is split into its two fields of
// whole lines taken straight from the samples (nothing is resampled):
//   NTSC: 910 samples per line; the first field is frame lines 0-262, the
//         second starts at frame line 263. Each field starts two samples
//         before its first line: CVBS lines start at 0H, an ld-decode TBC's
//         two samples earlier, and tbc-tools' NTSC comb filter takes the
//         subcarrier phase from the sample position as in a TBC (two samples
//         are half a subcarrier cycle). The fields are then the TBC's fields
//         sample for sample.
//   PAL:  the 4fSC lattice has 1135.0064 samples per line (709,379 per frame),
//         so lines are taken as 1135-sample runs from the start of the frame
//         and the second field starts at frame line 313 two samples later.
//         Both fields then line up with each other; 0H moves right by up to
//         two samples down each field. This is how decode-orc reads the files.
//         (The PAL decoders find the subcarrier phase from the burst.)
// A field is fieldHeight() lines long (313 PAL, 263 NTSC, as in a TBC), so the
// second field's last line runs on into the next frame. Samples before the
// first frame or after the last one read as blanking.
class CvbsFile
{
public:
    enum class Encoding { U10, U16 };

    // <base>.cvbs
    static bool isCvbsFile(const QString &fileName);
    // <base>.meta (the decoder's CVBS metadata, never written by tbc-tools)
    static bool isCvbsMetaFile(const QString &fileName);
    // <base>.meta for <base>.cvbs (empty when fileName is not a .cvbs)
    static QString metaFileFor(const QString &cvbsFileName);
    // Where tbc-tools keeps its own metadata for <base>.cvbs: <base>.cvbs.db
    static QString tbcMetadataFileFor(const QString &cvbsFileName);

    // Read and check <base>.meta and the size of <base>.cvbs. Returns false,
    // with the reason in |error|, if tbc-tools cannot read the file.
    bool open(const QString &metaFileName, QString &error);

    // The dropouts of <base>.dropouts.meta as TBC field dropouts, one entry
    // per field. No sidecar gives empty entries; false means it was unreadable.
    bool readDropouts(QVector<DropOuts> &fieldDropOuts, QString &error) const;

    qint32 frameSamples() const;
    qint32 fieldWidth() const;
    qint32 fieldHeight() const;
    // First sample (word index in the .cvbs) of a field; fieldIndex from 0.
    // Negative for the first NTSC field (see above).
    qint64 fieldStart(qint32 fieldIndex) const;
    // 16-bit TBC levels of the standard (black follows the file's black_level)
    qint32 white16bIre() const;
    qint32 black16bIre() const;
    qint32 blanking16bIre() const;

    // Set by open()
    QString cvbsFileName;
    QString metaFileName;
    qint32 userVersion = -1;
    VideoSystem system = PAL;
    Encoding encoding = Encoding::U16;
    QString encodingName;
    QString signalState;
    bool isLocked = false;          // STANDARD_STABLE_LOCKED
    bool isContinuous = true;       // sequence_continuous
    qint32 frames = 0;
    qint32 blackLevel = -1;         // black_level (10-bit), -1 when the standard's
    QString decoder;
    QString gitBranch;
    QString gitCommit;
    QString captureNotes;
};

#endif // CVBSFILE_H

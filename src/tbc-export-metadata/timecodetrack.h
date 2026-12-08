/******************************************************************************
 * timecodetrack.h
 * tbc-export-metadata - Export ld-decode metadata into other formats
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#ifndef TIMECODETRACK_H
#define TIMECODETRACK_H

#include <QPair>
#include <QString>
#include <QVector>

#include "tbcmetadata.h"

/*!
    Write the timecode track rebuilt from VITC (TimecodeStream) as a QuickTime
    file that holds nothing but a timecode ('tmcd') track.

    The track has one sample per unbroken run of timecode, each lasting as long
    as its run, so a break in the timecode on the tape is a break in the track
    at the same frame. FFmpeg copies the track into a MOV export as it is
    (-map N:d -c:d copy), except for the drop-frame flag of its sample
    description, which tbc-video-export puts back.

    No file is written, and an existing one is removed, when the frames have no
    timecode.

    @param ranges The frames the track covers: first and last frame (1-based,
    inclusive) of each stretch, joined in the order given, as an export that
    cuts frames out joins what it keeps. The track breaks where two stretches
    meet unless the timecode runs on across the join. Empty for the whole TBC.

    Returns true on success, false on failure.
*/
bool writeTimecodeMov(const TbcMetaData &metaData,
                      const QString &fileName,
                      const QVector<QPair<qint32, qint32>> &ranges = {});

/*!
    Write the same track as SubRip text: one cue per frame, shown for exactly
    that frame, holding the frame's timecode (HH:MM:SS:FF, or HH:MM:SS;FF for
    drop-frame). Matroska has no timecode track type, so this is what carries
    the per-frame timecode in an MKV export.

    No file is written, and an existing one is removed, when the frames have no
    timecode. The parameters are those of writeTimecodeMov.
*/
bool writeTimecodeSrt(const TbcMetaData &metaData,
                      const QString &fileName,
                      const QVector<QPair<qint32, qint32>> &ranges = {});

#endif // TIMECODETRACK_H

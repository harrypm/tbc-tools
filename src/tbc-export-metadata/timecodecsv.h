/******************************************************************************
 * timecodecsv.h
 * tbc-export-metadata - Export ld-decode metadata into other formats
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#ifndef TIMECODECSV_H
#define TIMECODECSV_H

#include <QString>
#include <QtGlobal>

#include "tbcmetadata.h"

/*!
    Write the capture's timecode track, one row per frame, as CSV.

    The track is rebuilt from the VITC of both fields of every frame
    (TimecodeStream): misreads are dropped, unread frames are counted on from
    their neighbours, and each break in the count starts a new run.

    Columns:
      - frame:    1-based frame number in the TBC
      - timecode: HH:MM:SS:FF, or HH:MM:SS;FF for drop-frame; empty if unknown
      - source:   vitc (read from this frame), filled (counted on), or none
      - run:      1-based number of the unbroken stretch the frame belongs to
      - userBits: the eight VITC binary groups as hex, group 1 last; only for
                  frames that were read

    @param startFrameOneBased Optional 1-based first frame; < 1 for the start.
    @param lengthFrames Optional number of frames; < 1 for the rest of the TBC.

    Returns true on success, false on failure.
*/
bool writeTimecodeCsv(const TbcMetaData &metaData,
                      const QString &fileName,
                      qint32 startFrameOneBased = -1,
                      qint32 lengthFrames = -1);

#endif // TIMECODECSV_H

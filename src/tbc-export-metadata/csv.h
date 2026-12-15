/************************************************************************

    csv.h

    tbc-export-metadata - Export JSON metadata into other formats
    Copyright (C) 2018-2019 Simon Inns

    This file is part of tbc-tools.

    tbc-export-metadata is free software: you can redistribute it and/or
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

#ifndef CSV_H
#define CSV_H

#include <QString>

#include "tbcmetadata.h"

/*!
    Write the per-field VITS metrics as a CSV file.

    Returns true on success, false on failure.
*/
bool writeVitsCsv(TbcMetaData &metaData, const QString &fileName);

/*!
    Write the per-frame VBI information as a CSV file.

    Returns true on success, false on failure.
*/
bool writeVbiCsv(TbcMetaData &metaData, const QString &fileName);

struct UserMarker
{
    qint32 frame = -1;
    QString comment;
};

/*!
    The user's markers in frame order: the list in UserMarkersJson and the
    older single marker. Frames are clamped to totalFrames when it is known.
*/
QVector<UserMarker> userMarkersFromVideoParameters(const TbcMetaData::VideoParameters &videoParameters,
                                                   qint32 totalFrames);

/*!
    Write user markers as a CSV log file.

    Returns true on success, false on failure.
*/
bool writeUserMarkersCsv(TbcMetaData &metaData, const QString &fileName);

/*!
    Write user markers as a plain text log file.

    Returns true on success, false on failure.
*/
bool writeUserMarkersTxt(TbcMetaData &metaData, const QString &fileName);

#endif

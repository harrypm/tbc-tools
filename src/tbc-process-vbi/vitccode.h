/************************************************************************

    vitccode.h

    tbc-process-vbi - VBI and IEC NTSC specific processor for ld-decode
    Copyright (C) 2022 Adam Sampson

    This file is part of tbc-tools.

    tbc-process-vbi is free software: you can redistribute it and/or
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

#ifndef VITCCODE_H
#define VITCCODE_H

#include "sourcevideo.h"
#include "tbcmetadata.h"

#include <vector>

class VitcCode
{
public:
    bool decodeLine(const SourceVideo::Data &lineData,
                    const TbcMetaData::VideoParameters& videoParameters,
                    TbcMetaData::Field& fieldMetadata);

    // A second reading for lines decodeLine cannot decode: a weak or lifted
    // signal, noise, or a glitch ahead of the first bit.
    bool decodeDegradedLine(const SourceVideo::Data &lineData,
                            const TbcMetaData::VideoParameters& videoParameters,
                            TbcMetaData::Field& fieldMetadata);

    // Read one field's VITC from its candidate lines (see getLineNumbers), in
    // order of preference: decodeLine on each, then decodeDegradedLine.
    bool decodeLines(const std::vector<SourceVideo::Data> &lines,
                     const TbcMetaData::VideoParameters& videoParameters,
                     TbcMetaData::Field& fieldMetadata);

    std::vector<qint32> getLineNumbers(const TbcMetaData::VideoParameters& videoParameters);
};

#endif // VITCCODE_H

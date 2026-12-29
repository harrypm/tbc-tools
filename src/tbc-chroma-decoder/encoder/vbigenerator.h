/************************************************************************

    vbigenerator.h

    tbc-chroma-encoder - Composite video encoder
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

#ifndef VBIGENERATOR_H
#define VBIGENERATOR_H

#include <QtGlobal>
#include <array>
#include <vector>

#include "tbcmetadata.h"

// VBI data line waveforms for the encoder. Lines are in units of the
// blanking-to-white range (0.0 is blanking, 1.0 is 100 IRE / 700 mV), and
// zeroH is the time of 0H in seconds from the line's first sample.
namespace VbiGenerator {

// The VITC data (TbcMetaData::Vitc layout, decoded by VitcDecoder) for a
// timecode. 525-line systems count 30 frames and may drop frames; 625-line
// systems count 25. Colour frame, binary group flags and binary groups are 0.
std::array<qint32, 8> vitcData(qint32 hours, qint32 minutes, qint32 seconds, qint32 frames,
                               bool dropFrame, VideoSystem system);

// Add a VITC codeword for vitcData to a line, with the field mark set on the
// second field [ITU-R BR.780-2 section 6]
void addVitc(std::vector<double> &line, const std::array<qint32, 8> &vitcData, bool secondField,
             double sampleRate, double zeroH, VideoSystem system);

// Add a CTA-608 line (clock run-in, start bits and two bytes as given,
// parity included) to a line [ANSI/CTA-608-E Table 2]
void addCc608(std::vector<double> &line, quint8 byte0, quint8 byte1,
              double sampleRate, double zeroH, VideoSystem system);

}

#endif

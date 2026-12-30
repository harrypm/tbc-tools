/************************************************************************

    chromadeflicker.h

    tbc-chroma-decoder - Colourisation filter for ld-decode

    Chroma deflicker: some tapes (N-Linha recordings in particular) come back
    with the picture chroma rotated by a fixed amount that depends on where the
    field sits in the colour field sequence, so the hue flickers from frame to
    frame. This measures that rotation for each field phase and turns it back,
    on the active picture only (the burst is left alone, since the decoders take
    their phase reference from it).

    This file is part of tbc-tools.

    tbc-tools is free software: you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation, either version 3 of the
    License, or (at your option) any later version.

************************************************************************/

#ifndef CHROMADEFLICKER_H
#define CHROMADEFLICKER_H

#include <QVector>
#include <complex>
#include <map>
#include <vector>

#include "sourcevideo.h"
#include "tbcmetadata.h"

namespace ChromaDeflicker {

// Hue error (degrees) of each field phase, indexed by fieldPhaseID; empty when it cannot be
// measured (not 4fsc, no fields, no colour). Reads up to maxPairs pairs of fields spread over the source.
QVector<double> measure(SourceVideo &video, const TbcMetaData &metaData, qint32 maxPairs = 200);

// Rotates the chroma of the active picture of each line of one field by degrees[line] and, on a
// chroma-only TBC, scales it by gains[line]
void rotateField(SourceVideo::Data &field, const TbcMetaData::VideoParameters &videoParameters,
                 const std::vector<double> &degrees, const std::vector<double> &gains);

// Correction for a field: minus its measured error (0 if unknown)
double correctionFor(const QVector<double> &errors, qint32 fieldPhaseID);

// Burst-referenced chroma of one field on a coarse grid (lines x blocks)
struct Grid {
    qint32 lines = 0, blocks = 0;
    qint32 firstLine = 0;   // field line of the first grid row
    std::vector<std::complex<double>> c;
};

// Some tapes also turn the hue and pump the chroma level of each field on its own, and in bands
// down the field: this measures each band of each field against its neighbours of the same parity
// (f-8 .. f+8), on top of the per-phase errors. Keeps the fields it measured for the next calls,
// so decoding in order reads each once.
class FieldStabiliser {
public:
    // Correction for each line of field fieldNumber (1-based): hue in degrees (the per-phase one
    // plus its own) and chroma gain
    void correction(SourceVideo &video, const TbcMetaData &metaData, const QVector<double> &phaseErrors,
                    qint32 fieldNumber, std::vector<double> &degrees, std::vector<double> &gains);

private:
    const Grid &grid(SourceVideo &video, const TbcMetaData::VideoParameters &vp, qint32 fieldNumber);
    std::map<qint32, Grid> cache;
};

} // namespace ChromaDeflicker

#endif // CHROMADEFLICKER_H

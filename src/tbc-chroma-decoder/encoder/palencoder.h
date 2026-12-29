/************************************************************************

    palencoder.h

    tbc-chroma-encoder - Composite video encoder
    Copyright (C) 2019-2022 Adam Sampson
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

#ifndef PALENCODER_H
#define PALENCODER_H

#include <QFile>
#include <vector>

#include "tbcmetadata.h"

#include "encoder.h"

class PALEncoder : public Encoder
{
public:
    PALEncoder(QIODevice &input, QFile &tbcFile, QFile &chromaFile, TbcMetaData &metaData,
               int fieldOffset, bool isComponent, bool scLocked);

private:
    void getFieldMetadata(qint32 fieldNo, TbcMetaData::Field &fieldData) override;
    double lineZeroH(qint32 fieldNo, qint32 frameLine) const override;
    void encodeLine(qint32 fieldNo, qint32 frameLine, const quint16 *inputData, bool vbiLine,
                    std::vector<double> &outputC, std::vector<double> &outputVBS) const override;

    // Complete lines since the start of the 8-field sequence
    qint32 previousLines(qint32 fieldNo, qint32 frameLine) const;

    bool scLocked;
};

#endif

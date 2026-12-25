/************************************************************************

    vbilinedecoder.cpp

    tbc-process-vbi - VBI and IEC NTSC specific processor for ld-decode
    Copyright (C) 2018-2019 Simon Inns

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

#include "vbilinedecoder.h"
#include "biphasecode.h"
#include "decoderpool.h"
#include "vbi/cc608_slicer.h"
#include "fmcode.h"
#include "videoid.h"
#include "vitccode.h"
#include "whiteflag.h"
#include "tbc/logging.h"

VbiLineDecoder::VbiLineDecoder(QAtomicInt& _abort, DecoderPool& _decoderPool, QObject *parent)
    : QThread(parent), abort(_abort), decoderPool(_decoderPool)
{

}

// Thread main processing method
void VbiLineDecoder::run()
{
    qint32 fieldNumber;

    // Input data buffers
    SourceVideo::Data sourceFieldData;
    TbcMetaData::Field fieldMetadata;
    TbcMetaData::VideoParameters videoParameters;

    // Which VBI types to decode this run (constant across all fields)
    const VbiProcessingOptions options = decoderPool.options();

    while (!abort) {
        // Get the next field to process from the input file
        if (!decoderPool.getInputField(fieldNumber, sourceFieldData, fieldMetadata, videoParameters)) {
            // No more input fields -- exit
            break;
        }

        // Show progress (for every 1000th field)
        if (fieldNumber % 1000 == 0) {
            qInfo() << "Processing field" << fieldNumber;
        }

        if (fieldMetadata.isFirstField) tbcDebugStream() << "VbiLineDecoder::process(): Getting metadata for field" << fieldNumber << "(first)";
        else tbcDebugStream() << "VbiLineDecoder::process(): Getting metadata for field" << fieldNumber << "(second)";

        // Get the 24-bit biphase-coded data from field lines 16-18
        if (options.vbiCore) {
            BiphaseCode biphaseCode;
            biphaseCode.decodeLines(getFieldLine(sourceFieldData, 16, videoParameters),
                                    getFieldLine(sourceFieldData, 17, videoParameters),
                                    getFieldLine(sourceFieldData, 18, videoParameters),
                                    videoParameters, fieldMetadata);
        }

        // Process NTSC specific data if source type is NTSC (and not disabled by the processing options)
        if (options.ntsc && videoParameters.system == NTSC) {
            // Get the 40-bit FM coded data from field line 10
            FmCode fmCode;
            fmCode.decodeLine(getFieldLine(sourceFieldData, 10, videoParameters), videoParameters, fieldMetadata);

            // Get the white flag from field line 11
            WhiteFlag whiteFlag;
            whiteFlag.decodeLine(getFieldLine(sourceFieldData, 11, videoParameters), videoParameters, fieldMetadata);

            // Get IEC 61880 data from field line 20
            VideoID videoID;
            videoID.decodeLine(getFieldLine(sourceFieldData, 20, videoParameters), videoParameters, fieldMetadata);

            fieldMetadata.ntsc.inUse = true;
        }

        // Get VITC data from whichever of the possible lines carries a valid one
        if (options.vitc) {
            VitcCode vitcCode;
            std::vector<SourceVideo::Data> vitcLines;
            for (qint32 lineNumber: vitcCode.getLineNumbers(videoParameters)) {
                vitcLines.push_back(getFieldLine(sourceFieldData, lineNumber, videoParameters));
            }
            vitcCode.decodeLines(vitcLines, videoParameters, fieldMetadata);
        }

        // Get Closed Caption (CTA-608) data from line 21 (525-line) or 22 (625-line)
        if (options.closedCaptions) {
            const bool is625 = videoParameters.system == PAL || videoParameters.system == SECAM || videoParameters.system == MESECAM;
            const SourceVideo::Data ccLine = getFieldLine(sourceFieldData, is625 ? 22 : 21, videoParameters);
            const tbc::vbi::Cc608LineSlice cc = tbc::vbi::slice_cc608_line(
                ccLine.constData(), static_cast<size_t>(ccLine.size()), videoParameters.fieldWidth,
                videoParameters.black16bIre, videoParameters.white16bIre,
                static_cast<size_t>(qMax(0, videoParameters.colourBurstEnd)), 0);
            fieldMetadata.closedCaption.data0 = cc.data[0];
            fieldMetadata.closedCaption.data1 = cc.data[1];
            fieldMetadata.closedCaption.inUse = cc.found && (cc.data[0] != -1 || cc.data[1] != -1);
            if (cc.found) {
                tbcDebugStream().nospace() << "VbiLineDecoder: CC start " << cc.startBitPosition
                                           << " run-in " << cc.runInAmplitudeIre << " IRE coherence " << cc.runInCoherence
                                           << " bytes " << cc.data[0] << (cc.repaired[0] ? "(repaired)" : "")
                                           << " " << cc.data[1] << (cc.repaired[1] ? "(repaired)" : "");
            }
        }

        // Write the result to the output metadata
        if (!decoderPool.setOutputField(fieldNumber, fieldMetadata)) {
            abort = true;
            break;
        }
    }
}

// Private method to get a single scanline of greyscale data
SourceVideo::Data VbiLineDecoder::getFieldLine(const SourceVideo::Data &sourceField, qint32 fieldLine,
                                               const TbcMetaData::VideoParameters& videoParameters)
{
    // Range-check the field line
    if (fieldLine < startFieldLine || fieldLine > endFieldLine) {
        qWarning() << "Cannot generate field-line data, line number is out of bounds! Scan line =" << fieldLine;
        return SourceVideo::Data();
    }

    qint32 startPointer = (fieldLine - startFieldLine) * videoParameters.fieldWidth;
    return sourceField.mid(startPointer, videoParameters.fieldWidth);
}

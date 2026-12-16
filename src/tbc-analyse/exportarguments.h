#ifndef EXPORTARGUMENTS_H
#define EXPORTARGUMENTS_H

#include <QString>

namespace ExportArguments {
bool shouldDisableDropoutCorrection(const QString &dropoutMode, int startFrameOneBased,
                                    bool reverseFieldOrder = false);
bool isDefaultActiveAreaFraming(const QString &resolutionMode, bool hasAnyVerticalLineAdjustment);
QString sanitizeOutputBasePath(const QString &path);

// Default VBI line range (1-based field lines, inclusive) for the native VBI
// luma export. Line 6 start matches tbc-process-vbi's VBI window
// (vbilinedecoder.h); 525-line systems end on the closed-caption line 21,
// 625-line systems end on the teletext/CC line 22 - the last line before the
// active picture in both standards.
void defaultVbiLineRange(bool is625LineSystem, int *firstLine, int *lastLine);

// Clamp/normalise a requested VBI line range to a field of fieldHeight lines
// (bounds each end to 1..fieldHeight, swaps an inverted pair). Returns false
// when no usable range exists (fieldHeight < 1).
bool clampVbiLineRange(int *firstLine, int *lastLine, int fieldHeight);
}

#endif // EXPORTARGUMENTS_H

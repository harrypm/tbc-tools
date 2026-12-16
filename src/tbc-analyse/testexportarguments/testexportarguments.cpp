/************************************************************************

    testexportarguments.cpp

    Unit tests for export argument helpers
    Copyright (C) 2026 Simon Inns

    This file is part of tbc-tools.

    tbc-tools is free software: you can redistribute it and/or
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

// The checks below are assert()s: keep them in Release builds (-DNDEBUG),
// where they would otherwise compile to nothing and the test always pass.
#undef NDEBUG

#include <cassert>
#include <iostream>
#include <QDir>
#include <QFileInfo>

#include "exportarguments.h"

using std::cerr;

void testDropoutDisablePolicy()
{
    cerr << "Testing ExportArguments::shouldDisableDropoutCorrection\n";

    // Non-disabled modes should remain enabled regardless of range start.
    assert(!ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("basic"), 1));
    assert(!ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("basic"), 250));
    assert(!ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("heavy"), 1));
    assert(!ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("heavy"), 250));

    // Disabled mode must always disable dropout correction.
    assert(ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("disabled"), 1));
    assert(ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("disabled"), 250));

    // Reverse field order must always disable dropout correction (--reverse
    // requires --no-dropout-correct), regardless of the dropout mode.
    assert(ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("basic"), 1, true));
    assert(ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("heavy"), 250, true));
    assert(ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("disabled"), 1, true));
    assert(!ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("basic"), 1, false));
    assert(!ExportArguments::shouldDisableDropoutCorrection(QStringLiteral("heavy"), 250, false));
}
void testDefaultActiveAreaFramingPolicy()
{
    cerr << "Testing ExportArguments::isDefaultActiveAreaFraming\n";

    assert(ExportArguments::isDefaultActiveAreaFraming(QStringLiteral("active_area"), false));
    assert(!ExportArguments::isDefaultActiveAreaFraming(QStringLiteral("active_area"), true));
    assert(!ExportArguments::isDefaultActiveAreaFraming(QStringLiteral("active_vbi"), false));
    assert(!ExportArguments::isDefaultActiveAreaFraming(QStringLiteral("user_defined"), false));
}

void testSanitizeOutputBasePath()
{
    cerr << "Testing ExportArguments::sanitizeOutputBasePath\n";

    const QString tempDir = QDir::tempPath();
    const QString mkvPath = QDir(tempDir).filePath(QStringLiteral("capture.side_a.mkv"));
    const QString preservedPath = QDir(tempDir).filePath(QStringLiteral("capture.side_a.final"));
    const QString mp4Path = QDir(tempDir).filePath(QStringLiteral("capture.side_a.MP4"));
    const QString hiddenLikePath = QDir(tempDir).filePath(QStringLiteral(".capture"));

    const QString sanitizedMkvPath = ExportArguments::sanitizeOutputBasePath(mkvPath);
    const QString sanitizedPreservedPath = ExportArguments::sanitizeOutputBasePath(preservedPath);
    const QString sanitizedMp4Path = ExportArguments::sanitizeOutputBasePath(mp4Path);
    const QString sanitizedHiddenPath = ExportArguments::sanitizeOutputBasePath(hiddenLikePath);

    assert(QFileInfo(sanitizedMkvPath).fileName() == QStringLiteral("capture.side_a"));
    assert(QFileInfo(sanitizedPreservedPath).fileName() == QStringLiteral("capture.side_a.final"));
    assert(QFileInfo(sanitizedMp4Path).fileName() == QStringLiteral("capture.side_a"));
    assert(QFileInfo(sanitizedHiddenPath).fileName() == QStringLiteral(".capture"));
}

void testDefaultVbiLineRange()
{
    cerr << "Testing ExportArguments::defaultVbiLineRange\n";

    int first = 0, last = 0;

    // 525-line systems (NTSC/PAL-M): 6-21, ending on the closed-caption line.
    ExportArguments::defaultVbiLineRange(false, &first, &last);
    assert(first == 6 && last == 21);

    // 625-line systems (PAL/SECAM/MESECAM): 6-22, ending on the teletext/CC line.
    ExportArguments::defaultVbiLineRange(true, &first, &last);
    assert(first == 6 && last == 22);

    // Null outputs must not crash.
    ExportArguments::defaultVbiLineRange(true, nullptr, nullptr);
}

void testClampVbiLineRange()
{
    cerr << "Testing ExportArguments::clampVbiLineRange\n";

    int first = 0, last = 0;

    // An in-range pair is untouched.
    first = 9; last = 24;
    assert(ExportArguments::clampVbiLineRange(&first, &last, 263));
    assert(first == 9 && last == 24);

    // Out-of-range ends are pulled into the field.
    first = 0; last = 300;
    assert(ExportArguments::clampVbiLineRange(&first, &last, 263));
    assert(first == 1 && last == 263);

    // An inverted pair is normalised, not rejected.
    first = 22; last = 10;
    assert(ExportArguments::clampVbiLineRange(&first, &last, 313));
    assert(first == 10 && last == 22);

    // No usable field height.
    first = 6; last = 22;
    assert(!ExportArguments::clampVbiLineRange(&first, &last, 0));
    assert(!ExportArguments::clampVbiLineRange(&first, &last, -1));
}

int main()
{
    testDropoutDisablePolicy();
    testDefaultActiveAreaFramingPolicy();
    testSanitizeOutputBasePath();
    testDefaultVbiLineRange();
    testClampVbiLineRange();
    return 0;
}

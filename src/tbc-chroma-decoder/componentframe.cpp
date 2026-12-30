/************************************************************************

    componentframe.cpp

    tbc-chroma-decoder - Colourisation filter for ld-decode
    Copyright (C) 2021 Adam Sampson

    This file is part of tbc-tools.

    tbc-chroma-decoder is free software: you can redistribute it and/or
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

#include <algorithm>
#include <cmath>
#include "componentframe.h"

ComponentFrame::ComponentFrame()
    : width(-1), height(-1)
{
}

void ComponentFrame::init(const TbcMetaData::VideoParameters &videoParameters, bool mono)
{
    width = videoParameters.fieldWidth;
    height = (videoParameters.fieldHeight * 2) - 1;

    const qint32 size = width * height;

    // reserve() allocates exactly; a bare resize() grows the allocation to the
    // next power of two (8 MiB instead of 5.4 MiB per PAL plane)
    yData.reserve(size);
    yData.resize(size);
    yData.fill(0.0);

    if(!mono) {
        uData.reserve(size);
        uData.resize(size);
        uData.fill(0.0);

        vData.reserve(size);
        vData.resize(size);
        vData.fill(0.0);
    } else {
        // Clear and deallocate U/V if they're not used.
        uData.clear();
        uData.squeeze();

        vData.clear();
        vData.squeeze();
    }
}

void ComponentFrame::shiftChroma(double samplesRight, double fieldLinesDown)
{
    if (uData.isEmpty() || vData.isEmpty() || width <= 0 || height <= 0) return;
    if (samplesRight == 0.0 && fieldLinesDown == 0.0) return;

    // Output (line, x) takes the chroma from (line - 2*fieldLinesDown, x - samplesRight)
    const double srcX = -samplesRight;
    const qint32 x0 = static_cast<qint32>(std::floor(srcX));
    const double fx = srcX - x0;
    const double srcY = -fieldLinesDown;
    const qint32 y0 = static_cast<qint32>(std::floor(srcY));
    const double fy = srcY - y0;

    auto shiftPlane = [&](QVector<double> &plane) {
        const QVector<double> in = plane;
        auto at = [&](qint32 line, qint32 x) {
            // Stay within the same field when clamping vertically
            while (line < 0) line += 2;
            while (line >= height) line -= 2;
            x = std::clamp(x, 0, width - 1);
            return in[line * width + x];
        };
        for (qint32 line = 0; line < height; line++) {
            const qint32 la = line + 2 * y0;
            const qint32 lb = la + 2;
            double *out = plane.data() + line * width;
            for (qint32 x = 0; x < width; x++) {
                const qint32 xa = x + x0;
                const double a = (1.0 - fx) * at(la, xa) + fx * at(la, xa + 1);
                double v = a;
                if (fy > 1e-9) {
                    const double b = (1.0 - fx) * at(lb, xa) + fx * at(lb, xa + 1);
                    v = (1.0 - fy) * a + fy * b;
                }
                out[x] = v;
            }
        }
    };
    shiftPlane(uData);
    shiftPlane(vData);
}

void ComponentFrame::rotateChroma(double degrees)
{
    if (degrees == 0.0 || uData.isEmpty() || vData.isEmpty()) return;
    const double theta = degrees * M_PI / 180.0;
    const double c = std::cos(theta);
    const double s = std::sin(theta);
    const qint32 n = std::min(uData.size(), vData.size());
    double *u = uData.data();
    double *v = vData.data();
    for (qint32 i = 0; i < n; i++) {
        const double u0 = u[i];
        const double v0 = v[i];
        u[i] = u0 * c - v0 * s;
        v[i] = u0 * s + v0 * c;
    }
}

void ComponentFrame::scaleLuma(double gain, double black)
{
    if (gain == 1.0 || yData.isEmpty()) return;
    double *y = yData.data();
    const qint32 n = yData.size();
    for (qint32 i = 0; i < n; i++) y[i] = black + (y[i] - black) * gain;
}

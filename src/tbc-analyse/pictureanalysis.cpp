/******************************************************************************
 * pictureanalysis.cpp
 * tbc-analyse - TBC output analysis GUI
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * SPDX-FileCopyrightText: 2026 Harry Munday
 *
 * This file is part of tbc-tools.
 ******************************************************************************/

#include "pictureanalysis.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace PictureAnalysis {

namespace {

// Lines are taken in bands, so that a dropout streak or a head-switch tear
// (a few lines, any level) cannot pass for picture in the porch
constexpr int kBands = 8;
// The band a column's level is taken from, counted from the brightest: the
// two brightest are left out as possible damage
constexpr int kBandRank = 3;
// Lines left out at the top and bottom of the active lines (the bottom of a
// tape field holds the head switch)
constexpr int kSkipTopLines = 3;
constexpr int kSkipBottomLines = 12;

// An edge is a rise of the column level across kEdgeGap samples, between the
// means of kEdgeWindow samples on each side. Comparing neighbours, not a
// fixed level, follows the porch of a tape, which drifts by several IRE.
constexpr int kEdgeWindow = 6;
constexpr int kEdgeGap = 4;
constexpr double kEdgeRiseIre = 3.0;
// ...that is still there this many samples on (not a pulse)
constexpr int kEdgeHold = 16;

// Classification, on means of kBlockSamples samples (the subcarrier and most
// of the noise of a real picture average out)
constexpr int kBlockSamples = 8;
// Static: adjacent lines unrelated, and far from flat
constexpr double kNoiseLineCorrelation = 0.3;
constexpr double kNoiseDetailIre = 8.0;
// Black: mean level this close to black, and next to nothing brighter
constexpr double kBlackMeanIre = 5.0;
constexpr double kBlackBrightIre = 15.0;
constexpr double kBlackBrightFraction = 0.005;

// Another sample among this many following must show the same move
constexpr int kConfirmSamples = 8;

// The outermost edges seen in a run. One wild measure must not set them, so
// each is the second most extreme value once there are two.
struct Envelope {
    double lefts[2] = {0, 0};   // the two smallest, ascending
    double rights[2] = {0, 0};  // the two largest, descending
    int leftCount = 0;
    int rightCount = 0;

    void addLeft(double value)
    {
        if (leftCount == 0) {
            lefts[0] = value;
        } else if (leftCount == 1) {
            lefts[1] = std::max(lefts[0], value);
            lefts[0] = std::min(lefts[0], value);
        } else if (value < lefts[0]) {
            lefts[1] = lefts[0];
            lefts[0] = value;
        } else if (value < lefts[1]) {
            lefts[1] = value;
        }
        leftCount = std::min(leftCount + 1, 2);
    }

    void addRight(double value)
    {
        if (rightCount == 0) {
            rights[0] = value;
        } else if (rightCount == 1) {
            rights[1] = std::min(rights[0], value);
            rights[0] = std::max(rights[0], value);
        } else if (value > rights[0]) {
            rights[1] = rights[0];
            rights[0] = value;
        } else if (value > rights[1]) {
            rights[1] = value;
        }
        rightCount = std::min(rightCount + 1, 2);
    }

    void add(const FrameMeasure &measure)
    {
        if (measure.frameClass == FrameClass::Noise) return;
        if (measure.hasLeft) addLeft(measure.left);
        if (measure.hasRight) addRight(measure.right);
    }

    void add(const Envelope &other)
    {
        for (int index = 0; index < other.leftCount; ++index) addLeft(other.lefts[index]);
        for (int index = 0; index < other.rightCount; ++index) addRight(other.rights[index]);
    }

    bool hasLeft() const { return leftCount > 0; }
    bool hasRight() const { return rightCount > 0; }
    double left() const { return lefts[leftCount - 1]; }
    double right() const { return rights[rightCount - 1]; }
};

// Samples [firstSample, lastSample] of the list, with the edges seen in them
struct Stretch {
    int firstSample = 0;
    int lastSample = 0;
    Envelope envelope;
};

bool movesLeft(const FrameMeasure &measure, const Envelope &envelope, double minimumShift)
{
    return measure.frameClass != FrameClass::Noise && measure.hasLeft && envelope.hasLeft()
           && measure.left < envelope.left() - minimumShift;
}

bool movesRight(const FrameMeasure &measure, const Envelope &envelope, double minimumShift)
{
    return measure.frameClass != FrameClass::Noise && measure.hasRight && envelope.hasRight()
           && measure.right > envelope.right() + minimumShift;
}

// A picture that moved sideways: both edges went the same way
bool isShifted(const Envelope &a, const Envelope &b, double minimumShift)
{
    if (!a.hasLeft() || !a.hasRight() || !b.hasLeft() || !b.hasRight()) return false;
    const double left = b.left() - a.left();
    const double right = b.right() - a.right();
    return (left > minimumShift && right > minimumShift) || (left < -minimumShift && right < -minimumShift);
}

// How alike two stretches that are not shifted are: the closer of their edges
double edgeDistance(const Envelope &a, const Envelope &b)
{
    double distance = -1;
    if (a.hasLeft() && b.hasLeft()) distance = std::abs(b.left() - a.left());
    if (a.hasRight() && b.hasRight()) {
        const double right = std::abs(b.right() - a.right());
        distance = distance < 0 ? right : std::min(distance, right);
    }
    return distance < 0 ? 0 : distance;
}

} // namespace

bool FieldGeometry::isValid() const
{
    return fieldWidth > 200 && fieldHeight > 8 * kBands + kSkipTopLines + kSkipBottomLines
           && white16bIre > (blanking16bIre > 0 ? blanking16bIre : black16bIre) && colourBurstEnd >= 0
           && colourBurstEnd < fieldWidth / 2;
}

FrameMeasure measureField(const quint16 *field, const FieldGeometry &geometry)
{
    FrameMeasure measure;
    if (field == nullptr || !geometry.isValid()) return measure;

    const int width = geometry.fieldWidth;
    const int blanking = geometry.blanking16bIre > 0 ? geometry.blanking16bIre : geometry.black16bIre;
    const double ire = (geometry.white16bIre - blanking) / 100.0;

    // The lines looked at (field lines in the metadata count from 1)
    int firstLine = geometry.firstActiveFieldLine + kSkipTopLines;
    int endLine = geometry.lastActiveFieldLine - kSkipBottomLines;
    if (geometry.firstActiveFieldLine <= 0 || endLine - firstLine < 4 * kBands || endLine > geometry.fieldHeight) {
        firstLine = geometry.fieldHeight / 8;
        endLine = geometry.fieldHeight - geometry.fieldHeight / 8;
    }
    const int bandLines = (endLine - firstLine) / kBands;
    endLine = firstLine + bandLines * kBands;

    // --- Where the picture starts and ends on the line ---
    // The level of a column is the mean over a band of lines (which also
    // cancels the colour subcarrier), taken from the kBandRank-th brightest band
    std::vector<double> level(width);
    {
        std::vector<quint32> sums(static_cast<size_t>(kBands) * width, 0);
        for (int line = firstLine; line < endLine; ++line) {
            const quint16 *samples = field + static_cast<qint64>(line) * width;
            quint32 *bandSums = sums.data() + static_cast<size_t>((line - firstLine) / bandLines) * width;
            for (int x = 0; x < width; ++x) bandSums[x] += samples[x];
        }
        quint32 column[kBands];
        for (int x = 0; x < width; ++x) {
            for (int band = 0; band < kBands; ++band) column[band] = sums[static_cast<size_t>(band) * width + x];
            std::nth_element(column, column + (kBands - kBandRank), column + kBands);
            level[x] = static_cast<double>(column[kBands - kBandRank]) / bandLines;
        }
    }
    std::vector<double> cumulative(width + 1, 0.0);
    for (int x = 0; x < width; ++x) cumulative[x + 1] = cumulative[x] + level[x];
    const auto mean = [&cumulative](int from, int to) { return (cumulative[to] - cumulative[from]) / (to - from); };
    const auto median = [&level](int from, int to) {
        std::vector<double> values(level.begin() + from, level.begin() + to);
        std::nth_element(values.begin(), values.begin() + values.size() / 2, values.end());
        return values[values.size() / 2];
    };

    const double rise = kEdgeRiseIre * ire;
    const int searchStart = geometry.colourBurstEnd + kEdgeWindow;
    const int searchEnd = width - 6;  // the next line's sync edge begins here
    const int middle = width / 2;

    // Left: the first rise after the colour burst
    for (int x = searchStart; x < middle; ++x) {
        const double porch = mean(x - kEdgeWindow, x);
        if (mean(x + kEdgeGap, x + kEdgeGap + kEdgeWindow) - porch <= rise) continue;
        if (*std::min_element(level.begin() + x + kEdgeGap, level.begin() + x + kEdgeGap + kEdgeHold)
            <= porch + rise / 2) continue;
        // Halfway up the rise: the same place whatever the brightness
        const double half = (porch + median(x + 8, x + 20)) / 2;
        measure.left = static_cast<float>(x);
        for (int y = x - 2; y < x + 20; ++y) {
            if (level[y] < half && half <= level[y + 1]) {
                measure.left = static_cast<float>(y + (half - level[y]) / (level[y + 1] - level[y]));
                break;
            }
        }
        measure.hasLeft = true;
        break;
    }

    // Right: the same, from the end of the line
    for (int x = searchEnd - kEdgeWindow; x > middle; --x) {
        const double porch = mean(x, x + kEdgeWindow);
        if (mean(x - kEdgeGap - kEdgeWindow, x - kEdgeGap) - porch <= rise) continue;
        if (*std::min_element(level.begin() + x - kEdgeGap - kEdgeHold, level.begin() + x - kEdgeGap)
            <= porch + rise / 2) continue;
        const double half = (porch + median(x - 20, x - 8)) / 2;
        measure.right = static_cast<float>(x);
        for (int y = x + 2; y > x - 20; --y) {
            if (level[y] < half && half <= level[y - 1]) {
                measure.right = static_cast<float>(y - (half - level[y]) / (level[y - 1] - level[y]));
                break;
            }
        }
        measure.hasRight = true;
        break;
    }

    // --- What the frame holds ---
    // The middle of the active area, in blocks of samples
    int regionStart = geometry.activeVideoStart;
    int regionEnd = geometry.activeVideoEnd;
    if (regionStart < 0 || regionEnd > width || regionEnd - regionStart < 20 * kBlockSamples) {
        regionStart = width / 5;
        regionEnd = width - width / 8;
    }
    const int margin = (regionEnd - regionStart) / 10;
    regionStart += margin;
    regionEnd -= margin;
    const int blocks = (regionEnd - regionStart) / kBlockSamples;

    std::vector<double> previous(blocks), current(blocks);
    double levelSum = 0;
    double detail = 0;       // sum of squares about each line's mean
    double productSum = 0;   // adjacent lines, about their means
    double previousSquares = 0, currentSquares = 0;  // for the correlation
    qint64 brightBlocks = 0;
    const double brightLevel = geometry.black16bIre + kBlackBrightIre * ire;
    for (int line = firstLine; line < endLine; ++line) {
        const quint16 *samples = field + static_cast<qint64>(line) * width + regionStart;
        double lineSum = 0;
        for (int block = 0; block < blocks; ++block) {
            quint32 sum = 0;
            for (int x = 0; x < kBlockSamples; ++x) sum += samples[block * kBlockSamples + x];
            current[block] = static_cast<double>(sum) / kBlockSamples;
            lineSum += current[block];
            if (current[block] > brightLevel) ++brightBlocks;
        }
        levelSum += lineSum;
        const double lineMean = lineSum / blocks;
        double squares = 0;
        for (int block = 0; block < blocks; ++block) {
            current[block] -= lineMean;
            squares += current[block] * current[block];
        }
        detail += squares;
        if (line > firstLine) {
            for (int block = 0; block < blocks; ++block) productSum += previous[block] * current[block];
            previousSquares += std::inner_product(previous.begin(), previous.end(), previous.begin(), 0.0);
            currentSquares += squares;
        }
        previous.swap(current);
    }
    const double total = static_cast<double>(endLine - firstLine) * blocks;
    const double meanIre = (levelSum / total - geometry.black16bIre) / ire;
    const double detailIre = std::sqrt(detail / total) / ire;
    const double denominator = std::sqrt(previousSquares * currentSquares);
    const double lineCorrelation = denominator > 0 ? productSum / denominator : 0.0;

    if (lineCorrelation < kNoiseLineCorrelation && detailIre > kNoiseDetailIre) {
        measure.frameClass = FrameClass::Noise;
        measure.hasLeft = false;
        measure.hasRight = false;
    } else if (meanIre < kBlackMeanIre && brightBlocks < kBlackBrightFraction * total) {
        measure.frameClass = FrameClass::Black;
    } else {
        measure.frameClass = FrameClass::Picture;
    }
    return measure;
}

Result analyse(const QVector<Sample> &samples, const Options &options)
{
    Result result;
    const int count = samples.size();
    const double minimumShift = options.minimumShift;
    const auto isContent = [&samples, &options](int index) {
        const FrameClass frameClass = samples.at(index).measure.frameClass;
        return frameClass == FrameClass::Picture || (options.blackIsContent && frameClass == FrameClass::Black);
    };

    // --- The content: from the first frame of it that lasts to the last ---
    int firstIndex = -1;
    for (int index = 0; index < count; ++index) {
        if (isContent(index) && (index + 1 >= count || isContent(index + 1))) {
            firstIndex = index;
            break;
        }
    }
    if (firstIndex < 0) return result;
    int lastIndex = firstIndex;
    for (int index = count - 1; index > firstIndex; --index) {
        if (isContent(index) && isContent(index - 1)) {
            lastIndex = index;
            break;
        }
    }
    result.firstFrame = samples.at(firstIndex).frame;
    result.lastFrame = samples.at(lastIndex).frame;
    if (firstIndex > 0 && samples.at(firstIndex - 1).frame < result.firstFrame - 1) {
        result.unresolved.append({samples.at(firstIndex - 1).frame + 1, result.firstFrame - 1});
    }
    if (lastIndex < count - 1 && samples.at(lastIndex + 1).frame > result.lastFrame + 1) {
        result.unresolved.append({result.lastFrame + 1, samples.at(lastIndex + 1).frame - 1});
    }

    // --- Stretches: a new one each time an edge appears outside those seen ---
    QVector<Stretch> stretches;
    stretches.append({firstIndex, lastIndex, Envelope()});
    for (int index = firstIndex; index <= lastIndex; ++index) {
        const FrameMeasure &measure = samples.at(index).measure;
        const Envelope &envelope = stretches.last().envelope;
        const bool left = movesLeft(measure, envelope, minimumShift);
        const bool right = movesRight(measure, envelope, minimumShift);
        if (left || right) {
            // One frame is not a move: another must follow soon
            bool confirmed = false;
            for (int next = index + 1, seen = 0; next <= lastIndex && seen < kConfirmSamples; ++next) {
                const FrameMeasure &following = samples.at(next).measure;
                if (following.frameClass == FrameClass::Noise) continue;
                ++seen;
                if ((left && movesLeft(following, envelope, minimumShift))
                    || (right && movesRight(following, envelope, minimumShift))) {
                    confirmed = true;
                    break;
                }
            }
            if (!confirmed) continue;  // left out of the envelope too

            // The frames without picture just before belong to what follows
            int start = index;
            while (start - 1 > stretches.last().firstSample
                   && samples.at(start - 1).measure.frameClass != FrameClass::Picture) {
                --start;
            }
            stretches.last().lastSample = start - 1;
            stretches.append({start, lastIndex, Envelope()});
        }
        stretches.last().envelope.add(measure);
    }

    bool changed = true;
    while (changed) {
        changed = false;

        // Join neighbours that are not shifted against each other (dark
        // edges, a narrower picture in the same place), the most alike first
        while (true) {
            int best = -1;
            double bestDistance = 0;
            for (int index = 0; index + 1 < stretches.size(); ++index) {
                const Envelope &a = stretches.at(index).envelope;
                const Envelope &b = stretches.at(index + 1).envelope;
                if (isShifted(a, b, minimumShift)) continue;
                const double distance = edgeDistance(a, b);
                if (best < 0 || distance < bestDistance) {
                    best = index;
                    bestDistance = distance;
                }
            }
            if (best < 0) break;
            stretches[best].lastSample = stretches.at(best + 1).lastSample;
            stretches[best].envelope.add(stretches.at(best + 1).envelope);
            stretches.removeAt(best + 1);
        }

        // A position held too briefly goes to the stretch before it, without
        // its edges
        for (int index = 0; index < stretches.size() && stretches.size() > 1; ++index) {
            // Only once its frames are all measured: until then it is a boundary to find
            const bool lastStretch = index + 1 == stretches.size();
            const qint32 endFrame = lastStretch ? samples.at(stretches.at(index).lastSample).frame
                                                : samples.at(stretches.at(index + 1).firstSample).frame - 1;
            if (endFrame - samples.at(stretches.at(index).firstSample).frame + 1 >= options.minimumRunFrames) continue;
            if (index > 0) {
                stretches[index - 1].lastSample = stretches.at(index).lastSample;
                stretches.removeAt(index);
            } else {
                stretches[1].firstSample = stretches.at(0).firstSample;
                stretches.removeAt(0);
            }
            changed = true;
            break;
        }
    }

    // --- Runs, and how far each picture sits from the first ---
    double position = 0;
    for (int index = 0; index < stretches.size(); ++index) {
        const Stretch &stretch = stretches.at(index);
        Run run;
        run.start = samples.at(stretch.firstSample).frame;
        if (index + 1 < stretches.size()) {
            const qint32 nextStart = samples.at(stretches.at(index + 1).firstSample).frame;
            run.end = nextStart - 1;
            const qint32 measuredEnd = samples.at(stretch.lastSample).frame;
            if (measuredEnd < run.end) result.unresolved.append({measuredEnd + 1, run.end});
        } else {
            run.end = samples.at(stretch.lastSample).frame;
        }
        if (index > 0) {
            const Envelope &before = stretches.at(index - 1).envelope;
            const Envelope &here = stretch.envelope;
            const double left = here.left() - before.left();
            const double right = here.right() - before.right();
            const double widthChange = std::abs(right - left);
            // Same width: both edges are the picture's. Otherwise one of them
            // is dark content, and the move is at least the smaller one.
            if (widthChange <= 2 * minimumShift) {
                position += (left + right) / 2;
            } else {
                position += std::abs(left) < std::abs(right) ? left : right;
            }
        }
        run.position = position;
        run.hasEdges = stretch.envelope.hasLeft() && stretch.envelope.hasRight();
        if (run.hasEdges) {
            run.left = stretch.envelope.left();
            run.right = stretch.envelope.right();
        }
        result.runs.append(run);
    }
    return result;
}

} // namespace PictureAnalysis

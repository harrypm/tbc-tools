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

// How a frame's edges stand to those of a run
enum class Relation {
    Same,
    Shifted,  // the picture in another position
    Wider,    // an edge far further out, neither further in: the run's edges were inside its picture
    Other,    // dark content at an edge
};

struct Edges {
    double left = 0;
    double right = 0;
};

// The picture is placed by both its edges: its position is the middle of
// them, and an active area centred on that has the same black on each side.
// The picture is in a new position when that middle moved by the minimum
// shift, which leaves twice as much more black on one side than on the other.
// A picture that got narrower or wider about the same middle has not moved.
//
// (The edges are not equally steady. A line of the TBC starts at its sync, so
// the left edge is a few microseconds from where the line is aligned and
// steps cleanly when the picture moves. The right edge is a whole line later:
// it follows by anything from a tenth of that step to all of it, and differs
// by a few samples between recordings on its own. Both count, because both
// show as black.)
//
// That holds for edges within kWidthChange of where they were, which is as
// far as one recording's picture differs from another's, and for a picture
// that moved further as a whole: both edges the same way, one no more than
// kRightEdgeLag (and a share of the move) further than the other. Anything
// else has an edge far from where it was without the other. Dark content at
// an edge puts that edge inside the picture, so an edge far further in is
// content, not a position. An edge far further out with the other no further
// in says the opposite: the run itself was measured on dark content.
constexpr double kWidthChange = 8.0;
constexpr double kRightEdgeLag = 4.0;

Relation compareEdges(const Edges &reference, const Edges &edges, double minimumShift)
{
    const double left = edges.left - reference.left;
    const double right = edges.right - reference.right;
    const bool near = std::abs(left) <= kWidthChange && std::abs(right) <= kWidthChange;
    const bool together = left * right > 0
                          && std::abs(left - right) <= std::max(minimumShift, 0.25 * std::abs(left)) + kRightEdgeLag;
    if (near || together) {
        return std::abs(left + right) / 2 >= minimumShift ? Relation::Shifted : Relation::Same;
    }
    if (left <= kWidthChange && right >= -kWidthChange) return Relation::Wider;
    return Relation::Other;
}

Edges medianEdges(const std::vector<Edges> &list)
{
    std::vector<double> lefts, rights;
    for (const Edges &edges : list) {
        lefts.push_back(edges.left);
        rights.push_back(edges.right);
    }
    const size_t middle = list.size() / 2;
    std::nth_element(lefts.begin(), lefts.begin() + middle, lefts.end());
    std::nth_element(rights.begin(), rights.begin() + middle, rights.end());
    return {lefts[middle], rights[middle]};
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
    const qint32 minimumRun = std::max<qint32>(1, options.minimumRunFrames);
    const auto isContent = [&samples, &options](int index) {
        const FrameClass frameClass = samples.at(index).measure.frameClass;
        return frameClass == FrameClass::Picture || (options.blackIsContent && frameClass == FrameClass::Black);
    };
    const auto frameOf = [&samples](int index) { return samples.at(index).frame; };
    const auto edgesOf = [&samples](int index) { return Edges{samples.at(index).measure.left, samples.at(index).measure.right}; };
    const auto measured = [&samples](qint32 frame) {
        const auto it = std::lower_bound(samples.cbegin(), samples.cend(), frame,
                                         [](const Sample &sample, qint32 value) { return sample.frame < value; });
        return it != samples.cend() && it->frame == frame;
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
    result.firstFrame = frameOf(firstIndex);
    result.lastFrame = frameOf(lastIndex);
    // the frame between two measured ones, near the middle: each measure halves the gap
    if (firstIndex > 0 && frameOf(firstIndex) - frameOf(firstIndex - 1) > 1) {
        result.wantedFirst.append(frameOf(firstIndex - 1) + (frameOf(firstIndex) - frameOf(firstIndex - 1)) / 2);
    }
    if (lastIndex < count - 1 && frameOf(lastIndex + 1) - frameOf(lastIndex) > 1) {
        result.wantedLast.append(frameOf(lastIndex) + (frameOf(lastIndex + 1) - frameOf(lastIndex)) / 2);
    }

    // --- Runs: the picture in one position, from the samples that show both its edges ---
    struct RunBuild {
        int firstSample = 0;
        int lastSample = 0;         // the last sample that belongs to it
        std::vector<Edges> recent;  // the latest that agree: the reference follows a slow drift
        std::vector<Edges> all;
        Edges reference;
    };
    std::vector<RunBuild> builds;
    std::vector<int> pending;  // samples in another position that agree with each other: not a run yet
    const qint32 half = minimumRun / 2 + 1;

    // A position seen too briefly to be one: measure frames either side of it
    // to see whether it is held, unless the samples around it leave too
    // little room for it to last
    const auto verify = [&](qint32 before, qint32 after) {
        const qint32 first = frameOf(pending.front());
        const qint32 last = frameOf(pending.back());
        if (after - before - 1 < minimumRun) return;
        const qint32 low = std::max(before + 1, first - half);
        const qint32 high = std::min(after - 1, last + half);
        if (low < first && !measured(low)) result.wantedRuns.append(low);
        if (high > last && !measured(high)) result.wantedRuns.append(high);
    };

    for (int index = firstIndex; index <= lastIndex; ++index) {
        const FrameMeasure &measure = samples.at(index).measure;
        if (measure.frameClass == FrameClass::Noise || !measure.hasLeft || !measure.hasRight) continue;
        const Edges edges = edgesOf(index);
        if (builds.empty()) {
            builds.push_back({index, index, {edges}, {edges}, edges});
            continue;
        }
        RunBuild &current = builds.back();
        const Relation relation = compareEdges(current.reference, edges, minimumShift);
        if (relation == Relation::Shifted || relation == Relation::Wider) {
            if (!pending.empty() && compareEdges(edgesOf(pending.front()), edges, minimumShift) != Relation::Same) {
                verify(frameOf(current.lastSample), frameOf(index));  // the earlier ones were another position
                pending.clear();
            }
            pending.push_back(index);
            if (pending.size() >= 2 && frameOf(pending.back()) - frameOf(pending.front()) + 1 >= minimumRun) {
                std::vector<Edges> held;
                for (const int member : pending) held.push_back(edgesOf(member));
                if (compareEdges(current.reference, medianEdges(held), minimumShift) == Relation::Wider) {
                    // The run was measured on dark content so far (a fade
                    // in, a title on black): these are its picture's edges
                    current.lastSample = pending.back();
                    current.all = held;
                    current.recent = held;
                    current.reference = medianEdges(held);
                } else {
                    builds.push_back({pending.front(), pending.back(), held, held, medianEdges(held)});
                }
                pending.clear();
            }
            continue;
        }
        // A frame in the new position whose right edge did not follow far
        // enough to tell on its own: it is where the samples before it were
        if (relation == Relation::Other && !pending.empty()
            && compareEdges(edgesOf(pending.front()), edges, minimumShift) == Relation::Same) {
            pending.push_back(index);
            continue;
        }
        // The same position, or dark content at an edge: still this run
        if (!pending.empty()) {
            verify(frameOf(current.lastSample), frameOf(index));
            pending.clear();
        }
        current.lastSample = index;
        if (relation == Relation::Same) {
            current.all.push_back(edges);
            current.recent.push_back(edges);
            if (current.recent.size() > 7) current.recent.erase(current.recent.begin());
            current.reference = medianEdges(current.recent);
        }
    }
    if (!pending.empty()) verify(frameOf(builds.back().lastSample), result.lastFrame + 1);

    // Where a run really ends. Its last samples that are nearer the next
    // run's edges (frames of it that did not differ enough to tell on their
    // own) are the next run's; the samples after it that are nearer its own
    // (the picture on its way, at a cut that takes a few frames) are still
    // its own.
    for (size_t index = 0; index + 1 < builds.size(); ++index) {
        const Edges own = builds[index].reference;
        const Edges next = builds[index + 1].reference;
        const auto isOwn = [&](int sample) {
            const FrameMeasure &measure = samples.at(sample).measure;
            return measure.frameClass != FrameClass::Noise && measure.hasLeft && measure.hasRight
                   && std::abs(measure.left - own.left) + std::abs(measure.right - own.right)
                          <= std::abs(measure.left - next.left) + std::abs(measure.right - next.right);
        };
        int &last = builds[index].lastSample;
        while (last > builds[index].firstSample && !isOwn(last)) --last;
        while (last + 1 < builds[index + 1].firstSample && isOwn(last + 1)) ++last;
    }

    // Each boundary between runs: the first sample after a run's last one is
    // where it may end, so measure between them
    for (size_t index = 0; index + 1 < builds.size(); ++index) {
        const int last = builds[index].lastSample;
        if (frameOf(last + 1) - frameOf(last) > 1) {
            result.wantedRuns.append(frameOf(last) + (frameOf(last + 1) - frameOf(last)) / 2);
        }
    }
    for (QVector<qint32> *list : {&result.wantedFirst, &result.wantedLast, &result.wantedRuns}) {
        std::sort(list->begin(), list->end());
        list->erase(std::unique(list->begin(), list->end()), list->end());
    }

    // --- The runs as frame ranges that tile the content ---
    struct Piece {
        qint32 start = 0;
        qint32 end = 0;
        std::vector<Edges> all;
    };
    std::vector<Piece> pieces;
    if (builds.empty()) builds.push_back({firstIndex, lastIndex, {}, {}, Edges()});
    for (size_t index = 0; index < builds.size(); ++index) {
        Piece piece;
        piece.start = index == 0 ? result.firstFrame : pieces.back().end + 1;
        piece.end = index + 1 == builds.size() ? result.lastFrame : frameOf(builds[index].lastSample);
        piece.all = builds[index].all;
        pieces.push_back(piece);
    }

    // Final: a position held for less than the minimum goes to its neighbour
    // (without its edges), and neighbours that turn out to be one position
    // are one run
    const auto reference = [](const Piece &piece) { return medianEdges(piece.all); };
    for (bool changed = true; changed && result.isFinal() && pieces.size() > 1;) {
        changed = false;
        for (size_t index = 0; index < pieces.size() && !changed; ++index) {
            if (pieces[index].end - pieces[index].start + 1 >= minimumRun) continue;
            if (index > 0) {
                pieces[index - 1].end = pieces[index].end;
            } else {
                pieces[1].start = pieces[0].start;
            }
            pieces.erase(pieces.begin() + index);
            changed = true;
        }
        for (size_t index = 0; index + 1 < pieces.size() && !changed; ++index) {
            if (pieces[index].all.empty() || pieces[index + 1].all.empty()
                || compareEdges(reference(pieces[index]), reference(pieces[index + 1]), minimumShift) != Relation::Same) {
                continue;
            }
            pieces[index].end = pieces[index + 1].end;
            pieces[index].all.insert(pieces[index].all.end(), pieces[index + 1].all.begin(), pieces[index + 1].all.end());
            pieces.erase(pieces.begin() + index + 1);
            changed = true;
        }
    }

    // --- Where each picture sits: the middle of its edges (see
    // compareEdges). A run without edges of its own sits where the run before
    // it does, or the first one that has them. ---
    for (size_t index = 0; index < pieces.size(); ++index) {
        Run run;
        run.start = pieces[index].start;
        run.end = pieces[index].end;
        run.hasEdges = !pieces[index].all.empty();
        if (run.hasEdges) {
            const Edges edges = reference(pieces[index]);
            run.left = edges.left;
            run.right = edges.right;
            run.position = (edges.left + edges.right) / 2;
        } else if (index > 0) {
            run.position = result.runs.at(index - 1).position;
        }
        result.runs.append(run);
    }
    for (int index = 0; index < result.runs.size(); ++index) {
        if (!result.runs.at(index).hasEdges) continue;
        for (int earlier = 0; earlier < index; ++earlier) result.runs[earlier].position = result.runs.at(index).position;
        break;
    }
    return result;
}

bool scanSource(qint32 frameCount, qint32 stride, const Options &options, Scope scope,
                QMap<qint32, FrameMeasure> *measures, Result *result,
                const std::function<bool(qint32, FrameMeasure *)> &measure,
                const std::function<bool()> &isCancelled, const std::function<void(int, int)> &progress)
{
    // Each pass measures what the last answer wanted; the passes halve the
    // gaps they close, so a few dozen is far more than any source needs
    constexpr int kMaximumPasses = 48;
    stride = std::max<qint32>(1, stride);
    int done = 0;
    int total = 0;

    // |frames| not measured yet, in order; false if cancelled
    const auto measureFrames = [&](const QVector<qint32> &frames) {
        for (const qint32 frame : frames) {
            if (frame < 1 || frame > frameCount || measures->contains(frame)) continue;
            if (isCancelled && isCancelled()) return false;
            FrameMeasure measured;
            if (!measure(frame, &measured)) measured = FrameMeasure();
            measures->insert(frame, measured);
            ++done;
            if (progress) progress(done, total);
        }
        return true;
    };
    const auto analyseMeasures = [&]() {
        QVector<Sample> samples;
        samples.reserve(measures->size());
        for (auto it = measures->constBegin(); it != measures->constEnd(); ++it) samples.append({it.key(), it.value()});
        return analyse(samples, options);
    };

    if (scope == Scope::Whole) {
        QVector<qint32> frames;
        for (qint32 frame = 1; frame <= frameCount; frame += stride) frames.append(frame);
        frames.append(frameCount);
        total = frames.size();
        for (int pass = 0; pass < kMaximumPasses; ++pass) {
            if (!measureFrames(frames)) return false;
            *result = analyseMeasures();
            frames = result->wantedFirst + result->wantedLast + result->wantedRuns;
            std::sort(frames.begin(), frames.end());
            frames.erase(std::remove_if(frames.begin(), frames.end(),
                                        [&](qint32 frame) { return frame < 1 || frame > frameCount || measures->contains(frame); }),
                         frames.end());
            if (frames.isEmpty()) break;
            total += frames.size();
        }
        return true;
    }

    // From the start forward (or the end backward) two frames at a time,
    // until the content is there and its first (last) frame is placed
    const bool forward = scope == Scope::FirstFrame;
    qint32 next = forward ? 1 : frameCount;
    *result = analyseMeasures();
    for (int pass = 0; pass < kMaximumPasses * 64; ++pass) {
        const qint32 found = forward ? result->firstFrame : result->lastFrame;
        const QVector<qint32> &wanted = forward ? result->wantedFirst : result->wantedLast;
        QVector<qint32> frames;
        if (found > 0 && !wanted.isEmpty()) {
            frames = wanted;
        } else {
            // the frame found counts once another comes after (before) it
            const bool alone = found > 0 && (forward ? measures->lastKey() == found : measures->firstKey() == found);
            if (found > 0 && !alone) break;
            while (frames.size() < 2 && next >= 1 && next <= frameCount) {
                if (!measures->contains(next)) frames.append(next);
                next += forward ? stride : -stride;
            }
            if (frames.isEmpty()) break;
        }
        if (!measureFrames(frames)) return false;
        *result = analyseMeasures();
    }
    return true;
}

} // namespace PictureAnalysis

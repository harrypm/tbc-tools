/************************************************************************

    deghostnet.h

    tbc-chroma - neural ghost detector (candidates for tbc-analyse's deghost)

    This file is part of tbc-tools.

    tbc-tools is free software: you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation, either version 3 of the
    License, or (at your option) any later version.

************************************************************************/

#ifndef DEGHOSTNET_H
#define DEGHOSTNET_H

#include <QString>
#include <vector>

namespace DeghostNet {

// Features the model was trained on (tools/deghost-net/features.py)
constexpr int kLineLength = 909;    // mean picture line, relative to blanking, in sync depths
constexpr int kSpecLength = 176;    // detrended log spectrum of the line derivative, 0.15-2.6 MHz
constexpr int kTauMax = 360;        // delays -kTauMax .. kTauMax

struct Candidate {
    double tau = 0.0, amp = 0.0, probability = 0.0;
};

// Echoes the network sees, most likely first. Empty (with *error set) when it cannot run.
std::vector<Candidate> propose(const std::vector<float> &line, const std::vector<float> &spec,
                               double minProbability, QString *error = nullptr);

} // namespace DeghostNet

#endif // DEGHOSTNET_H

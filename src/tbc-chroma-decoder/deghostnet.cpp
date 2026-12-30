/************************************************************************

    deghostnet.cpp

    tbc-chroma - neural ghost detector (candidates for tbc-analyse's deghost)

    This file is part of tbc-tools.

    tbc-tools is free software: you can redistribute it and/or
    modify it under the terms of the GNU General Public License as
    published by the Free Software Foundation, either version 3 of the
    License, or (at your option) any later version.

************************************************************************/

#include "deghostnet.h"
#include "deghost_net_onnx_data.h"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>

namespace DeghostNet {

std::vector<Candidate> propose(const std::vector<float> &line, const std::vector<float> &spec,
                               double minProbability, QString *error)
{
    static std::once_flag once;
    static std::unique_ptr<Ort::Env> env;
    static std::unique_ptr<Ort::Session> session;
    static QString loadError;
    static std::mutex runMutex;
    std::call_once(once, []() {
        try {
            env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "TbcDeghostNet");
            Ort::SessionOptions options;
            options.SetIntraOpNumThreads(2);   // tiny model: the CPU is plenty
            session = std::make_unique<Ort::Session>(*env, static_cast<const void *>(kDeghostNetOnnxData),
                                                     kDeghostNetOnnxDataSize, options);
        } catch (const Ort::Exception &e) {
            loadError = QString::fromUtf8(e.what());
        }
    });
    if (!session) {
        if (error) *error = QStringLiteral("Neural detector unavailable: ") + loadError;
        return {};
    }
    if (static_cast<int>(line.size()) != kLineLength || static_cast<int>(spec.size()) != kSpecLength) {
        if (error) *error = QStringLiteral("Neural detector needs %1-sample lines").arg(kLineLength);
        return {};
    }

    constexpr int bins = 2 * kTauMax + 1;
    std::vector<float> out(bins * 3);
    try {
        Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        const std::array<int64_t, 2> lineShape{1, kLineLength}, specShape{1, kSpecLength};
        const std::array<int64_t, 3> outShape{1, bins, 3};
        std::array<Ort::Value, 2> inputs{
            Ort::Value::CreateTensor<float>(mem, const_cast<float *>(line.data()), line.size(), lineShape.data(), 2),
            Ort::Value::CreateTensor<float>(mem, const_cast<float *>(spec.data()), spec.size(), specShape.data(), 2)};
        Ort::Value output = Ort::Value::CreateTensor<float>(mem, out.data(), out.size(), outShape.data(), 3);
        const char *inNames[] = {"line", "spec"};
        const char *outNames[] = {"bins"};
        std::lock_guard<std::mutex> lock(runMutex);
        session->Run(Ort::RunOptions{nullptr}, inNames, inputs.data(), 2, outNames, &output, 1);
    } catch (const Ort::Exception &e) {
        if (error) *error = QString::fromUtf8(e.what());
        return {};
    }

    // Peaks of the probability, each with its amplitude and sub-sample offset
    std::vector<double> p(bins);
    for (int b = 0; b < bins; b++) p[b] = 1.0 / (1.0 + std::exp(-out[b * 3]));
    std::vector<Candidate> found;
    for (int b = 0; b < bins; b++) {
        if (p[b] < minProbability) continue;
        bool peak = true;
        for (int k = std::max(0, b - 2); k <= std::min(bins - 1, b + 2); k++) peak = peak && (k == b || p[k] <= p[b]);
        if (!peak) continue;
        const double offset = std::clamp<double>(out[b * 3 + 2], -0.5, 0.5);
        found.push_back({b - kTauMax + offset, out[b * 3 + 1], p[b]});
    }
    std::sort(found.begin(), found.end(), [](const Candidate &a, const Candidate &b) { return a.probability > b.probability; });
    return found;
}

} // namespace DeghostNet

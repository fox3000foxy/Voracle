#pragma once

#include "onnx_model.hpp"
#include "istft.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <memory>

namespace voracle {

class Decoder {
public:
    enum class Quality { SD, HD };
    Quality quality;
    std::unique_ptr<OnnxModel> freev;
    std::unique_ptr<OnnxModel> vocos;
    std::vector<float> sd_mel, sd_tail, sd_pcm;
    int64_t sd_origin = 0, sd_output = 0;

    // Keep the existing downstream 22050 Hz contract.
    std::vector<float> resample_sd(const std::vector<float>& input, bool final) {
        sd_pcm.insert(sd_pcm.end(), input.begin(), input.end());
        std::vector<float> out;
        const int64_t end = sd_origin + sd_pcm.size();
        while (sd_output * 320 < end * 441) {
            const int64_t i = sd_output * 320 / 441;
            if (!final && i + 1 >= end) break;
            const float a = float(sd_output * 320 % 441) / 441;
            out.push_back(sd_pcm[i-sd_origin]*(1-a) +
                sd_pcm[std::min(i+1,end-1)-sd_origin]*a);
            ++sd_output;
        }
        const int64_t drop = std::min<int64_t>(sd_pcm.size(), sd_output*320/441-sd_origin);
        sd_pcm.erase(sd_pcm.begin(),sd_pcm.begin()+drop);
        sd_origin += drop;
        return out;
    }

    std::vector<float> decode_sd(const std::vector<float>& mel, bool final) {
        std::vector<float> wav;
        if (!mel.empty()) {
            if (mel.size()%80 || mel.size()<160) throw std::invalid_argument("Invalid mel shape");
            const size_t n=mel.size()/80, cache=sd_mel.empty()?0:2, frames=n+cache;
            std::vector<float> x(80*frames);
            for(size_t m=0;m<80;++m) {
                for(size_t k=0;k<cache;++k) x[m*frames+k]=(sd_mel[m*2+k]+1)/2;
                for(size_t k=0;k<n;++k) x[m*frames+cache+k]=(mel[m*n+k]+1)/2;
            }
            sd_mel.resize(160);
            for(size_t m=0;m<80;++m)
                for(size_t k=0;k<2;++k) sd_mel[m*2+k]=mel[m*n+n-2+k];
            std::vector<Ort::Value> feed;
            feed.push_back(vocos->tensor(x,{1,80,static_cast<int64_t>(frames)}));
            auto result=vocos->run(feed);
            wav=OnnxModel::extract(result[0]);
            if(wav.size()<320) throw std::runtime_error("Invalid Vocos output");
            for(size_t k=0;k<sd_tail.size();++k) {
                float a=float(k)/159;
                wav[k]=sd_tail[k]*(1-a)+wav[k]*a;
            }
            sd_tail.assign(wav.end()-160,wav.end());
            wav.resize(wav.size()-160);
        }
        if(final) { wav.insert(wav.end(),sd_tail.begin(),sd_tail.end()); sd_tail.clear(); }
        return resample_sd(wav,final);
    }

    // Historique mel en ordre temporel [T,80].
    std::vector<float> history;

    int64_t cursor = 0;
    int64_t origin = 0;

    int past = 8;
    int future = 4;
    int block = 10;

    int start_block = [] {
        const char* value =
            std::getenv("VORACLE_START_BLOCK");

        return value
            ? std::clamp(std::atoi(value), 0, 10)
            : 4;
    }();

    std::vector<float> overlap;

    int crossfade_samples = [] {
        const char* value =
            std::getenv("VORACLE_CROSSFADE_MS");

        double ms = value ? std::atof(value) : 10.0;

        return static_cast<int>(
            std::clamp(ms, 0.0, 10.0) * 22.05
        );
    }();

    static constexpr double ratio = 25600.0 / 22050.0;

    Decoder(
        Ort::Env& env,
        const std::string& models,
        const Ort::SessionOptions& options,
        Quality mode = Quality::SD
    ) :
        quality(mode)
    {
        if (quality == Quality::SD)
            vocos = std::make_unique<OnnxModel>(env, models + "/vocos.onnx", options);
        else freev = std::make_unique<OnnxModel>(env, models + "/freev.onnx", options);
    }

    void reset() {
        sd_mel.clear(); sd_tail.clear(); sd_pcm.clear();
        sd_origin = sd_output = 0;
        history.clear();
        overlap.clear();
        cursor = 0;
        origin = 0;
    }

    std::vector<float> decode(
        const std::vector<float>& mel = {},
        bool final = false
    ) {
        if (quality == Quality::SD) return decode_sd(mel, final);
        if (!mel.empty()) {
            if (mel.size() % 80 != 0)
                throw std::invalid_argument("Invalid mel shape");

            size_t frames = mel.size() / 80;

            for (size_t t = 0; t < frames; ++t) {
                for (size_t m = 0; m < 80; ++m) {
                    float value = std::clamp(
                        (mel[m * frames + t] + 1.0f) / 2.0f,
                        0.0f, 1.0f
                    );

                    float mag = std::pow(
                        10.0f,
                        (value * 115.0f - 95.0f) / 20.0f
                    );

                    history.push_back(mag);
                }
            }
        }

        int64_t length = history.size() / 80;

        if (length < 2)
            return {};

        int64_t available = static_cast<int64_t>(
            (origin + length - 1) / ratio
        ) + 1;

        std::vector<float> output;

        while (cursor < available) {
            int64_t remaining = available - cursor;

            int active_block =
                cursor == 0 && start_block > 0
                ? std::min(start_block, block)
                : block;

            if (!final &&
                remaining < active_block + future + 2)
                break;

            int64_t n = std::min<int64_t>(
                active_block, remaining
            );

            int64_t left = std::max<int64_t>(
                0, cursor - past
            );

            int64_t right = std::min<int64_t>(
                available,
                cursor + n + future + 2
            );

            int64_t actual = right - left;

            int64_t needed = cursor - left + n + 2;

            int64_t frames = std::max(actual, needed);

            std::vector<float> x(80 * frames);

            for (int64_t t = 0; t < actual; ++t) {
                double pos = (left + t) * ratio - origin;

                int64_t i = static_cast<int64_t>(
                    std::floor(pos)
                );

                int64_t j = std::min(i + 1, length - 1);

                double a = pos - i;

                if (i < 0 || i >= length)
                    throw std::runtime_error(
                        "Mel history index out of bounds"
                    );

                for (int m = 0; m < 80; ++m) {
                    double mag =
                        history[i * 80 + m] * (1.0 - a)
                        + history[j * 80 + m] * a;

                    x[m * frames + t] = static_cast<float>(
                        std::log(std::max(mag, 1e-5))
                    );
                }
            }

            // Padding par répétition de la dernière trame.
            for (int m = 0; m < 80; ++m) {
                for (int64_t t = actual; t < frames; ++t)
                    x[m * frames + t] =
                        x[m * frames + actual - 1];
            }

            std::vector<Ort::Value> feed;

            feed.push_back(
                freev->tensor(x, {1, 80, frames})
            );

            auto result = freev->run(feed);

            auto wav = voracle::istft(
                result[0].GetTensorData<float>(),
                result[1].GetTensorData<float>(),
                frames
            );

            size_t start = (cursor - left) * 256;
            size_t count = n * 256;

            if (start + count > wav.size())
                throw std::runtime_error(
                    "Invalid ISTFT output length"
                );

            // Fusion des deux reconstructions
            // correspondant aux mêmes instants.
            size_t fade = std::min({
                overlap.size(),
                count,
                static_cast<size_t>(crossfade_samples)
            });

            for (size_t i = 0; i < fade; ++i) {
                double a = static_cast<double>(i)
                    / std::max<size_t>(1, fade - 1);

                float w = static_cast<float>(
                    0.5 - 0.5 * std::cos(
                        3.14159265358979323846 * a
                    )
                );

                wav[start + i] =
                    overlap[i] * (1.0f - w)
                    + wav[start + i] * w;
            }

            output.insert(
                output.end(),
                wav.begin() + start,
                wav.begin() + start + count
            );

            // Conserver la reconstruction anticipee
            // du debut du prochain bloc.
            size_t end = start + count;

            size_t extra = std::min(
                static_cast<size_t>(crossfade_samples),
                wav.size() - end
            );

            overlap.assign(
                wav.begin() + end,
                wav.begin() + end + extra
            );

            cursor += n;
        }

        // Historique borné, comme dans Voracle 2.3.
        int64_t keep_from = std::max<int64_t>(
            0,
            static_cast<int64_t>(
                std::max<int64_t>(0, cursor - past) * ratio
            ) - 2
        );

        int64_t drop = keep_from - origin;

        if (drop > 0) {
            history.erase(
                history.begin(),
                history.begin() + drop * 80
            );

            origin += drop;
        }

        return output;
    }
};

}

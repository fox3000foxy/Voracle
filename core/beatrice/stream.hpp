#pragma once
#include <filesystem>
#include <memory>
#include <vector>
namespace beatrice {
class Stream {
    struct Impl;
    std::unique_ptr<Impl> impl;
public:
    struct Profile { double phone=0,pitch=0,vocoder=0,synth=0; size_t frames=0; };
    Profile profile;
    explicit Stream(const std::filesystem::path& p,int speaker);
    ~Stream();
    void reset();
    std::vector<float> push(const float* x,int semitones=0);
    std::vector<float> push_batch(const float* x,size_t frames,int semitones=0);
};
}

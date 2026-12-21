#include "stream.hpp"
#include "model.hpp"
#include <deque>
#include <thread>
#include <condition_variable>
#include <mutex>
#include <exception>
#include <filesystem>
#include <streambuf>
#include <sstream>
#include <array>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif
namespace beatrice {
struct Stream::Impl {
    PhoneEngine phone;
    PitchEngine pitch;
    Voc voc;
    Synth synth;
    std::deque<float> audio = std::deque<float>(200, 0);
    std::deque<V> phones;
    std::deque<PF> pitches;
    std::deque<float> energies;
    size_t base = 0, pi = 0, ei = 0, ci = 0, ab = 0;
    V pa, pb, pc, phoneVec;
    std::array<float, 240> phoneInput{};
    float last = 0;
    size_t trim = 120;
    static std::ifstream open(const std::filesystem::path &p) {
        std::ifstream f(p, std::ios::binary);
        if (!f)
            throw std::runtime_error("Missing Beatrice weights");
        return f;
    }
#ifdef _WIN32
    struct VoiceModule {
        HMODULE handle;
        explicit VoiceModule(const std::filesystem::path &p)
            : handle(LoadLibraryExW(p.c_str(), nullptr,
                                    LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)) {
            if (!handle)
                throw std::runtime_error("Cannot open voice DLL");
        }
        ~VoiceModule() { FreeLibrary(handle); }
        VoiceModule(const VoiceModule &) = delete;
        VoiceModule &operator=(const VoiceModule &) = delete;
    };
    struct ResourceBuffer : std::streambuf {
        ResourceBuffer(const void *data, std::size_t size) {
            auto *begin = const_cast<char *>(static_cast<const char *>(data));
            setg(begin, begin, begin + size);
        }
    };
#endif
  public:
    Profile profile;
    static PhoneEngine loadPhone(const std::filesystem::path &p) {
        auto f = open(p / "phone.weights");
        return PhoneEngine(f);
    }
    static PitchEngine loadPitch(const std::filesystem::path &p) {
        auto f = open(p / "pitch.weights");
        return PitchEngine(f);
    }
    static Voc loadVoc(const std::filesystem::path &p, int speaker) {
        if (speaker >= 0) {
            const auto shared = p / "vocoder-shared-v1.weights";
            if (std::filesystem::exists(shared)) {
                constexpr size_t total = 17465356;
                constexpr std::array<std::pair<size_t, size_t>, 5> ranges{{
                    {595968, 1024}, {2700800, 393216}, {4449288, 393216},
                    {6197776, 393216}, {7946264, 393216}
                }};
                auto common = open(shared);
                auto specific = open(p / ("speaker-" + std::to_string(speaker) + ".weights"));
                std::string data(total, '\0');
                if (!common.read(data.data(), total) || common.peek() != EOF)
                    throw std::runtime_error("Invalid shared vocoder size");
                for (auto [offset, size] : ranges)
                    if (!specific.read(data.data() + offset, size))
                        throw std::runtime_error("Truncated speaker weights");
                if (specific.peek() != EOF)
                    throw std::runtime_error("Invalid speaker weights size");
                std::istringstream f(std::move(data), std::ios::binary | std::ios::in);
                return Voc(f);
            }
            auto f = open(p / ("vocoder-" + std::to_string(speaker) + ".weights"));
            return Voc(f);
        }
#ifdef _WIN32
        VoiceModule module(p);
        auto resource = FindResourceW(module.handle, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
        auto loaded = resource ? LoadResource(module.handle, resource) : nullptr;
        auto data = loaded ? LockResource(loaded) : nullptr;
        auto size = resource ? SizeofResource(module.handle, resource) : 0;
        if (!data || !size)
            throw std::runtime_error("Missing voice resource");
        ResourceBuffer buffer(data, size);
        std::istream f(&buffer);
        return Voc(f);
#else
        throw std::runtime_error("Voice DLLs require Windows");
#endif
    }
    explicit Impl(const std::filesystem::path &p, int speaker)
        : phone(loadPhone(speaker < 0 ? p.parent_path().parent_path() / "engine" : p)),
          pitch(loadPitch(speaker < 0 ? p.parent_path().parent_path() / "engine" : p)),
          voc(loadVoc(p, speaker)), synth(voc.window) {
        worker = std::thread([this] { loop(); });
    }
    void reset() {
        phone.embed.reset();
        for (auto &b : phone.blocks) {
            b.att.reset();
            b.dw.reset();
        }
        pitch.emb.reset();
        for (auto &b : pitch.blocks)
            b.dw.reset();
        std::fill(pitch.pr.begin(), pitch.pr.end(), 0);
        std::fill(pitch.pi.begin(), pitch.pi.end(), 0);
        for (auto *stack : {&voc.pre, &voc.ir, &voc.ap, &voc.post}) {
            stack->embed.reset();
            for (auto &b : stack->blocks)
                b.dw.reset();
        }
        synth = Synth(voc.window);
        audio.assign(200, 0);
        phones.clear();
        pitches.clear();
        energies.clear();
        base = pi = ei = ci = ab = 0;
        pa.clear();
        pb.clear();
        pc.clear();
        last = 0;
        trim = 120;
        profile = {};
    }
    std::mutex workerMutex;
    std::condition_variable workerCv;
    bool pending = false, done = true, stop = false;
    std::exception_ptr error;
    double pitchTime = 0;
    std::thread worker;
    void pitchWork() {
        auto t = std::chrono::steady_clock::now();
        while (ei * 160 + 560 <= ab + audio.size()) {
            auto i = ei++ * 160 - ab;
            std::array<float, 560> w;
            std::copy_n(audio.begin() + i, 560, w.begin());
            float e = 0;
            for (int j = 0; j < 560; j++) {
                const float c = pitch.energyCos[j];
                e += w[j] * w[j] * c * c;
            }
            energies.push_back(.5f * log10f(std::max(e, 1e-3f)));
            V logits;
            if (pitch.run(w.data(), logits))
                pitches.push_back(sample(std::move(logits)));
        }
        pitchTime =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
    }
    void loop() {
        std::unique_lock<std::mutex> lock(workerMutex);
        for (;;) {
            workerCv.wait(lock, [&] { return pending || stop; });
            if (stop)
                return;
            pending = false;
            lock.unlock();
            try {
                pitchWork();
            } catch (...) {
                error = std::current_exception();
            }
            lock.lock();
            done = true;
            workerCv.notify_all();
        }
    }
    ~Impl() {
        {
            std::lock_guard<std::mutex> lock(workerMutex);
            stop = true;
        }
        workerCv.notify_all();
        if (worker.joinable())
            worker.join();
    }
    V push(const float *x, int semitones, size_t frames=1) {
        audio.insert(audio.end(), x, x + 160*frames);
        V out;
        using Clock = std::chrono::steady_clock;
        auto t = Clock::now();
        auto ms = [&] {
            auto now = Clock::now();
            double d = std::chrono::duration<double, std::milli>(now - t).count();
            t = now;
            return d;
        };
        profile.frames += frames;
        {
            std::lock_guard<std::mutex> lock(workerMutex);
            done = false;
            pending = true;
            error = nullptr;
        }
        workerCv.notify_one();
        std::exception_ptr phoneError;
        try {
            while (pi * 160 + 400 <= ab + audio.size()) {
                auto i = pi++ * 160 + 160 - ab;
                // deque storage is chunked: copy via iterators, never
                // assume 240 contiguous floats at &audio[i].
                std::copy_n(audio.begin() + i, 240, phoneInput.begin());
                phone.runInto(phoneInput.data(), phoneVec);
                phones.push_back(phoneVec);
            }
        } catch (...) {
            phoneError = std::current_exception();
        }
        profile.phone += ms();
        {
            std::unique_lock<std::mutex> lock(workerMutex);
            workerCv.wait(lock, [&] { return done; });
        }
        if (phoneError)
            std::rethrow_exception(phoneError);
        if (error)
            std::rethrow_exception(error);
        profile.pitch += pitchTime;
        ms();
        auto reflect = [](size_t i, size_t d) { return i >= d ? i - d : d - i; };
        while (ci < pi && reflect(ci, 2) < base + pitches.size() &&
               reflect(ci, 1) < base + energies.size()) {
            auto i = ci++;
            const auto &p = pitches.at(reflect(i, 2) - base);
            V feat = {energies.at(reflect(i, 1) - base), p.feat[0], p.feat[1], p.feat[2]};
            V a, b, c;
            bool ready = voc.run(
                voc.condition(phones.front(), std::clamp(p.bin + 8 * semitones, 1, 447), feat), a,
                b, c);
            profile.vocoder += ms();
            if (ready) {
                float f =
                    55 *
                    exp2f(std::clamp(pitches.at(i - 2 - base).bin + 8 * semitones, 1, 447) / 96.f);
                if (!pa.empty()) {
                    auto y = synth.run(pa, pb, pc, last, f);
                    for (float v : y) {
                        if (!std::isfinite(v))
                            throw std::runtime_error("Nonfinite Beatrice output");
                        if (trim)
                            --trim;
                        else
                            out.push_back(v);
                    }
                    profile.synth += ms();
                }
                pa = std::move(a);
                pb = std::move(b);
                pc = std::move(c);
                last = f;
            }
            phones.pop_front();
            profile.vocoder += ms();
        }
        while (base + 2 < ci) {
            pitches.pop_front();
            energies.pop_front();
            ++base;
        }
        auto keep = std::min(pi * 160 + 160, ei * 160);
        while (ab < keep) {
            audio.pop_front();
            ++ab;
        }
        return out;
    }
};
Stream::Stream(const std::filesystem::path &p, int speaker)
    : impl(std::make_unique<Impl>(p, speaker)) {}
Stream::~Stream() = default;
void Stream::reset() {
    impl->reset();
    profile = {};
}
std::vector<float> Stream::push(const float *x, int semitones) {
    impl->profile = profile;
    auto y = impl->push(x, semitones);
    profile = impl->profile;
    return y;
}
std::vector<float> Stream::push_batch(const float *x,size_t frames,int semitones) {
    if (frames == 0 || frames > 32 || !x)
        throw std::invalid_argument("Invalid Beatrice batch");
    impl->profile = profile;
    auto y = impl->push(x, semitones, frames);
    profile = impl->profile;
    return y;
}
} // namespace beatrice

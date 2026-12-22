// cablebench: minimal WASAPI player/recorder for virtual-cable latency
// measurement (companion of tools/cable-latency-bench.py; build with any
// Windows SDK/MinGW: -lole32 -luuid -lpropsys -loleaut32, reuse of
// platform/windows/windows-wasapi-format.hpp). No admin needed:
// reads/writes ordinary shared-mode MMDevice endpoints by friendly-name
// substring. Usage:
//   cablebench gen    <out.wav> <seconds> <rate> <period-ms>
//   cablebench play   <device-substring> <in.wav>
//   cablebench record <device-substring> <out.wav> <seconds> [rate]
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#ifndef INITGUID
#define INITGUID 1
#endif
#include <propkey.h>
#include <functiondiscoverykeys_devpkey.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <cmath>
#include "windows-wasapi-format.hpp"
using namespace voracle::wasapi;

static bool containsCI(const std::wstring &hay, const wchar_t *needle) {
    if (!needle || !*needle) return true;
    const std::wstring h = [&]{ std::wstring r = hay; for (auto &c : r) c = towlower(c); return r; }();
    std::wstring n = needle; for (auto &c : n) c = towlower(c);
    return h.find(n) != std::wstring::npos;
}

// --- tiny PCM16 mono WAV io -------------------------------------------------
static bool readWav16(const char *path, std::vector<float> &out, int &rate) {
    FILE *f = std::fopen(path, "rb");
    if (!f) return false;
    char hdr[44];
    if (std::fread(hdr, 1, 44, f) != 44 || std::memcmp(hdr, "RIFF", 4) || std::memcmp(hdr + 8, "WAVE", 4)) { std::fclose(f); return false; }
    const unsigned b0 = (unsigned char)hdr[24], b1 = (unsigned char)hdr[25],
                   b2 = (unsigned char)hdr[26], b3 = (unsigned char)hdr[27];
    rate = int(b0 | (b1 << 8) | (b2 << 16) | (b3 << 24));
    std::vector<short> s;
    short v;
    while (std::fread(&v, 2, 1, f) == 1) s.push_back(v);
    std::fclose(f);
    out.resize(s.size());
    for (size_t i = 0; i < s.size(); ++i) out[i] = s[i] / 32768.f;
    return true;
}
static void writeWav16(const char *path, const std::vector<float> &x, int rate) {
    FILE *f = std::fopen(path, "wb");
    if (!f) return;
    auto put32 = [&](unsigned v){ unsigned char b[4] = {unsigned(v), unsigned(v>>8), unsigned(v>>16), unsigned(v>>24)}; std::fwrite(b, 1, 4, f); };
    auto put16 = [&](unsigned v){ unsigned char b[2] = {unsigned(v), unsigned(v>>8)}; std::fwrite(b, 1, 2, f); };
    const unsigned data = unsigned(x.size() * 2);
    std::fwrite("RIFF", 1, 4, f); put32(36 + data); std::fwrite("WAVEfmt ", 1, 8, f);
    put32(16); put16(1); put16(1); put32(rate); put32(rate * 2); put16(2); put16(16);
    std::fwrite("data", 1, 4, f); put32(data);
    for (float v : x) { const short s = short(std::lround(std::max(-1.f, std::min(1.f, v)) * 32767.f)); std::fwrite(&s, 2, 1, f); }
    std::fclose(f);
}

// --- endpoint activation by friendly-name substring -------------------------
static IMMDevice *activateByNameOnce(IMMDeviceEnumerator *en, EDataFlow flow, const wchar_t *substr);

static IMMDevice *activateByName(IMMDeviceEnumerator *en, EDataFlow flow, const wchar_t *substr) {
    // Virtual endpoints can lag behind driver wake-up (first client to
    // open the pair activates the engine): retry briefly instead of
    // failing on the first enumeration.
    for (int attempt = 0; attempt < 6; ++attempt) {
        IMMDevice *dev = activateByNameOnce(en, flow, substr);
        if (dev) return dev;
        if (attempt + 1 < 6) Sleep(400);
    }
    return nullptr;
}

static IMMDevice *activateByNameOnce(IMMDeviceEnumerator *en, EDataFlow flow, const wchar_t *substr) {
    IMMDeviceCollection *col = nullptr;
    // Prefer ACTIVE endpoints (the live graph); fall back to any state
    // only when nothing ACTIVE matches (a virtual pair can sit inactive
    // until some client opens the driver -- activating wakes it).
    const DWORD allStates = DEVICE_STATE_ACTIVE | DEVICE_STATE_DISABLED |
                            DEVICE_STATE_NOTPRESENT | DEVICE_STATE_UNPLUGGED;
    (void)allStates;
    const HRESULT enumHr = en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &col);
    if (FAILED(enumHr) || !col) {
        std::fprintf(stderr, "[cablebench] EnumAudioEndpoints failed 0x%08lX\n", (unsigned long)enumHr);
        return nullptr;
    }
    UINT count = 0;
    const HRESULT cntHr = col->GetCount(&count);
    std::fprintf(stderr, "[cablebench] %s endpoints: countHr=0x%08lX count=%u\n",
                 flow == eCapture ? "capture" : "render", (unsigned long)cntHr, count);
    if (FAILED(cntHr)) { col->Release(); return nullptr; }
    IMMDevice *found = nullptr;
    for (UINT i = 0; i < count; ++i) {
        IMMDevice *dev = nullptr;
        const HRESULT itemHr = col->Item(i, &dev);
        if (FAILED(itemHr) || !dev) {
            std::fprintf(stderr, "[cablebench] Item(%u) failed 0x%08lX\n", i, (unsigned long)itemHr);
            continue;
        }
        IPropertyStore *store = nullptr;
        DWORD devState = 0;
        dev->GetState(&devState);
        std::wstring name;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &store))) {
            PROPVARIANT pv{}; 
            if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal)
                name = pv.pwszVal;
            PropVariantClear(&pv);
            store->Release();
        }
        std::fprintf(stderr, "[cablebench] %s endpoint [state=0x%lx]: %ls\n",
                     flow == eCapture ? "capture" : "render", (unsigned long)devState,
                     name.empty() ? L"(unnamed)" : name.c_str());
        if (!found && containsCI(name, substr)) found = dev;
        else if (dev != found) dev->Release();
    }
    col->Release();
    return found;
}

struct Client {
    IAudioClient *client = nullptr;
    DecodedFormat fmt;
    WAVEFORMATEX *mix = nullptr;
    ~Client() { if (client) client->Release(); if (mix) CoTaskMemFree(mix); }
};

static bool openClient(IMMDeviceEnumerator *en, EDataFlow flow, const wchar_t *substr, Client &c) {
    IMMDevice *dev = activateByName(en, flow, substr);
    if (!dev) { std::fprintf(stderr, "[cablebench] no endpoint matching substring\n"); return false; }
    HRESULT hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&c.client));
    dev->Release();
    if (FAILED(hr) || !c.client) { std::fprintf(stderr, "[cablebench] Activate failed 0x%08lX\n", (unsigned long)hr); return false; }
    hr = c.client->GetMixFormat(&c.mix);
    if (FAILED(hr) || !c.mix) { std::fprintf(stderr, "[cablebench] GetMixFormat failed\n"); return false; }
    WAVEFORMATEX *m = c.mix;
    const std::uint8_t *ext = nullptr;
    if (m->cbSize >= 22) ext = reinterpret_cast<const std::uint8_t *>(m + 1);
    c.fmt = decodeMixFormat(m->wFormatTag, m->nChannels, m->nSamplesPerSec, m->nBlockAlign,
                            m->wBitsPerSample, m->cbSize, ext);
    if (!c.fmt.supported()) { std::fprintf(stderr, "[cablebench] unsupported mix format\n"); return false; }
    return true;
}

static int doGen(const char *path, double seconds, int rate, double periodMs) {
    std::vector<float> x(size_t(seconds * rate), 0.f);
    const long step = long(rate * periodMs / 1000.0);
    for (long i = step / 2; i < (long)x.size(); i += step) x[size_t(i)] = 0.5f;
    writeWav16(path, x, rate);
    return 0;
}

static int doPlay(const wchar_t *substr, const char *wavPath) {
    std::vector<float> x; int rate = 0;
    if (!readWav16(wavPath, x, rate)) { std::fprintf(stderr, "[cablebench] cannot read %s\n", wavPath); return 1; }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en)))) return 1;
    Client c;
    if (!openClient(en, eRender, substr, c)) return 1;
    HRESULT hr = c.client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, c.mix, nullptr);
    if (FAILED(hr)) { std::fprintf(stderr, "[cablebench] Initialize(render) 0x%08lX\n", (unsigned long)hr); return 1; }
    IAudioRenderClient *rc = nullptr;
    hr = c.client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&rc));
    if (FAILED(hr)) return 1;
    UINT32 bufFrames = 0;
    hr = c.client->GetBufferSize(&bufFrames);
    if (FAILED(hr)) return 1;
    // Resample wav(rate) -> mix rate with linear interpolation (bench only).
    std::vector<float> src = x;
    if (rate != int(c.mix->nSamplesPerSec)) {
        std::vector<float> r(size_t(x.size() * double(c.mix->nSamplesPerSec) / rate));
        for (size_t i = 0; i < r.size(); ++i) {
            const double pos = double(i) * rate / c.mix->nSamplesPerSec;
            const size_t j = size_t(pos);
            const float a = j < src.size() ? src[j] : 0.f;
            const float b = (j + 1) < src.size() ? src[j + 1] : 0.f;
            r[i] = a + float(pos - double(j)) * (b - a);
        }
        src.swap(r);
    }
    BYTE *data = nullptr;
    hr = rc->GetBuffer(bufFrames, &data);
    if (SUCCEEDED(hr) && data) { std::memset(data, 0, size_t(bufFrames) * c.fmt.blockAlign); rc->ReleaseBuffer(bufFrames, 0); }
    hr = c.client->Start();
    if (FAILED(hr)) return 1;
    size_t sent = 0;
    std::vector<float> chunk(4096);
    while (sent < src.size()) {
        UINT32 padding = 0;
        hr = c.client->GetCurrentPadding(&padding);
        if (FAILED(hr)) break;
        const UINT32 freeF = padding <= bufFrames ? bufFrames - padding : 0;
        if (!freeF) { Sleep(1); continue; }
        const size_t n = std::min<size_t>(std::min<size_t>(freeF, src.size() - sent), chunk.size());
        hr = rc->GetBuffer(UINT32(n), &data);
        if (FAILED(hr) || !data) { Sleep(1); continue; }
        encodeMono(c.fmt, src.data() + sent, n, data);
        hr = rc->ReleaseBuffer(UINT32(n), 0);
        if (FAILED(hr)) break;
        sent += n;
    }
    // Drain.
    for (int i = 0; i < 200; ++i) {
        UINT32 padding = 0;
        if (FAILED(c.client->GetCurrentPadding(&padding)) || padding == 0) break;
        Sleep(1);
    }
    c.client->Stop();
    std::fprintf(stderr, "[cablebench] played %zu samples -> %ls\n", sent, substr);
    rc->Release(); en->Release(); CoUninitialize();
    return 0;
}

static int doRecord(const wchar_t *substr, const char *wavPath, double seconds) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en)))) return 1;
    Client c;
    if (!openClient(en, eCapture, substr, c)) return 1;
    HRESULT hr = c.client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, c.mix, nullptr);
    if (FAILED(hr)) { std::fprintf(stderr, "[cablebench] Initialize(capture) 0x%08lX\n", (unsigned long)hr); return 1; }
    IAudioCaptureClient *cc = nullptr;
    hr = c.client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&cc));
    if (FAILED(hr)) return 1;
    hr = c.client->Start();
    if (FAILED(hr)) return 1;
    std::vector<float> out;
    const auto t0 = GetTickCount64();
    const unsigned long long ms = (unsigned long long)(seconds * 1000.0);
    std::vector<float> mono;
    while (GetTickCount64() - t0 < ms) {
        UINT pending = 0;
        hr = cc->GetNextPacketSize(&pending);
        if (FAILED(hr) || pending == 0) { Sleep(1); continue; }
        BYTE *data = nullptr; UINT frames = 0; DWORD flags = 0;
        hr = cc->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
        if (FAILED(hr)) { Sleep(1); continue; }
        if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data && frames > 0) {
            mono.resize(frames);
            decodeMono(c.fmt, data, frames, mono.data());
            out.insert(out.end(), mono.begin(), mono.end());
        } else {
            out.insert(out.end(), frames, 0.f);
        }
        cc->ReleaseBuffer(frames);
    }
    c.client->Stop();
    writeWav16(wavPath, out, int(c.mix->nSamplesPerSec));
    std::fprintf(stderr, "[cablebench] recorded %zu samples @%u Hz -> %s\n",
                 out.size(), unsigned(c.mix->nSamplesPerSec), wavPath);
    cc->Release(); en->Release(); CoUninitialize();
    return 0;
}


// Round-trip in one process: capture starts first; playback of `wav`
// starts after exactly `delayMs` of captured audio has been received.
// The played signal's first burst therefore lands at
// delaySamples + burstOffset in the recording, so the one-way chain
// delay is recoverable to within one device period.
static int doRoundtrip(const wchar_t *playSub, const wchar_t *recSub,
                       const char *wavPath, const char *outPath,
                       double seconds, double delayMs) {
    std::vector<float> x; int rate = 0;
    if (!readWav16(wavPath, x, rate)) { std::fprintf(stderr, "[cablebench] cannot read %s\n", wavPath); return 1; }
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en)))) return 1;
    Client cap, ren;
    if (!openClient(en, eCapture, recSub, cap)) return 1;
    if (!openClient(en, eRender, playSub, ren)) return 1;
    // Capture up first.
    HRESULT hr = cap.client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, cap.mix, nullptr);
    if (FAILED(hr)) { std::fprintf(stderr, "[cablebench] Initialize(capture) 0x%08lX\n", (unsigned long)hr); return 1; }
    IAudioCaptureClient *cc = nullptr;
    hr = cap.client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&cc));
    if (FAILED(hr)) return 1;
    hr = cap.client->Start();
    if (FAILED(hr)) return 1;
    // Render prepared but not started until the delay has been captured.
    hr = ren.client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, ren.mix, nullptr);
    if (FAILED(hr)) { std::fprintf(stderr, "[cablebench] Initialize(render) 0x%08lX\n", (unsigned long)hr); return 1; }
    IAudioRenderClient *rc = nullptr;
    hr = ren.client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(&rc));
    if (FAILED(hr)) return 1;
    UINT32 renBuf = 0;
    hr = ren.client->GetBufferSize(&renBuf);
    if (FAILED(hr)) return 1;
    // Resample played wav to the render mix rate (linear; bench only).
    std::vector<float> src = x;
    const int renRate = int(ren.mix->nSamplesPerSec);
    if (rate != renRate) {
        std::vector<float> r(size_t(x.size() * double(renRate) / rate));
        for (size_t i = 0; i < r.size(); ++i) {
            const double pos = double(i) * rate / renRate;
            const size_t j = size_t(pos);
            const float a = j < src.size() ? src[j] : 0.f;
            const float b = (j + 1) < src.size() ? src[j + 1] : 0.f;
            r[i] = a + float(pos - double(j)) * (b - a);
        }
        src.swap(r);
    }
    BYTE *data = nullptr;
    hr = rc->GetBuffer(renBuf, &data);
    if (SUCCEEDED(hr) && data) { std::memset(data, 0, size_t(renBuf) * ren.fmt.blockAlign); rc->ReleaseBuffer(renBuf, 0); }

    const long long capRate = cap.mix->nSamplesPerSec;
    const long long delaySamples = (long long)(delayMs * double(capRate) / 1000.0);
    const long long totalSamples = (long long)(seconds * double(capRate));
    std::vector<float> captured;
    captured.reserve(size_t(totalSamples));
    std::vector<float> mono;
    size_t sent = 0;
    bool playing = false;
    long long playStartCaptureSamples = -1;
    while ((long long)captured.size() < totalSamples) {
        // Drain capture.
        for (;;) {
            UINT pending = 0;
            hr = cc->GetNextPacketSize(&pending);
            if (FAILED(hr) || pending == 0) break;
            BYTE *cdata = nullptr; UINT frames = 0; DWORD flags = 0;
            hr = cc->GetBuffer(&cdata, &frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) break;
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && cdata && frames > 0) {
                mono.resize(frames);
                decodeMono(cap.fmt, cdata, frames, mono.data());
                captured.insert(captured.end(), mono.begin(), mono.end());
            } else {
                captured.insert(captured.end(), frames, 0.f);
            }
            cc->ReleaseBuffer(frames);
            if ((long long)captured.size() >= totalSamples) break;
        }
        if (!playing && (long long)captured.size() >= delaySamples) {
            hr = ren.client->Start();
            if (FAILED(hr)) { std::fprintf(stderr, "[cablebench] render Start 0x%08lX\n", (unsigned long)hr); return 1; }
            playing = true;
            playStartCaptureSamples = (long long)captured.size();
        }
        if (playing && sent < src.size()) {
            UINT32 padding = 0;
            hr = ren.client->GetCurrentPadding(&padding);
            if (SUCCEEDED(hr)) {
                const UINT32 freeF = padding <= renBuf ? renBuf - padding : 0;
                if (freeF > 0) {
                    const size_t n = std::min<size_t>(std::min<size_t>(freeF, src.size() - sent), 8192);
                    hr = rc->GetBuffer(UINT32(n), &data);
                    if (SUCCEEDED(hr) && data) {
                        encodeMono(ren.fmt, src.data() + sent, n, data);
                        rc->ReleaseBuffer(UINT32(n), 0);
                        sent += n;
                    }
                }
            }
        }
        if ((long long)captured.size() >= totalSamples) break;
        Sleep(1);
    }
    // Drain render playback briefly so the tail lands in the recording.
    if (playing) {
        for (int i = 0; i < 300; ++i) {
            UINT32 padding = 0;
            if (FAILED(ren.client->GetCurrentPadding(&padding)) || padding == 0) break;
            Sleep(1);
        }
        ren.client->Stop();
    }
    cap.client->Stop();
    writeWav16(outPath, captured, int(capRate));
    std::fprintf(stderr,
                 "[cablebench] roundtrip captured=%zu capRate=%lld playStartCaptureSamples=%lld sent=%zu -> %s\n",
                 captured.size(), capRate, playStartCaptureSamples, sent, outPath);
    if (cc) cc->Release();
    if (rc) rc->Release();
    en->Release(); CoUninitialize();
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: cablebench gen|play|record ...\n"); return 2; }
    if (!std::strcmp(argv[1], "gen") && argc == 6)
        return doGen(argv[2], std::atof(argv[3]), std::atoi(argv[4]), std::atof(argv[5]));
    if (!std::strcmp(argv[1], "play") && argc == 4) {
        std::wstring sub(argv[2], argv[2] + std::strlen(argv[2]));
        // argv is narrow (local codepage); device names here are ASCII.
        std::wstring wsub;
        for (char ch : sub) wsub += wchar_t((unsigned char)ch);
        return doPlay(wsub.c_str(), argv[3]);
    }
    if (!std::strcmp(argv[1], "roundtrip") && argc == 8) {
        std::wstring wplay, wrec;
        for (char ch : std::string(argv[2])) wplay += wchar_t((unsigned char)ch);
        for (char ch : std::string(argv[3])) wrec += wchar_t((unsigned char)ch);
        return doRoundtrip(wplay.c_str(), wrec.c_str(), argv[4], argv[5],
                           std::atof(argv[6]), std::atof(argv[7]));
    }
    if (!std::strcmp(argv[1], "record") && argc == 5) {
        std::wstring wsub;
        for (char ch : std::string(argv[2])) wsub += wchar_t((unsigned char)ch);
        return doRecord(wsub.c_str(), argv[3], std::atof(argv[4]));
    }
    std::fprintf(stderr, "usage: cablebench gen <out.wav> <sec> <rate> <period-ms>\n"
                         "       cablebench play <device-substring> <in.wav>\n"
                         "       cablebench record <device-substring> <out.wav> <sec>\n"
                         "       cablebench roundtrip <play-sub> <rec-sub> <in.wav> <out.wav> <sec> <delay-ms>\n");
    return 2;
}

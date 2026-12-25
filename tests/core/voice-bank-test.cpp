// Voice bank index validation: the file comes from the network.
// Usage: voice-bank-test
#include "voice-bank.hpp"

#include <iostream>
#include <string>

static int failures = 0;
static void check(bool cond, const char *what) {
    std::cout << (cond ? "ok: " : "FAIL: ") << what << "\n";
    failures += !cond;
}

static const std::string kHash(64, 'a');
static std::string file(const std::string &name, const std::string &size) {
    return "{\"file\":\"" + name + "\",\"size\":" + size + ",\"sha256\":\"" + kHash + "\"}";
}
static std::string voice(const std::string &id, const std::string &model = "speaker-3.weights",
                         const std::string &pitch = "5", const std::string &portraitSize = "40") {
    return "{\"id\":\"" + id + "\",\"label\":\"Nadia\",\"gender\":\"f\",\"speaker\":3,\"pitch\":" + pitch +
           ",\"model\":" + file(model, "1573888") + ",\"preview\":" + file("preview-3.wav", "2000") +
           ",\"portrait\":{\"offset\":60,\"size\":" + portraitSize + "}}";
}
static std::string index(const std::string &voices, const std::string &vocoder = "vocoder-shared-v1.weights") {
    return "{\"schema_version\":1,\"shared\":[" + file("phone.weights", "14541440") + "," +
           file("pitch.weights", "7019116") + "," + file(vocoder, "17465356") +
           "],\"portraits\":" + file("portraits.bin", "100") + ",\"voices\":[" + voices + "]}";
}

int main() {
    using namespace voracle::core;
    BankIndex b;
    check(parseBankIndex(index(voice("nadia")), b), "valid index accepted");
    check(b.voices.size() == 1 && b.voices[0].id == "cloud:nadia" && b.voices[0].female &&
              b.voices[0].speaker == 3 && b.voices[0].pitch == 5 && b.shared.size() == 3,
          "fields read back");
    const auto rejected = [&b](const std::string &json, const char *what) {
        check(!parseBankIndex(json, b) && b.voices.size() == 1, what);
    };
    rejected("", "empty text rejected");
    rejected("<html>404</html>", "web page rejected");
    rejected(index(""), "empty voice list rejected");
    rejected(index(voice("nadia") + "," + voice("nadia")), "duplicate id rejected");
    rejected(index(voice("../nadia")), "unsafe id rejected");
    rejected(index(voice("nadia", "../speaker-3.weights")), "path in a file name rejected");
    rejected(index(voice("nadia", "speaker-4.weights")), "speaker file mismatch rejected");
    rejected(index(voice("nadia", "speaker-3.weights", "40")), "pitch out of range rejected");
    rejected(index(voice("nadia", "speaker-3.weights", "1.5")), "fractional pitch rejected");
    rejected(index(voice("nadia", "speaker-3.weights", "5", "41")), "portrait past the end rejected");
    rejected(index(voice("nadia"), "vocoder.weights"), "unknown shared file rejected");
    check(sha256File("no-such-file").empty(), "missing file has no digest");
    std::cout << (failures ? "voice-bank-test: FAIL\n" : "voice-bank-test: PASS\n");
    return failures ? 1 : 0;
}

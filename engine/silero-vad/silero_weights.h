#pragma once
// Accessor for the generated Silero VAD weight blob (see silero_weights.cpp,
// produced by generate_weights.py from the pinned v5.1.2 ONNX model).
const float* sileroWeights();
// Float offsets into sileroWeights(), in extraction order:
inline constexpr int kBasisOff = 0;        // (258,256) STFT basis, row-major
inline constexpr int kEnc0WOff = 66048;    // (128,129,3)
inline constexpr int kEnc0BOff = 115584;   // (128)
inline constexpr int kEnc1WOff = 115712;   // (64,128,3)
inline constexpr int kEnc1BOff = 140288;   // (64)
inline constexpr int kEnc2WOff = 140352;   // (64,64,3)
inline constexpr int kEnc2BOff = 152640;   // (64)
inline constexpr int kEnc3WOff = 152704;   // (128,64,3)
inline constexpr int kEnc3BOff = 177280;   // (128)
inline constexpr int kLstmWihOff = 177408; // (512,128)
inline constexpr int kLstmBihOff = 242944; // (512)
inline constexpr int kLstmWhhOff = 243456; // (512,128)
inline constexpr int kLstmBhhOff = 308992; // (512)
inline constexpr int kDecWOff = 309504;    // (128)
inline constexpr int kDecBOff = 309632;    // (1)
inline constexpr int kWeightsTotal = 309633;

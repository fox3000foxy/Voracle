#include "biquad.h"
#include <algorithm>
#include <cmath>

namespace voracle::audio {
namespace { constexpr double kPi = 3.14159265358979323846; }
bool Biquad::configure(double sr, const FilterSettings& s) noexcept {
  if (!std::isfinite(sr) || sr <= 0.0 || !std::isfinite(s.frequency_hz) ||
      s.frequency_hz <= 0.0 || s.frequency_hz >= sr * 0.5 ||
      !std::isfinite(s.q) || s.q <= 0.0 || !std::isfinite(s.gain_db) ||
      std::abs(s.gain_db) > 36.0) return false;
  const double w = 2.0 * kPi * s.frequency_hz / sr;
  const double cs = std::cos(w), sn = std::sin(w);
  const double alpha = sn / (2.0 * s.q);
  const double A = std::pow(10.0, s.gain_db / 40.0);
  double b0, b1, b2, a0, a1, a2;
  switch (s.type) {
    case FilterType::LowPass:
      b0 = (1-cs)*0.5; b1 = 1-cs; b2 = b0;
      a0 = 1+alpha; a1 = -2*cs; a2 = 1-alpha; break;
    case FilterType::HighPass:
      b0 = (1+cs)*0.5; b1 = -(1+cs); b2 = b0;
      a0 = 1+alpha; a1 = -2*cs; a2 = 1-alpha; break;
    case FilterType::BandPass:
      b0 = alpha; b1 = 0; b2 = -alpha;
      a0 = 1+alpha; a1 = -2*cs; a2 = 1-alpha; break;
    case FilterType::Notch:
      b0 = 1; b1 = -2*cs; b2 = 1;
      a0 = 1+alpha; a1 = -2*cs; a2 = 1-alpha; break;
    case FilterType::Peak:
      b0 = 1+alpha*A; b1 = -2*cs; b2 = 1-alpha*A;
      a0 = 1+alpha/A; a1 = -2*cs; a2 = 1-alpha/A; break;
    case FilterType::LowShelf:
    case FilterType::HighShelf: {
      // RBJ shelf equation with slope S=1; Q is intentionally not used for shelves.
      const double shelf_alpha = sn * std::sqrt(2.0) * 0.5;
      const double root = 2*std::sqrt(A)*shelf_alpha;
      if (s.type == FilterType::LowShelf) {
        b0 = A*((A+1)-(A-1)*cs+root);
        b1 = 2*A*((A-1)-(A+1)*cs);
        b2 = A*((A+1)-(A-1)*cs-root);
        a0 = (A+1)+(A-1)*cs+root;
        a1 = -2*((A-1)+(A+1)*cs);
        a2 = (A+1)+(A-1)*cs-root;
      } else {
        b0 = A*((A+1)+(A-1)*cs+root);
        b1 = -2*A*((A-1)+(A+1)*cs);
        b2 = A*((A+1)+(A-1)*cs-root);
        a0 = (A+1)-(A-1)*cs+root;
        a1 = 2*((A-1)-(A+1)*cs);
        a2 = (A+1)-(A-1)*cs-root;
      }
      break;
    }
    default: return false;
  }
  if (!std::isfinite(a0) || a0 == 0) return false;
  const double coeffs[] = {b0/a0,b1/a0,b2/a0,a1/a0,a2/a0};
  for (auto v: coeffs) if (!std::isfinite(v)) return false;
  b0_=coeffs[0]; b1_=coeffs[1]; b2_=coeffs[2];
  a1_=coeffs[3]; a2_=coeffs[4]; reset(); return true;
}
float Biquad::process(float x) noexcept {
  const double y=b0_*x+z1_;
  z1_=b1_*x-a1_*y+z2_;
  z2_=b2_*x-a2_*y;
  // Avoid subnormal slowdowns on some CPUs.
  if (std::abs(z1_)<1e-30) z1_=0;
  if (std::abs(z2_)<1e-30) z2_=0;
  return static_cast<float>(y);
}
void Biquad::process_in_place(float* x, std::size_t n) noexcept {
  if (!x) return;
  for (std::size_t i=0;i<n;++i) x[i]=process(x[i]);
}
}

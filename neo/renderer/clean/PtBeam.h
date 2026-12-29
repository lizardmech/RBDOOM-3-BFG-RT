// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace renderer_clean {
// Angular compression of the two Lambertian ray slopes by 1/sqrt(g).
// The distribution of power in slope space is g / (pi*(1+g*r^2)^2).
// On the unit hemisphere this multiplies radiance by
// g / (1 + (g-1)*sin^2(theta))^2. Its cosine-weighted integral is pi.
struct PtBeam {
  static constexpr float Wide = 120.f, Narrow = 15.f;
  static constexpr unsigned MaxRecoveryCode = 63u * 256u;
  // Low three bits are reserved for existing analytic history flags.
  uint32_t bits = 0;
  double transmission = 1;
  bool limited = false;

  // An explicit field uses the top bit (unreachable by the legacy 15 degree
  // minimum). The packed full angles are half-degree ticks. Store combined
  // gain in log2 steps so the 112-byte light and proposal weights are unchanged.
  static constexpr uint32_t Shaped = 0x80000000u;
  static constexpr float MaxField = 170.f;
  static constexpr double Rad = 3.14159265358979323846/360.;
  static float Tick(float degrees) { return std::round(degrees*2.f)*.5f; }
  static float MinField(float degrees) { return Tick(degrees)+1.f; }

  // Interpolate intensity in cosine space. A monotone Hermite core joins
  // a rational spill tail at 10% with matching derivative. The tail decays
  // faster for tight fields and has a finite radiance limit at grazing.
  struct Curve {
    double b, f, outer, middle, inner, k, db;
    Curve(double beam, double field) :
        b(std::cos(beam*Rad)), f(std::cos(field*Rad)),
        outer(.1/f), middle(.4/(b-f)), inner(.5/(1.-b)),
        k(.5*(middle/outer-1.)), db(std::min(middle,inner)) {}
    double Relative(double mu) const {
      if (mu <= f) {
        const double den = 1.+k*(1.-mu/f);
        return mu*outer/(den*den);
      }
      if (mu < b) {
        const double t = (mu-f)/(b-f);
        return .1 + (mu-f)*(middle + (1.-t)*t*(middle-db));
      }
      const double u = (1.-mu)/(1.-b);
      return 1.-(1.-mu)*(inner + u*(1.-u)*(inner-db));
    }
    // Integral of the tail and two cubics including the projected area.
    double Flux() const {
      const double tail = std::abs(k)<1.e-5 ? .5-k/3.+k*k/4. : (k-std::log1p(k))/(k*k);
      return .2*f*tail + .6*(b-f) + 1.5*(1.-b) +
          ((b-f)*(b-f)*(middle-db)+(1.-b)*(1.-b)*(db-inner))/6.;
    }

    // Average overlap of the two apertures over azimuth at fixed polar
    // angle. Integrate (1-x*cos(phi))_+ (1-y*sin(phi))_+ in one quadrant.
    static double Clear(double x, double y) {
      const double lo = x > 1. ? std::acos(1./x) : 0.;
      const double hi = y > 1. ? std::asin(1./y) : 90.*2.*Rad;
      if (lo >= hi) return 0.;
      const double a = std::sin(lo), z = std::sin(hi);
      return std::clamp((hi-lo-x*(z-a)+y*(std::cos(hi)-std::cos(lo))
          +.5*x*y*(z*z-a*a))/(180.*Rad),0.,1.);
    }
    static double DiscClear(double ratio) {
      const double x = std::min(1.,ratio);
      return (std::acos(x)-x*std::sqrt(1.-x*x))/(180.*Rad);
    }
    double Transmission(double w, double h, double d, bool disc) const {
      if (d <= 0.) return 1.;
      // Split at both angular knots and each aperture transition. A cosine
      // substitution flattens the integrand at both ends of each interval.
      if (disc) h = w;
      const double end = std::atan2(disc ? w : std::hypot(w,h),d);
      double edges[] = {0.,std::min(end,std::acos(b)),std::min(end,std::acos(f)),
                        std::atan2(w,d),std::atan2(h,d),
                        std::min(end,std::acos(f*(1.-1./std::max(k,1.)))),end};
      std::sort(edges,edges+7);
      double flux = 0.;
      constexpr int steps = 48;
      for (int j=1;j<7;++j) {
        const double half = .5*(edges[j]-edges[j-1]);
        if (half <= 0.) continue;
        for (int i=1;i<steps;++i) {
          const double t = (360.*Rad/steps)*i;
          const double angle = edges[j-1]+half*(1.-std::cos(t));
          const double shift = d*std::tan(angle);
          flux += (i%2 ? 4. : 2.)*half*std::sin(t)*std::sin(angle)*
              Relative(std::cos(angle))*(disc ? DiscClear(shift/w) : Clear(shift/w,shift/h));
        }
      }
      return std::clamp(flux*(2.*360.*Rad/(3.*steps))/Flux(),0.,1.);
    }
  };

  double shapedPeak = 0;
  double Peak() const { return bits & Shaped ? shapedPeak : 1. + double(bits >> 17) / 512.; }
  double Recovery() const {
    return bits & Shaped ? std::exp2((double((bits >> 3)&2047u)-32.)/160.) / shapedPeak :
        1. + double((bits >> 3) & 16383u) / 256.;
  }
  double Relative(double mu) const {
    if (bits & Shaped)
      return Curve(.5*((bits >> 23)&255u),.5*((bits >> 14)&511u)).Relative(mu);
    const double den = 1.+(Peak()-1.)*(1.-mu*mu);
    return mu/(den*den);
  }
  float Field() const {
    if (bits & Shaped) return .5f*((bits >> 14)&511u);
    double lo = 0., hi = 180.;
    for (int i=0;i<20;++i) {
      const double mid = (lo+hi)*.5;
      if (Relative(std::cos(mid*Rad)) > .1) lo=mid;
      else hi=mid;
    }
    return float(hi);
  }
  static bool Valid(uint32_t word) {
    if (word & 7u) return false;
    if (!(word & Shaped)) return ((word >> 3) & 16383u) <= MaxRecoveryCode;
    const unsigned b = (word >> 23)&255u, f = (word >> 14)&511u;
    return b >= 30 && b <= 240 && f >= b+2 && f <= 340;
  }

  // Exact diffuse view factor of equal, aligned parallel rectangles.
  // Compressing slopes is equivalent to shortening the gap. This computes
  // total escaped flux, never a receiver-specific visibility correction.
  static double Escaped(double width, double length, double gap) {
    if (gap <= 0.) return 1.;
    const double x = width/gap, y = length/gap;
    const double a = std::sqrt(1.+x*x), b = std::sqrt(1.+y*y);
    const double integral = .5*std::log1p(x*x*y*y/(1.+x*x+y*y))
        + x*(b*std::atan(x/b)-std::atan(x)) + y*(a*std::atan(y/a)-std::atan(y));
    return std::clamp((2./3.14159265358979323846)*integral/(x*y),0.,1.);
  }

  static PtBeam Evaluate(float degrees, float recoverPercent, float width, float length, float depth,
                         float field = 0, bool disc = false) {
    PtBeam beam;
    if (field > 0.f) {
      const float b = Tick(degrees), f = Tick(field);
      const Curve curve(b,f);
      beam.shapedPeak = 1./curve.Flux();
      beam.transmission = curve.Transmission(width,length,depth,disc);
      const double boost = .01*recoverPercent*(1.-beam.transmission) /
          std::max(beam.transmission,1.e-15);
      beam.limited = boost > 63.;
      const double gain = beam.shapedPeak*(1.+std::min(63.,boost));
      const auto code = uint32_t(std::clamp(32.+160.*std::log2(gain),0.,2047.));
      beam.bits = Shaped | (uint32_t(2*b)<<23) | (uint32_t(2*f)<<14) | (code<<3);
      return beam;
    }
    if (degrees < Wide) {
      // I(theta)/I(0) = cos(theta)/(1+(g-1)*sin^2(theta))^2.
      const double c = std::cos(std::max(Narrow,degrees)*(3.14159265358979323846/360.));
      const double excess = (std::sqrt(2.*c)-1.)/(1.-c*c);
      beam.bits = uint32_t(std::lround(512.*excess)) << 17;
    }
    const double gap = depth/std::sqrt(beam.Peak());
    if (disc) {
      // View factor between equal coaxial discs, rationalized for deep recesses.
      const double x = 2.*gap/width;
      beam.transmission = 2./(2.+x*x+x*std::sqrt(4.+x*x));
    } else beam.transmission = Escaped(width,length,gap);
    if (recoverPercent > 0.f && beam.transmission < 1.) {
      const double boost = .01*recoverPercent*(1.-beam.transmission) /
          std::max(beam.transmission,1.e-15);
      beam.limited = boost > 63.;
      // Round down so even 100% cannot produce extra integrated power.
      beam.bits |= uint32_t(std::min(63.,boost)*256.) << 3;
    }
    return beam;
  }
};
}

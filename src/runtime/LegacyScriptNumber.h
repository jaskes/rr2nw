#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace rr2nw {
inline std::string ScriptFloatExpression(double value) {
  if (!std::isfinite(value)) throw std::invalid_argument("non-finite script number");
  if (value == 0.) return "0.0";
  // The SCI lexer rounds after each decimal digit. Emit exact integers
  // with e0 (float tokens) and scale by powers of two in the VM instead.
  constexpr int bits = std::numeric_limits<double>::digits;
  int exponent;
  const double fraction = std::frexp(value, &exponent);
  const auto significand = static_cast<std::int64_t>(std::ldexp(fraction, bits));
  std::string expr = "(" + std::to_string(significand) + "e0";
  exponent -= bits;
  while (exponent != 0) {
    const int shift = (std::min)(std::abs(exponent), bits);
    expr += exponent < 0 ? "/" : "*";
    expr += std::to_string(std::int64_t{1} << shift) + "e0";
    exponent += exponent < 0 ? shift : -shift;
  }
  return expr + ")";
}
}

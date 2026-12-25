#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <iterator>
#include <string>

namespace MacishType::Windows {

// The most decimals a number box shows.
constexpr int c_MaxDecimals = 15;

// The shortest digits that read back as `value`, in fixed notation.
inline std::string ShortestText(double value) {
    char text[330]; // Room for any double.
    return std::string(text, std::to_chars(std::begin(text), std::end(text),
                                           value, std::chars_format::fixed)
                                 .ptr);
}

// How many decimals show `number` in full.
inline int DecimalsOf(double number) {
    std::string text = ShortestText(number);
    size_t point = text.find('.');
    return point == std::string::npos
               ? 0
               : static_cast<int>(text.size() - point - 1);
}

// How many show every one of `numbers` in full, up to c_MaxDecimals.
inline int DecimalsShowing(std::initializer_list<double> numbers) {
    int decimals = 0;
    for (double number : numbers) {
        decimals = std::max(decimals, DecimalsOf(number));
    }
    return std::min(decimals, c_MaxDecimals);
}

// Half away from zero, and never a negative zero. A `value` with no more
// decimals than that stays as it is.
inline double RoundedTo(double value, int decimals) {
    if (DecimalsOf(value) > decimals) {
        double scale = std::pow(10.0, decimals);
        value = std::round(value * scale) / scale;
    }
    // Turns a negative zero positive. MSVC optimizes a comparison with zero
    // for that away.
    return value + 0.0;
}

// `value` rounded to `decimals` decimals and filled up to them with zeros.
inline std::string FixedText(double value, int decimals) {
    std::string text = ShortestText(RoundedTo(value, decimals));
    if (decimals > 0) {
        size_t point = text.find('.');
        if (point == std::string::npos) {
            point = text.size();
            text += '.';
        }
        text.resize(point + 1 + static_cast<size_t>(decimals), '0');
    }
    return text;
}

// `number` with `steps` times `step` added, to the decimals the two have:
// any more are an error in the sum, which further steps would add to.
inline double Stepped(double number, int steps, double step) {
    return RoundedTo(number + steps * step, DecimalsShowing({number, step}));
}

} // namespace MacishType::Windows

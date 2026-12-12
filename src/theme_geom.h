#pragma once

#include <windows.h>
#include <cmath>

namespace cd {
namespace theme {

inline RECT InputEditRect(const RECT& box, int textHeight, int dpi) {
    const int boxHeight = static_cast<int>(box.bottom - box.top);
    const int inset = ::MulDiv(8, dpi, 96);
    int height = textHeight;
    if (height < 0) height = 0;
    if (height > boxHeight) height = boxHeight;

    RECT result = {};
    result.left = box.left + inset;
    result.right = box.right - inset;
    if (result.right < result.left) result.right = result.left;
    result.top = box.top + (boxHeight - height) / 2;
    result.bottom = result.top + height;
    return result;
}

inline double CircleCoverage(double px, double py, double cx, double cy, double r) {
    if (r <= 0.0) return 0.0;
    const double radiusSquared = r * r;
    int inside = 0;
    for (int j = 0; j < 4; ++j) {
        for (int i = 0; i < 4; ++i) {
            const double x = px + (static_cast<double>(i) + 0.5) / 4.0;
            const double y = py + (static_cast<double>(j) + 0.5) / 4.0;
            const double dx = x - cx;
            const double dy = y - cy;
            if (dx * dx + dy * dy <= radiusSquared) ++inside;
        }
    }
    if (inside == 0) return 0.0;
    if (inside == 16) return 1.0;
    return static_cast<double>(inside) / 16.0;
}

// WCAG 2 relative luminance of an sRGB colour, 0 (black) to 1 (white).
inline double RelativeLuminance(COLORREF c) {
    const double ch[3] = {GetRValue(c) / 255.0, GetGValue(c) / 255.0, GetBValue(c) / 255.0};
    double lin[3];
    for (int i = 0; i < 3; ++i) {
        lin[i] = ch[i] <= 0.04045 ? ch[i] / 12.92 : std::pow((ch[i] + 0.055) / 1.055, 2.4);
    }
    return 0.2126 * lin[0] + 0.7152 * lin[1] + 0.0722 * lin[2];
}

// WCAG 2 contrast ratio between two colours, 1 to 21, order-independent.
inline double ContrastRatio(COLORREF a, COLORREF b) {
    const double la = RelativeLuminance(a);
    const double lb = RelativeLuminance(b);
    const double hi = la > lb ? la : lb;
    const double lo = la > lb ? lb : la;
    return (hi + 0.05) / (lo + 0.05);
}

}  // namespace theme
}  // namespace cd

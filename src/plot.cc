#include "plot.h"
#include "xkit/application.h"
#include "xkit/render_node.h"
#include "xkit/theme.h"
#include <algorithm>
#include <cmath>

namespace tasks {

using namespace fbx::xkit;

Plot::Plot(size_t moments)
    : CanvasWidget([this](Painter& p, float w, float h) { draw(p, w, h); }), moments_(moments) {
    setHeight(48 * textScale());
    setOnPointer([this](float x, float y, bool over) { pointer(x, y, over); });
}

void Plot::draw(Painter& p, float w, float h) const {
    const_cast<Plot*>(this)->width_ = w;
    // How far apart two moments are across it.
    const float s = w / static_cast<float>(std::max<size_t>(2, moments_) - 1);
    const Color grid{0.5f, 0.5f, 0.52f, 0.28f};
    for (int i = 0; i <= 2; ++i) p.fillRect(0, std::round((h - 1) * static_cast<float>(i) / 2), w, 1, grid);
    const auto y_of = [&](double v) { return h - 1 - static_cast<float>(std::clamp(v / top_, 0.0, 1.0)) * (h - 2); };
    const bool alone = lines_.size() == 1;
    for (const auto& line : lines_) {
        const size_t n = line.values.size();
        if (n < 2) continue;
        Path path;
        const float first_x = w - s * static_cast<float>(n - 1);
        for (size_t i = 0; i < n; ++i) {
            const float x = w - s * static_cast<float>(n - 1 - i), y = y_of(line.values[i]);
            if (i == 0) path.moveTo(x, y);
            else path.lineTo(x, y);
        }
        if (alone) {   // one line: the room under it, faintly
            Path under = path;
            under.lineTo(w, h).lineTo(first_x, h).close();
            p.fill(under, Color{line.color.r, line.color.g, line.color.b, 0.16f});
        }
        p.stroke(path, line.color, {.width = 1.5f, .cap = Cap::Round, .join = Join::Round});
    }
    if (pointed == kNone) return;
    const float x = w - s * static_cast<float>(pointed);
    p.fillRect(std::min(std::round(x), w - 1), 0, 1, h, Color{0.6f, 0.6f, 0.62f, 0.9f});
    for (const auto& line : lines_)
        if (pointed < line.values.size())
            p.fill(Path().circle(std::clamp(x, 4.0f, w - 4), y_of(line.values[line.values.size() - 1 - pointed]), 4), line.color);
}

void Plot::pointer(float x, float, bool over) {
    size_t to = kNone;
    if (over && !lines_.empty() && width_ > 0) {
        const float s = width_ / static_cast<float>(std::max<size_t>(2, moments_) - 1);
        to = static_cast<size_t>(std::lround((width_ - x) / s));
        if (to >= lines_.front().values.size()) to = kNone;
    }
    if (to == pointed) return;
    pointed = to;
    if (on_pointed) on_pointed(to);
    redraw();
}

}  // namespace tasks

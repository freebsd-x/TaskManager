#pragma once

// A chart of the last few minutes: one line, or several over each other, the newest
// moment at the right. Drawn on the SDK's canvas.

#include <functional>
#include <vector>

#include "xkit/canvas.h"

namespace tasks {

class Plot : public fbx::xkit::CanvasWidget {
public:
    static constexpr size_t kNone = static_cast<size_t>(-1);
    struct Line { fbx::xkit::Color color; std::vector<double> values; };       // the newest last

    explicit Plot(size_t moments);
    void set(std::vector<Line> lines, double top) { lines_ = std::move(lines); top_ = top; redraw(); }
    // The moment pointed at, counted back from the newest, or kNone.
    std::function<void(size_t)> on_pointed;
    size_t pointed = kNone;

private:
    void draw(fbx::xkit::Painter& p, float w, float h) const;
    void pointer(float x, float y, bool over);
    std::vector<Line> lines_;
    double top_ = 1;
    size_t moments_;                                      // how many it has room for
    float width_ = 0;                                     // as last drawn
};

}  // namespace tasks

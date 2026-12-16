// A small graph of the last minutes: one line or two, with the moment under the
// pointer marked.
#pragma once
#include "xkit/widget.h"
#include <functional>
#include <vector>

namespace tasks {

class Plot : public fbx::xkit::Widget {
public:
    static constexpr size_t kNone = static_cast<size_t>(-1);
    struct Line { fbx::xkit::Color color; std::vector<double> values; };       // the newest last

    explicit Plot(size_t moments) : moments_(moments) {}
    [[nodiscard]] std::shared_ptr<fbx::xkit::Element> createElement() noexcept override;
    void set(std::vector<Line> lines, double top) { lines_ = std::move(lines); top_ = top; }
    // The moment pointed at, counted back from the newest, or kNone.
    std::function<void(size_t)> on_pointed;
    size_t pointed = kNone;

private:
    friend class RenderPlot;
    friend class PlotElement;
    std::vector<Line> lines_;
    double top_ = 1;
    size_t moments_;                                      // how many it has room for
};

}  // namespace tasks

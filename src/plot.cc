#include "plot.h"
#include "xkit/application.h"
#include "xkit/element.h"
#include "xkit/theme.h"
#include <algorithm>
#include <cmath>

namespace tasks {

using namespace fbx::xkit;
using namespace fbx::shared;

static void rect(fbx::xrender::DisplayList& dl, float x, float y, float w, float h, Color c, float radius = 0) {
    if (w <= 0 || h <= 0) return;
    RectData r{};
    r.x_ = x; r.y_ = y; r.width_ = w; r.height_ = h;
    r.r_ = c.r; r.g_ = c.g; r.b_ = c.b; r.a_ = c.a;
    r.border_radius_ = radius;
    dl.addCommand(CommandType::DrawRect, {reinterpret_cast<const uint8_t*>(&r), sizeof(r)});
}

class RenderPlot : public RenderNode {
public:
    explicit RenderPlot(std::weak_ptr<Plot> p) : plot_(std::move(p)) { setKeepColors(true); }
    [[nodiscard]] fbx::xkit::Size performLayout(const Constraints& c) noexcept override { return c.clamp({c.max_width_ < 50000 ? c.max_width_ : 180, 48 * textScale()}); }

    // Where that moment is across it, the newest at the right.
    [[nodiscard]] float step() const { const auto p = plot_.lock(); return size_.width_ / static_cast<float>(std::max<size_t>(2, p ? p->moments_ : 2) - 1); }

    void paintSelf(fbx::xrender::DisplayList& dl, Offset o) noexcept override {
        const auto p = plot_.lock();
        if (!p) return;
        const float w = size_.width_, h = size_.height_, s = step();
        const Color grid{0.5f, 0.5f, 0.52f, 0.28f};
        for (int i = 0; i <= 2; ++i) rect(dl, o.x_, o.y_ + (h - 1) * static_cast<float>(i) / 2, w, 1, grid);
        const auto height = [&](double v) { return static_cast<float>(std::clamp(v / p->top_, 0.0, 1.0)) * (h - 2); };
        const bool alone = p->lines_.size() == 1;
        for (const auto& line : p->lines_) {
            const size_t n = line.values.size();
            // One column for each dot across: the line between the two moments it's between.
            const float from = std::max(0.0f, w - s * static_cast<float>(n ? n - 1 : 0));
            const auto at = [&](float x) {
                const float back = (w - x) / s;
                const size_t i = std::min(n - 1, static_cast<size_t>(back)), j = std::min(n - 1, i + 1);
                const float part = back - static_cast<float>(i);
                return height(line.values[n - 1 - i]) * (1 - part) + height(line.values[n - 1 - j]) * part;
            };
            if (n < 2) continue;
            for (float x = std::ceil(from); x < w; x += 1) {
                const float a = at(x), b = at(std::min(w, x + 1)), hi = std::max(a, b), lo = std::min(a, b);
                if (alone) rect(dl, o.x_ + x, o.y_ + h - 1 - lo, 1, lo, {line.color.r, line.color.g, line.color.b, 0.16f});
                rect(dl, o.x_ + x, o.y_ + h - 1 - hi - 1, 1, hi - lo + 2, line.color);
            }
        }
        if (p->pointed == Plot::kNone) return;
        const float x = w - s * static_cast<float>(p->pointed);
        rect(dl, o.x_ + std::min(x, w - 1), o.y_, 1, h, {0.6f, 0.6f, 0.62f, 0.9f});
        for (const auto& line : p->lines_)
            if (p->pointed < line.values.size()) {
                const float y = h - 1 - height(line.values[line.values.size() - 1 - p->pointed]);
                const float cx = std::clamp(x, 4.0f, w - 4);
                rect(dl, o.x_ + cx - 4, o.y_ + y - 4, 8, 8, line.color, 4);
            }
    }

private:
    std::weak_ptr<Plot> plot_;
};

class PlotElement : public Element {
public:
    explicit PlotElement(std::shared_ptr<Plot> p) {
        renderNode_ = std::make_shared<RenderPlot>(p);
        renderNode_->setAccessibilityRole("Image");
        renderNode_->setAccessibilityLabel(p->accessibilityLabel());
        widget_ = std::move(p);
    }
    void mount(std::shared_ptr<Element> parent) noexcept override { parent_ = parent; renderNode_->setOwnerElement(shared_from_this()); }
    void update(std::shared_ptr<Widget>) noexcept override {}
    void unmount() noexcept override { parent_.reset(); }
    [[nodiscard]] bool handleEvent(const InputMessage& e) noexcept override {
        if (e.type_ != InputEventType::MouseMove && e.type_ != InputEventType::TouchDown && e.type_ != InputEventType::TouchMove) return false;
        Plot& p = *std::static_pointer_cast<Plot>(widget_);
        const Offset at = renderNode_->getAbsoluteOffset();
        const auto size = renderNode_->getSize();
        const float x = static_cast<float>(e.value_a_) - at.x_, y = static_cast<float>(e.value_b_) - at.y_;
        size_t to = Plot::kNone;
        if (x >= 0 && y >= 0 && x < size.width_ && y < size.height_ && !p.lines_.empty()) {
            to = static_cast<size_t>(std::lround((size.width_ - x) / std::static_pointer_cast<RenderPlot>(renderNode_)->step()));
            if (to >= p.lines_.front().values.size()) to = Plot::kNone;
        }
        if (to == p.pointed) return false;
        p.pointed = to;
        if (p.on_pointed) p.on_pointed(to);
        XApplication::requestFrame();
        return false;
    }
};

std::shared_ptr<Element> Plot::createElement() noexcept { return std::make_shared<PlotElement>(std::static_pointer_cast<Plot>(shared_from_this())); }

}  // namespace tasks

// Task Manager: what the computer is doing over the last five minutes, the programs
// that are running, and ending one of them.
//
// Its figures, the list and the ending go through the desktop (com.freebsdx.Process):
// the sandbox allows none of them here.

#include "shared/aside.h"
#include "plot.h"
#include "tasks.h"
#include "xkit/app_settings.h"
#include "xkit/application.h"
#include "xkit/dialog.h"
#include "xkit/list_view.h"
#include "xkit/translator.h"
#include "xkit/widget.h"
#include "xkit/xbus_client.h"
#include "shared/protocol.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include "shared/icons.h"

#include <signal.h>
#include <unistd.h>

using namespace fbx::xkit;
using namespace fbx::shared;
using Widgets = std::vector<std::shared_ptr<Widget>>;

namespace {

constexpr ThemeRole kText = ThemeRole::Text, kDim = ThemeRole::TextSecondary;
constexpr ThemeRole kPane = ThemeRole::Surface, kCard = ThemeRole::SurfaceRaised, kKey = ThemeRole::Background;
// The graphs' two lines; far enough apart for any eyes, and each has its name beside it.
constexpr Color kFirst{0.200f, 0.549f, 0.929f, 1.0f}, kSecond{0.906f, 0.400f, 0.141f, 1.0f};
#ifndef REFRESH_MS
#define REFRESH_MS (tasks::History::kSeconds * 1000)
#endif
constexpr auto kPatience = std::chrono::seconds(4);          // for a program asked to end

std::shared_ptr<TextWidget> label(const std::string& s, float size, ThemeRole c, int weight = 400) {
    auto t = std::make_shared<TextWidget>(fbx::xkit::tr(s), size);   // (in the desktop's language: a number stays as it is)
    t->setColor(c);
    t->setFontWeight(weight);
    return t;
}

// One card: its name, what it is now (or was, at the pointer), and the graph.
struct Card {
    struct Part { std::string name; Color color; double tasks::Sample::* value; std::shared_ptr<TextWidget> text; };
    std::vector<Part> parts;
    bool share = false;                                       // of all there is; else a speed
    std::shared_ptr<TextWidget> top;
    std::shared_ptr<tasks::Plot> plot;
};

// "2 min 5 s ago" in the desktop's language (tasks::ago stays English for its test).
std::string agoShown(int s) {
    if (!fbx::xkit::korean()) return tasks::ago(s);
    if (s <= 0) return "지금";
    const int m = s / 60;
    s %= 60;
    return (m ? std::to_string(m) + "분" : "") + (m && s ? " " : "") + (s ? std::to_string(s) + "초" : "") + " 전";
}

class TaskManager {
public:
    std::shared_ptr<Widget> build() {
        cards_[0] = {{{"", kFirst, &tasks::Sample::cpu, nullptr}}, true, nullptr, nullptr};
        cards_[1] = {{{"", kFirst, &tasks::Sample::mem, nullptr}}, true, nullptr, nullptr};
        cards_[2] = {{{"Read", kFirst, &tasks::Sample::read, nullptr}, {"Write", kSecond, &tasks::Sample::written, nullptr}}, false, nullptr, nullptr};
        cards_[3] = {{{"In", kFirst, &tasks::Sample::in, nullptr}, {"Out", kSecond, &tasks::Sample::out, nullptr}}, false, nullptr, nullptr};
        auto graphs = std::make_shared<FlexRow>(Widgets{card(0, "Processor"), card(1, "Memory"), card(2, "Disk"), card(3, "Network")});
        graphs->setPadding(10);
        graphs->setGap(10);
        graphs->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        graphs->setBackgroundColor(kPane);

        find_ = std::make_shared<TextInputWidget>("");
        find_->setFixedSize(0, 34);
        find_->setBackgroundColor(kKey);
        find_->setBorderRadius(radius::control);
        find_->setFontSize(textSize(TextRole::Body));
        find_->setPadding(8);
        find_->setCrossAxisAlignment(CrossAxisAlignment::Center);
        find_->setPlaceholder(fbx::xkit::tr("Filter by name…"));
        find_->setFlexGrow(1.0f);
        find_->setOnChanged([this](const std::string&) { show(); });
        when_ = label("", textSize(TextRole::Body), kDim);
        auto bar = std::make_shared<FlexRow>(Widgets{find_, when_});
        bar->setPadding(8);
        bar->setGap(12);
        bar->setCrossAxisAlignment(CrossAxisAlignment::Center);
        bar->setBackgroundColor(kPane);

        headings_ = std::make_shared<FlexRow>();
        headings_->setCrossAxisAlignment(CrossAxisAlignment::Center);
        headings_->setBackgroundColor(kPane);
        list_ = std::make_shared<ListViewWidget>();
        list_->setPlain(true);
        list_->setAccessibilityLabel(fbx::xkit::tr("Programs"));
        list_->setOnOpen([this](size_t i) { list_->setCurrent(i); chosen(); });
        auto scroll = std::make_shared<ScrollViewWidget>(list_);
        scroll->setFlexGrow(1.0f);

        end_ = std::make_shared<ButtonWidget>(label("End Process", textSize(TextRole::Body), kText), [this] { askToEnd(); });
        end_->setPadding(8);
        end_->setBorderRadius(radius::control);
        about_ = label("Click a program to choose it.", textSize(TextRole::Body), kDim);
        about_->setFlexGrow(1.0f);
        count_ = label("", textSize(TextRole::Body), kDim);
        auto foot = std::make_shared<FlexRow>(Widgets{end_, about_, count_});
        foot->setPadding(8);
        foot->setGap(10);
        foot->setCrossAxisAlignment(CrossAxisAlignment::Center);
        foot->setBackgroundColor(kPane);

        auto root = std::make_shared<FlexColumn>(Widgets{graphs, bar, headings_, scroll, foot});
        root->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        root->setBackgroundColor(ThemeRole::Background);
        showHeadings();
        showEnd();
        return root;
    }

    void start(XBusClient& bus) {
        bus_ = &bus;
        XApplication::setTitle(fbx::xkit::tr("Task Manager"));
        AppSettings::load("sort", [this](const std::string& v) { sort_ = tasks::sortOf(v); showHeadings(); show(); });
        refresh();
        fbx::aside([this] {
            for (;;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(REFRESH_MS));
                XApplication::post([this] { refresh(); });
            }
        });
    }

private:
    // ── The graphs ──────────────────────────────────────────────────────────
    std::shared_ptr<Widget> card(size_t i, const std::string& name) {
        Card& c = cards_[i];
        c.top = label(c.share ? "100%" : "", textSize(TextRole::Caption), kDim);
        auto title = label(name, textSize(TextRole::Body), kDim, 600);
        title->setFlexGrow(1.0f);
        auto head = std::make_shared<FlexRow>(Widgets{title, c.top});
        head->setCrossAxisAlignment(CrossAxisAlignment::Center);
        auto values = std::make_shared<FlexColumn>();
        for (auto& p : c.parts) {
            p.text = label("–", c.share ? textSize(TextRole::Title) : textSize(TextRole::Body), kText, c.share ? 300 : 400);
            if (c.share) { values->addChild(p.text); continue; }
            auto key = std::make_shared<FlexRow>(Widgets{std::make_shared<Spacer>(8, 3)});
            key->setBackgroundColor(p.color);
            key->setKeepColors(true);
            key->setFixedSize(8, 3);
            auto line = std::make_shared<FlexRow>(Widgets{key, label(p.name, textSize(TextRole::Body), kDim), p.text});
            line->setGap(6);
            line->setCrossAxisAlignment(CrossAxisAlignment::Center);
            values->addChild(line);
        }
        values->setFixedSize(0, 32 * textScale());             // (so the graphs are all at one height)
        c.plot = std::make_shared<tasks::Plot>(tasks::History::kKept);
        c.plot->setAccessibilityLabel(fbx::xkit::trf("{0} over the last five minutes", {fbx::xkit::tr(name)}));
        c.plot->on_pointed = [this, i](size_t at) { at_ = at; pointed_ = i; XApplication::post([this] { showCards(); }); };
        auto col = std::make_shared<FlexColumn>(Widgets{head, values, c.plot});
        col->setPadding(8);
        col->setGap(6);
        col->setCrossAxisAlignment(CrossAxisAlignment::Stretch);
        col->setBackgroundColor(kCard);
        col->setRaised(true);
        col->setBorderRadius(radius::card);
        col->setFlexBasis(0);
        col->setFlexGrow(1.0f);
        return col;
    }

    void showCards() {
        const auto& all = history_.all();
        if (all.empty()) return;
        for (size_t i = 0; i < cards_.size(); ++i) {
            Card& c = cards_[i];
            // The moment pointed at in one is shown in all: what was the disk doing when the processor was busy?
            const size_t back = at_ != tasks::Plot::kNone && at_ < all.size() ? at_ : 0;
            const tasks::Sample& now = all[all.size() - 1 - back];
            c.plot->pointed = at_ < all.size() ? at_ : tasks::Plot::kNone;
            std::vector<tasks::Plot::Line> lines;
            double most = 0;
            for (auto& p : c.parts) {
                tasks::Plot::Line l{p.color, {}};
                for (const auto& s : all) { l.values.push_back(s.*p.value); most = std::max(most, s.*p.value); }
                lines.push_back(std::move(l));
                p.text->setText(c.share ? tasks::percent(now.*p.value) : tasks::speed(now.*p.value));
            }
            if (i == 1 && totals_.mem_all) {
                const auto whole = static_cast<double>(totals_.mem_all);
                cards_[1].parts[0].text->setText(tasks::size(now.mem * whole));
                c.top->setText(fbx::xkit::trf("of {0}", {tasks::size(whole)}));
            }
            const double top = c.share ? 1.0 : tasks::ceiling(most);
            if (!c.share) c.top->setText(tasks::speed(top));
            c.plot->set(std::move(lines), top);
        }
        when_->setText(at_ < all.size() ? agoShown(static_cast<int>(at_) * tasks::History::kSeconds) : fbx::xkit::tr("Last 5 minutes"));
        XApplication::requestFrame();
    }

    // ── The list ────────────────────────────────────────────────────────────
    void showHeadings() {
        headings_->clearChildren();
        const float ts = textScale();
        const auto heading = [this](const std::string& english, tasks::By by) {
            const std::string s = fbx::xkit::tr(english);
            const bool on = sort_.by == by;
            auto b = std::make_shared<ButtonWidget>(label(s + (on ? sort_.down ? " " ICON_SMALL_DOWN : " " ICON_SMALL_UP : ""), textSize(TextRole::Body), on ? kText : kDim), [this, by] {
                sort_ = tasks::clicked(sort_, by);
                AppSettings::save("sort", tasks::sortText(sort_));
                XApplication::post([this] { showHeadings(); show(); });
            });
            b->setBackgroundColor({0, 0, 0, 0});
            b->setPadding(8);
            b->setAccessibilityLabel(fbx::xkit::trf(on ? sort_.down ? "Sort by {0}, now from the last" : "Sort by {0}, now from the first" : "Sort by {0}", {s}));
            return b;
        };
        headings_->addChild(std::make_shared<Spacer>(8, 1));
        headings_->addChild(heading("Name", tasks::By::Name));
        headings_->addChild(std::make_shared<Spacer>(1, 1, true));
        static const struct { const char* name; tasks::By by; ListColumn col; } cols[] = {
            {"PID", tasks::By::Pid, {72, true}}, {"User", tasks::By::User, {96, false}}, {"CPU", tasks::By::Cpu, {72, true}},
            {"Memory", tasks::By::Memory, {92, true}}, {"State", tasks::By::State, {86, false}}};
        std::vector<ListColumn> widths;
        for (const auto& c : cols) {
            auto cell = std::make_shared<FlexRow>(Widgets{heading(c.name, c.by)});
            cell->setFixedSize(c.col.width * ts, 30.0f * ts);
            cell->setCrossAxisAlignment(CrossAxisAlignment::Center);
            cell->setMainAxisAlignment(c.col.right ? MainAxisAlignment::End : MainAxisAlignment::Start);
            headings_->addChild(cell);
            widths.push_back(c.col);
        }
        headings_->addChild(std::make_shared<Spacer>(16, 1));
        list_->setColumns(std::move(widths));
        XApplication::requestFrame();
    }

    void show() {
        keepChoice();
        shown_ = tasks::listed(all_, find_->text(), sort_);
        std::vector<ListRow> rows;
        size_t at = ListViewWidget::kNone;
        for (const auto& p : shown_) {
            if (chosen_ && p.pid == chosen_->pid) at = rows.size();
            rows.push_back({.text = p.name, .cells = {std::to_string(p.pid), p.user, tasks::percent(p.cpu / 100), tasks::size(static_cast<double>(p.memory)), fbx::xkit::tr(tasks::stateText(p.state))}});
        }
        list_->setRows(std::move(rows));
        list_->setCurrent(at);
        count_->setText(shown_.size() == all_.size() ? fbx::xkit::trf("{0} running", {std::to_string(all_.size())}) : fbx::xkit::trf("{0} of {1} running", {std::to_string(shown_.size()), std::to_string(all_.size())}));
        XApplication::requestFrame();
    }

    // The row the keys went to is the one chosen.
    void keepChoice() {
        if (list_->current() < shown_.size() && (!chosen_ || chosen_->pid != shown_[list_->current()].pid)) chosen();
    }
    void chosen() {
        if (list_->current() >= shown_.size()) return;
        chosen_ = shown_[list_->current()];
        say(fbx::xkit::trf(chosen_->mine ? "{0}, PID {1}" : "{0}, PID {1}. It belongs to the system or another user, so it can't be ended here.", {chosen_->name, std::to_string(chosen_->pid)}));
        showEnd();
    }
    void say(const std::string& s) { about_->setText(fbx::xkit::tr(s)); XApplication::requestFrame(); }
    void showEnd() {
        const bool can = chosen_ && chosen_->mine;
        end_->setBackgroundColor(can ? ThemeRole::DangerFill : ThemeRole::SurfaceRaised);
        end_->setColor(can ? ThemeRole::OnDanger : ThemeRole::TextSecondary);
        end_->setEnabled(can);
    }

    // ── Ending one ──────────────────────────────────────────────────────────
    void askToEnd() {
        keepChoice();
        if (!chosen_ || !chosen_->mine) return;
        if (chosen_->pid == ::getpid()) { say("That's Task Manager itself. Close its window instead."); return; }
        const tasks::Process p = *chosen_;
        // (Asked a moment ago, and it's there yet: it asks something itself, or it was told to stay.)
        if (waiting_ && waiting_->pid == p.pid && waiting_->name == p.name && std::chrono::steady_clock::now() - asked_ < std::chrono::minutes(1)) {
            waiting_.reset();
            offerForce(p, fbx::xkit::trf("{0} is still open", {p.name}), "It was asked to close and may be waiting for an answer. Forcing ends it at once, and anything not saved in it is lost.");
            return;
        }
        Dialog::confirm(fbx::xkit::trf("End {0}?", {p.name}), p.app ? "It may ask about unsaved work first. If it doesn't, anything not saved in it is lost." : "Whatever it's doing stops, and anything not saved in it is lost.", fbx::xkit::tr("End"),
                        // (Its number may be another's by now, if it ended while this was asked.)
                        [this, p] { if (there(p)) end(p, SIGTERM); else say(fbx::xkit::trf("{0} has ended.", {p.name})); });
    }

    // In the list, as of two seconds ago at most.
    [[nodiscard]] bool there(const tasks::Process& p) const { return std::ranges::any_of(all_, [&](const auto& q) { return q.pid == p.pid && q.name == p.name; }); }

    void end(const tasks::Process& p, int how) {
        ProcessKillRequest req{};
        req.pid_ = static_cast<uint32_t>(p.pid);
        req.signal_ = static_cast<uint32_t>(how);
        say(fbx::xkit::trf("Ending {0}…", {p.name}));
        bus_->Call("com.freebsdx.Process", static_cast<uint32_t>(ProcessOpcode::Kill), {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                   [this, p, how](const XBusMessage& m) {
                       ProcessKillResult r{};
                       std::memcpy(&r, m.payload_, sizeof(r));
                       r.message_[sizeof(r.message_) - 1] = '\0';
                       if (!r.ok_) { say(r.message_); return; }
                       if (r.ok_ == 2) {
                           waiting_ = p;
                           asked_ = std::chrono::steady_clock::now();
                           say(fbx::xkit::trf("{0} was asked to close. To force it, choose End Process again.", {p.name}));
                           return;
                       }
                       if (how == SIGTERM) { ending_ = p; asked_ = std::chrono::steady_clock::now(); }
                   });
    }

    // Is what was asked to end still there? Forcing it is the user's to say.
    void checkEnding() {
        if (chosen_ && !there(*chosen_)) {
            say(fbx::xkit::trf("{0} has ended.", {chosen_->name}));
            chosen_.reset();
            list_->setCurrent(ListViewWidget::kNone);
            showEnd();
        }
        if (waiting_ && !there(*waiting_)) waiting_.reset();
        if (!ending_) return;
        if (!there(*ending_)) { ending_.reset(); return; }
        if (std::chrono::steady_clock::now() - asked_ < kPatience) return;
        const tasks::Process p = *std::exchange(ending_, std::nullopt);
        say(fbx::xkit::trf("{0} is still running.", {p.name}));
        offerForce(p, fbx::xkit::trf("{0} isn't reacting", {p.name}), "It was asked to end and is still running. Forcing ends it at once, whatever it's doing.");
    }
    void offerForce(const tasks::Process& p, const std::string& title, const std::string& text) {
        Dialog::show(title, text, {{"Leave It", nullptr, false}, {"Force", [this, p] { if (there(p)) end(p, SIGKILL); }, true}});
    }

    // ── Every two seconds ───────────────────────────────────────────────────
    void refresh() {
        bus_->Call("com.freebsdx.Process", static_cast<uint32_t>(ProcessOpcode::GetLoad), {}, [this](const XBusMessage& m) {
            SystemLoad l{};
            std::memcpy(&l, m.payload_, sizeof(l));
            const tasks::Totals now{l.at_ms_, l.cpu_busy_, l.cpu_all_, l.disk_read_, l.disk_written_, l.net_in_, l.net_out_, l.mem_used_, l.mem_all_};
            const bool first = totals_.at_ms == 0;
            if (!first) history_.add(tasks::between(totals_, now));
            totals_ = now;
            showCards();
        });
        // One list at a time: mixed, two of them would leave programs out. (One that
        // never ends is given up.)
        if (reading_ && ++waited_ < 5) return;
        reading_ = true;
        waited_ = 0;
        page(0, ++round_);
    }

    void page(uint32_t n, uint64_t round) {
        bus_->Call("com.freebsdx.Process", static_cast<uint32_t>(ProcessOpcode::ListTop), {reinterpret_cast<const uint8_t*>(&n), sizeof(n)}, [this, n, round](const XBusMessage& m) {
            if (round != round_) return;                         // a late answer to one given up
            ProcessPage pg{};
            std::memcpy(&pg, m.payload_, sizeof(pg));
            if (n == 0) coming_.clear();
            for (uint32_t i = 0; i < std::min<uint32_t>(pg.count_, 3); ++i) {
                const ProcessEntry& e = pg.entries_[i];
                const std::string name(e.name_, ::strnlen(e.name_, sizeof(e.name_)));
                // (An app by the name the rest of the desktop has for it; a program's own is no word to translate.)
                coming_.push_back({static_cast<int>(e.pid_), e.app_ ? fbx::xkit::tr(name) : name, std::string(e.user_, ::strnlen(e.user_, sizeof(e.user_))),
                                   e.cpu_pct10_ / 10.0, uint64_t{e.rss_kb_} * 1024, static_cast<char>(e.state_), e.mine_ != 0, e.app_ != 0});
            }
            if (pg.has_more_ && pg.count_ > 0) { page(n + 1, round); return; }
            reading_ = false;
            keepChoice();
            all_ = std::move(coming_);
            coming_.clear();
            checkEnding();
            show();
        });
    }

    XBusClient* bus_ = nullptr;
    std::array<Card, 4> cards_;
    tasks::Totals totals_;
    tasks::History history_;
    size_t at_ = tasks::Plot::kNone, pointed_ = 0;
    std::shared_ptr<TextInputWidget> find_;
    std::shared_ptr<TextWidget> when_, about_, count_;
    std::shared_ptr<FlexRow> headings_;
    std::shared_ptr<ListViewWidget> list_;
    std::shared_ptr<ButtonWidget> end_;
    std::vector<tasks::Process> all_, coming_, shown_;
    uint64_t round_ = 0;
    int waited_ = 0;
    bool reading_ = false;
    tasks::Sort sort_;
    std::optional<tasks::Process> chosen_, ending_;
    std::optional<tasks::Process> waiting_;                 // asked to close, as its close button does
    std::chrono::steady_clock::time_point asked_;
};

}  // namespace

int main() {
    static TaskManager app;
    return XApplication::Run(app.build(), "/tmp/freebsdx.sock", /*sandboxed=*/false, /*is_shell=*/false, [](XBusClient& bus) { app.start(bus); });
}

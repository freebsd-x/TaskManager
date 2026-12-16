// TaskManager.xapp — Activity Monitor for FreeBSD-X
//
// Features:
//   • Three stat cards (CPU %, Memory used/total, Process count) with fill bars
//   • Scrollable process list with PID, name, user, CPU%, RSS, state columns
//   • Text filter (substring match on process name)
//   • Sort by CPU% or RSS (descending)
//   • Click-to-select row, Kill button sends SIGTERM
//   • Refreshes every 2 seconds. The list and Kill go through the desktop
//     (com.freebsdx.Process): the sandbox allows neither here.

#include "xkit/widget.h"
#include "xkit/application.h"
#include "xkit/xbus_client.h"
#include "shared/protocol.h"
#include <memory>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <chrono>
#include <algorithm>
#include <functional>
#include <cstring>
#include <cstdio>
#include <cctype>

#include <cmath>
#include <sys/param.h>
#include <sys/proc.h>
#include <signal.h>
#include <unistd.h>

using namespace fbx::xkit;
using namespace fbx::shared;

// ── ProcessInfo ───────────────────────────────────────────────────────────────

struct ProcessInfo {
    int         pid;
    std::string name;
    std::string user;
    float       cpu_pct;
    uint64_t    rss_mb;
    char        stat;
};

static const char* statStr(char s) {
    switch (s) {
        case SRUN:   return "Run";
        case SSLEEP: return "Sleep";
        case SSTOP:  return "Stop";
        case SWAIT:  return "Wait";
        case SLOCK:  return "Lock";
        default:     return "?";
    }
}

// Process list now renders through xkit's TableWidget (real columns + a header),
// replacing the old monospace-padded formatRow.

// ── Sort mode ─────────────────────────────────────────────────────────────────

enum class SortMode { ByCpu, ByMem };

// ── App ───────────────────────────────────────────────────────────────────────

int main(int argc, char** argv) {
    (void)argc; (void)argv;

    // ── Shared state ──────────────────────────────────────────────────────────
    auto procs       = std::make_shared<std::vector<ProcessInfo>>();
    auto procs_mutex = std::make_shared<std::mutex>();
    auto selected_pid = std::make_shared<int>(-1);
    auto sort_mode   = std::make_shared<SortMode>(SortMode::ByCpu);
    auto filter_str  = std::make_shared<std::string>("");

    // Pointers to widgets that need updating from the background thread
    auto cpu_val_lbl    = std::make_shared<std::shared_ptr<TextWidget>>();
    auto cpu_bar_fill   = std::make_shared<std::shared_ptr<Widget>>();
    auto mem_val_lbl    = std::make_shared<std::shared_ptr<TextWidget>>();
    auto mem_bar_fill   = std::make_shared<std::shared_ptr<Widget>>();
    auto proc_cnt_lbl   = std::make_shared<std::shared_ptr<TextWidget>>();
    auto proc_cnt_fill  = std::make_shared<std::shared_ptr<Widget>>();
    auto uptime_lbl     = std::make_shared<std::shared_ptr<TextWidget>>();
    auto proc_col_ptr   = std::make_shared<std::shared_ptr<FlexColumn>>();
    auto kill_btn_ptr   = std::make_shared<std::shared_ptr<ButtonWidget>>();
    auto sel_lbl_ptr    = std::make_shared<std::shared_ptr<TextWidget>>();
    auto proc_total_lbl_ptr = std::make_shared<std::shared_ptr<TextWidget>>();

    // Rebuild lambda (forward declared)
    auto rebuild_list = std::make_shared<std::function<void()>>();

    // ── Static XBus pointer for background thread ─────────────────────────────
    [[maybe_unused]] static XBusClient* g_xbus_ptr = nullptr;

    // ── Helper: make stat card ────────────────────────────────────────────────
    // Returns {card, bar_fill_widget, value_label_widget}
    auto make_stat_card = [](const char* title,
                             std::shared_ptr<std::shared_ptr<TextWidget>>& val_out,
                             std::shared_ptr<std::shared_ptr<Widget>>& fill_out,
                             Color accent, bool has_bar = true)
        -> std::shared_ptr<FlexColumn>
    {
        // Label
        auto lbl = std::make_shared<TextWidget>(title, 11.0f);
        lbl->setColor(Color{0.55f, 0.55f, 0.55f, 1.0f});

        // Bar fill (starts at 0 width)
        auto fill = std::make_shared<FlexRow>();   // (an empty container draws nothing)
        fill->setFixedSize(1.0f, 6.0f);
        fill->setBackgroundColor(accent);

        // Bar background wrapping the fill
        auto bar_bg = std::make_shared<FlexRow>(
            std::vector<std::shared_ptr<Widget>>{ fill });
        bar_bg->setFixedSize(220.0f, 6.0f);
        bar_bg->setBackgroundColor(Color{0.25f, 0.25f, 0.28f, 1.0f});

        // Value label
        auto val_lbl = std::make_shared<TextWidget>("--", 12.0f);
        val_lbl->setColor(Color{0.9f, 0.9f, 0.9f, 1.0f});

        // Card column
        auto card = std::make_shared<FlexColumn>(
            std::vector<std::shared_ptr<Widget>>{ lbl, bar_bg, val_lbl });
        if (!has_bar) bar_bg->setVisibility(false);
        card->setPadding(8.0f);
        card->setGap(4.0f);
        card->setBackgroundColor(Color{0.18f, 0.18f, 0.20f, 1.0f});
        card->setFlexGrow(1.0f);

        *val_out  = val_lbl;
        *fill_out = fill;
        return card;
    };

    // ── Build root ────────────────────────────────────────────────────────────
    // (constructed outside Run so background thread can reference shared ptrs)

    // Will be populated inside Run lambda
    auto root_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{});
    root_col->setBackgroundColor(Color{0.10f, 0.10f, 0.10f, 1.0f});

    return XApplication::Run(root_col, "/tmp/freebsdx.sock", /*sandboxed=*/false,
                             /*is_shell=*/false,
        [&](XBusClient& xbus) {
            g_xbus_ptr = &xbus;
            XApplication::setTitle("Task Manager");

            // ── Title row ────────────────────────────────────────────────────
            auto title_lbl = std::make_shared<TextWidget>("Task Manager", 16.0f);
            title_lbl->setColor(Color{0.95f, 0.95f, 0.95f, 1.0f});
            title_lbl->setFlexGrow(1.0f);

            auto uptime_widget = std::make_shared<TextWidget>("", 13.0f);
            uptime_widget->setColor(Color{0.55f, 0.55f, 0.55f, 1.0f});
            *uptime_lbl = uptime_widget;

            auto title_row = std::make_shared<FlexRow>(
                std::vector<std::shared_ptr<Widget>>{ title_lbl, uptime_widget });
            title_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
            title_row->setFixedSize(0.0f, 44.0f);
            title_row->setPadding(10.0f);
            title_row->setGap(8.0f);
            title_row->setBackgroundColor(Color{0.12f, 0.12f, 0.14f, 1.0f});

            // ── Stats row ────────────────────────────────────────────────────
            auto cpu_card = make_stat_card("CPU",       cpu_val_lbl,   cpu_bar_fill,
                                           Color{0.30f, 0.65f, 0.95f, 1.0f});
            auto mem_card = make_stat_card("Memory",    mem_val_lbl,   mem_bar_fill,
                                           Color{0.45f, 0.85f, 0.45f, 1.0f});
            auto cnt_card = make_stat_card("Processes", proc_cnt_lbl,  proc_cnt_fill,
                                           Color{0.90f, 0.65f, 0.20f, 1.0f}, false);   // a count isn't a share of anything

            auto stats_row = std::make_shared<FlexRow>(
                std::vector<std::shared_ptr<Widget>>{ cpu_card, mem_card, cnt_card });
            stats_row->setFixedSize(0.0f, 72.0f);
            stats_row->setPadding(10.0f);
            stats_row->setGap(10.0f);
            stats_row->setBackgroundColor(Color{0.13f, 0.13f, 0.15f, 1.0f});

            // ── Filter / sort row ────────────────────────────────────────────
            auto search_input = std::make_shared<TextInputWidget>("");
            search_input->setPlaceholder("Filter by name...");
            search_input->setFixedSize(0.0f, 28.0f);
            search_input->setFlexGrow(1.0f);
            search_input->setOnChanged([filter_str, rebuild_list](const std::string& txt) {
                *filter_str = txt;
                if (*rebuild_list) (*rebuild_list)();
            });

            auto sort_cpu_btn = std::make_shared<ButtonWidget>(
                std::make_shared<TextWidget>("Sort: CPU", 12.0f),
                [sort_mode, rebuild_list]() {
                    *sort_mode = SortMode::ByCpu;
                    if (*rebuild_list) (*rebuild_list)();
                });
            sort_cpu_btn->setBackgroundColor(Color{0.22f, 0.22f, 0.25f, 1.0f});
            sort_cpu_btn->setFixedSize(80.0f, 28.0f);

            auto sort_mem_btn = std::make_shared<ButtonWidget>(
                std::make_shared<TextWidget>("Sort: Mem", 12.0f),
                [sort_mode, rebuild_list]() {
                    *sort_mode = SortMode::ByMem;
                    if (*rebuild_list) (*rebuild_list)();
                });
            sort_mem_btn->setBackgroundColor(Color{0.22f, 0.22f, 0.25f, 1.0f});
            sort_mem_btn->setFixedSize(80.0f, 28.0f);

            auto filter_row = std::make_shared<FlexRow>(
                std::vector<std::shared_ptr<Widget>>{
                    search_input, sort_cpu_btn, sort_mem_btn });
            filter_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
            filter_row->setFixedSize(0.0f, 44.0f);
            filter_row->setPadding(8.0f);
            filter_row->setGap(8.0f);
            filter_row->setBackgroundColor(Color{0.12f, 0.12f, 0.14f, 1.0f});

            // ── Process column (header + rows) ───────────────────────────────
            auto proc_col = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{});
            proc_col->setGap(1.0f);
            *proc_col_ptr = proc_col;
            // The process TableWidget (rebuilt by rebuild_list, with its own
            // header) is added into proc_col; no static header row here.

            auto proc_scroll = std::make_shared<ScrollViewWidget>(proc_col);
            proc_scroll->setFlexGrow(1.0f);

            // ── Footer row ───────────────────────────────────────────────────
            auto kill_label = std::make_shared<TextWidget>("Kill Process", 13.0f);
            kill_label->setColor(Color{1.0f, 1.0f, 1.0f, 1.0f});

            auto kill_btn = std::make_shared<ButtonWidget>(
                kill_label,
                [selected_pid, kill_btn_ptr, sel_lbl_ptr, proc_total_lbl_ptr,
                 rebuild_list, procs, procs_mutex]() {
                    int pid = *selected_pid;
                    if (pid <= 1 || pid == static_cast<int>(getpid())) return;
                    // The desktop sends it: from its sandbox the app can't signal anything.
                    if (!g_xbus_ptr) return;
                    ProcessKillRequest req{};
                    req.pid_    = static_cast<uint32_t>(pid);
                    req.signal_ = SIGTERM;
                    if (*sel_lbl_ptr) (*sel_lbl_ptr)->setText("Ending PID " + std::to_string(pid) + "…");
                    g_xbus_ptr->Call("com.freebsdx.Process", static_cast<uint32_t>(ProcessOpcode::Kill),
                        {reinterpret_cast<const uint8_t*>(&req), sizeof(req)},
                        [pid, selected_pid, kill_btn_ptr, sel_lbl_ptr](const XBusMessage& r) {
                            ProcessKillResult res{};
                            std::memcpy(&res, r.payload_, sizeof(res));
                            res.message_[sizeof(res.message_) - 1] = '\0';
                            if (*sel_lbl_ptr)
                                (*sel_lbl_ptr)->setText(res.ok_ ? "Asked PID " + std::to_string(pid) + " to end."
                                                                : std::string(res.message_));
                            if (!res.ok_ || *selected_pid != pid) return;
                            *selected_pid = -1;
                            if (*kill_btn_ptr)
                                (*kill_btn_ptr)->setBackgroundColor(Color{0.3f, 0.1f, 0.1f, 1.0f});
                        });
                });
            kill_btn->setBackgroundColor(Color{0.3f, 0.1f, 0.1f, 1.0f}); // disabled look
            kill_btn->setFixedSize(120.0f, 28.0f);
            *kill_btn_ptr = kill_btn;

            auto sel_lbl = std::make_shared<TextWidget>("No process selected", 12.0f);
            sel_lbl->setColor(Color{0.55f, 0.55f, 0.55f, 1.0f});
            sel_lbl->setFlexGrow(1.0f);
            *sel_lbl_ptr = sel_lbl;

            auto proc_total_lbl = std::make_shared<TextWidget>("0 processes", 12.0f);
            proc_total_lbl->setColor(Color{0.50f, 0.50f, 0.50f, 1.0f});
            *proc_total_lbl_ptr = proc_total_lbl;

            auto footer_row = std::make_shared<FlexRow>(
                std::vector<std::shared_ptr<Widget>>{
                    kill_btn, sel_lbl, proc_total_lbl });
            footer_row->setCrossAxisAlignment(CrossAxisAlignment::Center);
            footer_row->setFixedSize(0.0f, 44.0f);
            footer_row->setPadding(8.0f);
            footer_row->setGap(8.0f);
            footer_row->setBackgroundColor(Color{0.12f, 0.12f, 0.14f, 1.0f});

            // ── Assemble root ────────────────────────────────────────────────
            root_col->addChild(title_row);
            root_col->addChild(std::make_shared<DividerWidget>(1.0f));
            root_col->addChild(stats_row);
            root_col->addChild(std::make_shared<DividerWidget>(0.5f));
            root_col->addChild(filter_row);
            root_col->addChild(std::make_shared<DividerWidget>(0.5f));
            root_col->addChild(proc_scroll);
            root_col->addChild(std::make_shared<DividerWidget>(1.0f));
            root_col->addChild(footer_row);

            // ── Rebuild list lambda ──────────────────────────────────────────
            *rebuild_list = [procs, procs_mutex, selected_pid, sort_mode, filter_str,
                              proc_col_ptr, kill_btn_ptr, sel_lbl_ptr,
                              proc_total_lbl_ptr, rebuild_list]() {
                auto col = *proc_col_ptr;
                if (!col) return;

                // Rebuild the process list fresh as a single TableWidget.
                col->clearChildren();

                // Copy + filter + sort
                std::vector<ProcessInfo> sorted;
                {
                    std::lock_guard<std::mutex> lk(*procs_mutex);
                    sorted = *procs;
                }

                if (!filter_str->empty()) {
                    const std::string& fl = *filter_str;
                    auto toLower = [](std::string s) {
                        for (auto& c : s)
                            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        return s;
                    };
                    std::string fll = toLower(fl);
                    sorted.erase(std::remove_if(sorted.begin(), sorted.end(),
                        [&](const ProcessInfo& p) {
                            return toLower(p.name).find(fll) == std::string::npos;
                        }),
                        sorted.end());
                }

                if (*sort_mode == SortMode::ByCpu) {
                    std::sort(sorted.begin(), sorted.end(),
                        [](const ProcessInfo& a, const ProcessInfo& b) {
                            return a.cpu_pct > b.cpu_pct;
                        });
                } else {
                    std::sort(sorted.begin(), sorted.end(),
                        [](const ProcessInfo& a, const ProcessInfo& b) {
                            return a.rss_mb > b.rss_mb;
                        });
                }

                // Update proc count label
                if (*proc_total_lbl_ptr)
                    (*proc_total_lbl_ptr)->setText(
                        std::to_string(sorted.size()) + " processes");

                // Build the table: one string-cell row per process, in the app's
                // already-filtered/sorted order. A row tap reports its index into
                // `sorted`; capture the parallel pid/name arrays to resolve it.
                std::vector<TableColumn> columns{
                    {"PID", 64.0f, CellAlign::Right}, {"Name", 180.0f, CellAlign::Left, 3.0f}, {"User", 96.0f, CellAlign::Left, 1.0f},
                    {"CPU%", 64.0f, CellAlign::Right}, {"RSS MB", 88.0f, CellAlign::Right},
                    {"State", 88.0f}};
                std::vector<std::vector<std::string>> table_rows;
                auto row_pids  = std::make_shared<std::vector<int>>();
                auto row_names = std::make_shared<std::vector<std::string>>();
                table_rows.reserve(sorted.size());
                for (const ProcessInfo& p : sorted) {
                    table_rows.push_back({
                        std::to_string(p.pid), p.name, p.user,
                        std::to_string(static_cast<int>(p.cpu_pct)) + "%",
                        std::to_string(p.rss_mb), std::string(statStr(p.stat))});
                    row_pids->push_back(p.pid);
                    row_names->push_back(p.name);
                }

                auto table = std::make_shared<TableWidget>(
                    std::move(columns), std::move(table_rows),
                    [row_pids, row_names, selected_pid, kill_btn_ptr, sel_lbl_ptr](int i) {
                        if (i < 0 || i >= static_cast<int>(row_pids->size())) return;
                        int row_pid = (*row_pids)[static_cast<size_t>(i)];
                        *selected_pid = row_pid;
                        if (*sel_lbl_ptr)
                            (*sel_lbl_ptr)->setText(
                                "PID " + std::to_string(row_pid) + ": " +
                                (*row_names)[static_cast<size_t>(i)]);
                        if (*kill_btn_ptr) {
                            bool killable = row_pid > 1 && row_pid != static_cast<int>(getpid());
                            (*kill_btn_ptr)->setBackgroundColor(
                                killable ? Color{0.70f, 0.15f, 0.15f, 1.0f}
                                         : Color{0.3f,  0.10f, 0.10f, 1.0f});
                        }
                    });
                // The app owns filtering/sorting (CPU vs RSS), so the table just
                // displays; column-header sorting is left off here.
                table->setSortable(false);
                // Keep the selected process highlighted across refreshes: map the
                // persisted selected pid back to its current row.
                for (size_t i = 0; i < row_pids->size(); ++i) {
                    if ((*row_pids)[i] == *selected_pid) {
                        table->setSelectedRow(static_cast<int>(i));
                        break;
                    }
                }
                col->addChild(table);
            };

            // Do an initial rebuild (empty list placeholder)
            if (*rebuild_list) (*rebuild_list)();

            // ── Refresh: every 2 seconds, all of it on the UI thread ─────────
            auto fetching = std::make_shared<std::vector<ProcessInfo>>();
            auto show = [procs, proc_cnt_lbl, proc_cnt_fill, rebuild_list, fetching]() {
                *procs = std::move(*fetching);
                fetching->clear();
                const size_t cnt = procs->size();
                if (*proc_cnt_lbl) (*proc_cnt_lbl)->setText(std::to_string(cnt) + " running");
                if (*proc_cnt_fill)   // full at 400
                    (*proc_cnt_fill)->setFixedSize(std::floor(220.0f * std::min(1.0f, static_cast<float>(cnt) / 400.0f)), 6.0f);
                if (*rebuild_list) (*rebuild_list)();
            };
            static std::function<void(uint32_t)> fetch_page;
            fetch_page = [fetching, show](uint32_t page) {
                g_xbus_ptr->Call("com.freebsdx.Process", static_cast<uint32_t>(ProcessOpcode::ListTop),
                    {reinterpret_cast<const uint8_t*>(&page), sizeof(page)},
                    [fetching, show, page](const XBusMessage& r) {
                        ProcessPage pg{};
                        std::memcpy(&pg, r.payload_, sizeof(pg));
                        if (pg.page_ != page) return;              // a late answer to an earlier round
                        if (page == 0) fetching->clear();
                        for (uint32_t i = 0; i < std::min<uint32_t>(pg.count_, 3); ++i) {
                            ProcessEntry e = pg.entries_[i];
                            e.name_[sizeof(e.name_) - 1] = '\0';
                            e.user_[sizeof(e.user_) - 1] = '\0';
                            fetching->push_back({static_cast<int>(e.pid_), e.name_, e.user_,
                                                 static_cast<float>(e.cpu_pct10_) / 10.0f, e.rss_kb_ / 1024u,
                                                 static_cast<char>(e.state_)});
                        }
                        if (pg.has_more_ && pg.count_ > 0) fetch_page(page + 1);
                        else show();
                    });
            };
            auto refresh = [cpu_val_lbl, cpu_bar_fill, mem_val_lbl, mem_bar_fill, uptime_lbl]() {
            // 1. Fetch system stats via XBus
            g_xbus_ptr->Call("com.freebsdx.System",
                static_cast<uint32_t>(SystemOpcode::GetStats),
                {},
                [cpu_val_lbl, cpu_bar_fill,
                 mem_val_lbl, mem_bar_fill,
                 uptime_lbl](const XBusMessage& r) {
                    SystemInfo s{};
                    std::memcpy(&s, r.payload_, sizeof(s));
                    s.uptime_[sizeof(s.uptime_) - 1] = '\0';

                    // CPU card
                    if (*cpu_val_lbl)
                        (*cpu_val_lbl)->setText(
                            std::to_string(s.cpu_usage_) + "% CPU");
                    if (*cpu_bar_fill) {
                        float frac = s.cpu_usage_ / 100.0f;
                        (*cpu_bar_fill)->setFixedSize(
                            std::clamp(220.0f * frac, 1.0f, 220.0f), 6.0f);   // (0 would mean "as wide as it likes")
                    }

                    // Memory card
                    if (*mem_val_lbl) {
                        char buf[64];
                        std::snprintf(buf, sizeof(buf), "%u / %u MB",
                            s.mem_used_mb_, s.mem_total_mb_);
                        (*mem_val_lbl)->setText(buf);
                    }
                    if (*mem_bar_fill && s.mem_total_mb_ > 0) {
                        float frac = static_cast<float>(s.mem_used_mb_) /
                                     static_cast<float>(s.mem_total_mb_);
                        (*mem_bar_fill)->setFixedSize(
                            std::clamp(220.0f * frac, 1.0f, 220.0f), 6.0f);
                    }

                    // Uptime
                    if (*uptime_lbl)
                        (*uptime_lbl)->setText(
                            std::string("up ") + s.uptime_);
                });
                fetch_page(0);
            };
            refresh();
            std::thread([refresh]() {
                while (true) {
                    std::this_thread::sleep_for(std::chrono::seconds(2));
                    XApplication::post(refresh);
                }
            }).detach();
        });
}

#include "../src/tasks.h"
#include <gtest/gtest.h>
#include <sys/param.h>
#include <sys/proc.h>

using namespace tasks;

TEST(Tasks, SpeedsComeFromTwoTotals) {
    Totals a{.at_ms = 1000, .cpu_busy = 100, .cpu_all = 1000, .read = 5000, .written = 100, .in = 50, .out = 7, .mem_used = 1, .mem_all = 4};
    Totals b{.at_ms = 3000, .cpu_busy = 150, .cpu_all = 1200, .read = 9000, .written = 100, .in = 10, .out = 2007, .mem_used = 3, .mem_all = 4};
    const Sample s = between(a, b);
    EXPECT_DOUBLE_EQ(s.cpu, 0.25);
    EXPECT_DOUBLE_EQ(s.mem, 0.75);
    EXPECT_DOUBLE_EQ(s.read, 2000);
    EXPECT_DOUBLE_EQ(s.written, 0);
    EXPECT_DOUBLE_EQ(s.in, 0);             // went back: a card was taken out
    EXPECT_DOUBLE_EQ(s.out, 1000);
    const Sample same = between(b, b);
    EXPECT_DOUBLE_EQ(same.cpu, 0);
    EXPECT_DOUBLE_EQ(same.read, 0);
}

TEST(Tasks, KeepsFiveMinutes) {
    History h;
    for (int i = 0; i < 400; ++i) h.add({.cpu = i / 400.0});
    EXPECT_EQ(h.all().size() * History::kSeconds, 300u);
    EXPECT_DOUBLE_EQ(h.all().back().cpu, 399 / 400.0);
    EXPECT_DOUBLE_EQ(h.all().front().cpu, 250 / 400.0);
}

TEST(Tasks, Words) {
    EXPECT_EQ(percent(0.074), "7%");
    EXPECT_EQ(size(0), "0 KB");
    EXPECT_EQ(size(340.0 * 1024), "340 KB");
    EXPECT_EQ(size(1.25 * 1024 * 1024), "1.2 MB");
    EXPECT_EQ(size(1023.0 * 1024), "1.0 MB");
    EXPECT_EQ(size(12.0 * 1024 * 1024), "12 MB");
    EXPECT_EQ(speed(3.0 * 1024 * 1024 * 1024), "3.0 GB/s");
    EXPECT_EQ(ago(0), "now");
    EXPECT_EQ(ago(40), "40 s ago");
    EXPECT_EQ(ago(120), "2 min ago");
    EXPECT_EQ(ago(130), "2 min 10 s ago");
}

TEST(Tasks, GraphsEndAtARoundNumber) {
    EXPECT_EQ(speed(ceiling(0)), "100 KB/s");
    EXPECT_EQ(speed(ceiling(130.0 * 1024)), "200 KB/s");
    EXPECT_EQ(speed(ceiling(3.0 * 1024 * 1024)), "5.0 MB/s");
    EXPECT_EQ(speed(ceiling(51.0 * 1024 * 1024)), "100 MB/s");
    for (double v = 1; v < 1e12; v *= 1.37) { EXPECT_GE(ceiling(v), v); EXPECT_LE(ceiling(v), std::max(v * 2.6, 100.0 * 1024)); }
}

static std::vector<Process> some() {
    return {{10, "freebsdx", "me", 3.2, 500, SRUN, true, false}, {11, "Text Editor", "me", 0, 900, SSLEEP, true, true},
            {12, "devd", "root", 0, 10, SSLEEP, false, false}, {9, "cron", "root", 80, 20, SSTOP, false, false}};
}
static std::vector<int> pids(const std::vector<Process>& v) { std::vector<int> out; for (auto& p : v) out.push_back(p.pid); return out; }

TEST(Tasks, AnyColumnSorts) {
    using V = std::vector<int>;
    EXPECT_EQ(pids(listed(some(), "", {})), (V{9, 10, 11, 12}));
    EXPECT_EQ(pids(listed(some(), "", {By::Memory, true})), (V{11, 10, 9, 12}));
    EXPECT_EQ(pids(listed(some(), "", {By::Memory, false})), (V{12, 9, 10, 11}));
    EXPECT_EQ(pids(listed(some(), "", {By::Name, false})), (V{9, 12, 10, 11}));
    EXPECT_EQ(pids(listed(some(), "", {By::Pid, true})), (V{12, 11, 10, 9}));
    EXPECT_EQ(pids(listed(some(), "", {By::User, false})), (V{10, 11, 9, 12}));
    EXPECT_EQ(pids(listed(some(), "", {By::State, false})), (V{10, 9, 11, 12}));
    EXPECT_EQ(clicked({By::Cpu, true}, By::Cpu), (Sort{By::Cpu, false}));
    EXPECT_EQ(clicked({By::Cpu, true}, By::Name), (Sort{By::Name, false}));
    EXPECT_EQ(clicked({By::Name, false}, By::Memory), (Sort{By::Memory, true}));
    for (int i = 0; i < 6; ++i) for (bool d : {false, true}) EXPECT_EQ(sortOf(sortText({static_cast<By>(i), d})), (Sort{static_cast<By>(i), d}));
    for (const char* bad : {"", "cpu", "nothing down", " "}) EXPECT_EQ(sortOf(bad), Sort{}) << bad;
}

TEST(Tasks, Finds) {
    using V = std::vector<int>;
    EXPECT_EQ(pids(listed(some(), "texted", {})), V{11});
    EXPECT_EQ(pids(listed(some(), "Text E", {})), V{11});
    EXPECT_EQ(pids(listed(some(), "12", {})), V{12});
    EXPECT_EQ(pids(listed(some(), "root", {})), (V{9, 12}));
    EXPECT_TRUE(listed(some(), "nothing", {}).empty());
}

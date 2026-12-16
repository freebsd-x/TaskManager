#include "tasks.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sys/param.h>
#include <sys/proc.h>

namespace tasks {

Sample between(const Totals& a, const Totals& b) {
    Sample s;
    const auto more = [](uint64_t from, uint64_t to) { return to > from ? static_cast<double>(to - from) : 0.0; };
    if (const double all = more(a.cpu_all, b.cpu_all); all > 0) s.cpu = std::min(1.0, more(a.cpu_busy, b.cpu_busy) / all);
    if (b.mem_all) s.mem = std::min(1.0, static_cast<double>(b.mem_used) / static_cast<double>(b.mem_all));
    const double t = more(a.at_ms, b.at_ms) / 1000;
    if (t <= 0) return s;
    s.read = more(a.read, b.read) / t;
    s.written = more(a.written, b.written) / t;
    s.in = more(a.in, b.in) / t;
    s.out = more(a.out, b.out) / t;
    return s;
}

void History::add(const Sample& s) {
    if (all_.size() == kKept) all_.erase(all_.begin());
    all_.push_back(s);
}

std::string percent(double share) { return std::to_string(static_cast<int>(std::lround(share * 100))) + "%"; }

std::string size(double bytes) {
    static const char* const units[] = {"KB", "MB", "GB", "TB"};
    double v = std::max(0.0, bytes) / 1024;
    size_t u = 0;
    while (v >= 999.5 && u + 1 < std::size(units)) { v /= 1024; ++u; }
    char out[32];
    std::snprintf(out, sizeof(out), v < 9.95 && u > 0 ? "%.1f %s" : "%.0f %s", v, units[u]);
    return out;
}

std::string speed(double b) { return size(b) + "/s"; }

std::string ago(int s) {
    if (s <= 0) return "now";
    const int m = s / 60;
    s %= 60;
    return (m ? std::to_string(m) + " min" : "") + (m && s ? " " : "") + (s ? std::to_string(s) + " s" : "") + " ago";
}

double ceiling(double most) {
    double unit = 1024;
    double v = std::max(most, 100.0 * 1024) / unit;
    while (v > 1000) { v /= 1024; unit *= 1024; }
    double ten = 1;
    while (ten * 10 < v) ten *= 10;
    for (double k : {1.0, 2.0, 5.0}) if (v <= k * ten) return k * ten * unit;
    return 10 * ten * unit;
}

Sort clicked(Sort now, By by) {
    if (now.by == by) return {by, !now.down};
    return {by, by == By::Cpu || by == By::Memory};
}

static const char* const kNames[] = {"name", "pid", "user", "cpu", "memory", "state"};

std::string sortText(Sort s) { return std::string(kNames[static_cast<size_t>(s.by)]) + (s.down ? " down" : " up"); }

Sort sortOf(const std::string& text) {
    const size_t gap = text.find(' ');
    for (size_t i = 0; i < std::size(kNames); ++i)
        if (text.substr(0, gap) == kNames[i] && gap != std::string::npos) return {static_cast<By>(i), text.substr(gap + 1) == "down"};
    return {};
}

std::string stateText(char s) {
    switch (s) {
        case SRUN:   return "Running";
        case SSLEEP: return "Waiting";
        case SSTOP:  return "Stopped";
        case SWAIT:
        case SLOCK:  return "Waiting";
        case SIDL:   return "Starting";
        default:     return "";
    }
}

// Small letters and no spaces: "texted" finds Text Editor.
static std::string plain(const std::string& s) {
    std::string out;
    for (char c : s) if (c != ' ') out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::vector<Process> listed(std::vector<Process> all, const std::string& find, Sort sort) {
    if (const std::string f = plain(find); !f.empty())
        std::erase_if(all, [&](const Process& p) {
            return plain(p.name).find(f) == std::string::npos && plain(p.user) != f && std::to_string(p.pid).find(f) != 0;
        });
    const auto order = [&](const Process& a, const Process& b) -> int {
        const auto three = [](const auto& x, const auto& y) { return x < y ? -1 : y < x ? 1 : 0; };
        switch (sort.by) {
            case By::Name:   return three(plain(a.name), plain(b.name));
            case By::Pid:    return three(a.pid, b.pid);
            case By::User:   return three(a.user, b.user);
            case By::Cpu:    return three(std::lround(a.cpu), std::lround(b.cpu));      // as it's shown: rows that look alike stay put
            case By::Memory: return three(a.memory, b.memory);
            case By::State:  return three(stateText(a.state), stateText(b.state));
        }
        return 0;
    };
    std::sort(all.begin(), all.end(), [&](const Process& a, const Process& b) {
        if (const int c = order(a, b)) return sort.down ? c > 0 : c < 0;
        if (sort.by == By::Cpu && a.memory != b.memory) return a.memory > b.memory;
        return a.pid < b.pid;
    });
    return all;
}

}  // namespace tasks

// What Task Manager works out: speeds from the desktop's totals, how they're
// written, and the list's order.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tasks {

// Totals since the computer started, as the desktop gives them.
struct Totals {
    uint64_t at_ms = 0, cpu_busy = 0, cpu_all = 0, read = 0, written = 0, in = 0, out = 0, mem_used = 0, mem_all = 0;
};

// One moment in the graphs: shares are 0 to 1, speeds bytes a second.
struct Sample { double cpu = 0, mem = 0, read = 0, written = 0, in = 0, out = 0; };

// From one to the next. A total that went back (a disk or card taken out) is nothing.
Sample between(const Totals& a, const Totals& b);

// The last five minutes.
class History {
public:
    static constexpr size_t kKept = 150;          // at two seconds each
    static constexpr int kSeconds = 2;
    void add(const Sample& s);
    [[nodiscard]] const std::vector<Sample>& all() const noexcept { return all_; }   // the newest last
private:
    std::vector<Sample> all_;
};

std::string percent(double share);                // "7%"
std::string size(double bytes);                   // "340 KB", "1.2 GB"
std::string speed(double bytes_a_second);         // "1.2 MB/s"
std::string ago(int seconds);                     // "now", "40 s ago", "2 min 10 s ago"
// A round number the graph can end at: never under 100 KB, 1, 2 or 5 times ten.
double ceiling(double most);

struct Process {
    int pid = 0;
    std::string name, user;
    double cpu = 0;                               // percent of one processor
    uint64_t memory = 0;                          // bytes
    char state = 0;
    bool mine = false, app = false;
};

enum class By { Name, Pid, User, Cpu, Memory, State };
struct Sort { By by = By::Cpu; bool down = true; bool operator==(const Sort&) const = default; };
// A heading was clicked: the other way round, or that column (figures from the most).
Sort clicked(Sort now, By by);
std::string sortText(Sort s);                     // for the settings
Sort sortOf(const std::string& text);

std::string stateText(char state);

// Those with that in their name, number or user, in that order.
std::vector<Process> listed(std::vector<Process> all, const std::string& find, Sort sort);

}  // namespace tasks

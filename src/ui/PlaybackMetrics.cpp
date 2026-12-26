#include "FluxPlayer/ui/PlaybackMetrics.h"
#include "FluxPlayer/core/Player.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h> // MinGW-w64 需要先引入 IP 类型，netioapi.h 才会声明 GetIfTable2。
#include <windows.h>
#include <iphlpapi.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#if defined(__APPLE__)
#include <cstring>
#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/socket.h>
#include <net/if.h>
#include <net/route.h>
#include <vector>
#elif defined(__linux__)
#include <fstream>
#include <sstream>
#include <unistd.h>
#endif
#endif

namespace FluxPlayer {

namespace {
void readSystemCounters(PlaybackCounters& out, bool includeNetwork = true) {
#ifdef _WIN32
    auto process = GetCurrentProcess();
    FILETIME created, exited, kernel, user;
    auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    if (GetProcessTimes(process, &created, &exited, &kernel, &user))
        out.processSeconds = (ticks(kernel) + ticks(user)) * 1e-7;
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessMemoryInfo(process, &memory, sizeof(memory)))
        out.residentBytes = memory.WorkingSetSize;
    if (!includeNetwork) return;
    MIB_IF_TABLE2* table = nullptr;
    if (GetIfTable2(&table) == NO_ERROR) {
        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const auto& row = table->Table[i];
            if (row.OperStatus != IfOperStatusUp || row.Type == IF_TYPE_SOFTWARE_LOOPBACK ||
                row.Type == IF_TYPE_TUNNEL || !row.InterfaceAndOperStatusFlags.HardwareInterface) continue;
            out.links[std::to_string(row.InterfaceLuid.Value)] = {row.OutOctets, row.InOctets};
        }
        FreeMibTable(table);
    }
#else
    struct rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
        out.processSeconds = usage.ru_utime.tv_sec + usage.ru_stime.tv_sec +
            (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) * 1e-6;
    }
#if defined(__APPLE__)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info),
                  &count) == KERN_SUCCESS) out.residentBytes = info.resident_size;

    if (!includeNetwork) return;
    // NET_RT_IFLIST2 provides 64-bit counters even on busy long-lived links.
    int mib[] = {CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0};
    size_t size = 0;
    if (sysctl(mib, 6, nullptr, &size, nullptr, 0) || !size) return;
    std::vector<char> buffer(size);
    if (sysctl(mib, 6, buffer.data(), &size, nullptr, 0)) return;
    for (size_t pos = 0; pos + sizeof(if_msghdr) <= size;) {
        if_msghdr msg{};
        std::memcpy(&msg, buffer.data()+pos, sizeof(msg));
        if (msg.ifm_msglen < sizeof(msg.ifm_msglen) || msg.ifm_msglen > size-pos) break;
        const auto* data = buffer.data()+pos;
        pos += msg.ifm_msglen;
        if (msg.ifm_type != RTM_IFINFO2 || msg.ifm_msglen < sizeof(if_msghdr2)) continue;
        if_msghdr2 link{};
        std::memcpy(&link, data, sizeof(link));
        if (!(link.ifm_flags & IFF_UP) || (link.ifm_flags & (IFF_LOOPBACK | IFF_POINTOPOINT))) continue;
        out.links[std::to_string(link.ifm_index)] = {link.ifm_data.ifi_obytes, link.ifm_data.ifi_ibytes};
    }
#elif defined(__linux__)
    long pages, resident;
    const long pageSize = sysconf(_SC_PAGESIZE);
    if (std::ifstream("/proc/self/statm") >> pages >> resident && pageSize > 0)
        out.residentBytes = resident * pageSize;
    if (!includeNetwork) return;
    std::ifstream interfaces("/proc/net/dev");
    std::string line;
    while (std::getline(interfaces, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const auto start = line.find_first_not_of(" \t");
        if (start >= colon) continue;
        const auto name = line.substr(start, colon-start);
        if (name == "lo") continue;
        std::istringstream fields(line.substr(colon+1));
        uint64_t received, sent, unused;
        fields >> received;
        for (int i = 0; i < 7; ++i) fields >> unused;
        if (fields >> sent) out.links[name] = {sent, received};
    }
#endif
#endif
}
} // namespace

void PlaybackMetrics::sampleProcess() {
    PlaybackCounters counters;
    readSystemCounters(counters, false);
    update(std::move(counters), Clock::now());
}

void PlaybackMetrics::sample(const Player& player) {
    const auto time = Clock::now();
    if (sampled_ && time-last_ < std::chrono::seconds(1)) return;
    PlaybackCounters counters;
    readSystemCounters(counters);
    counters.source = player.playbackTraffic();
    if (counters.source) counters.mediaBytes = counters.source->bytes.load(std::memory_order_relaxed);
    update(std::move(counters), time);
}

} // namespace FluxPlayer

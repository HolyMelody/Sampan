// cmd_net.cpp —— net：网络连接
//
// 数据源：GetExtendedTcpTable(TCP_TABLE_OWNER_PID_ALL) / GetExtendedUdpTable(UDP_TABLE_OWNER_PID)，
// IPv4 与 IPv6 各查一遍，PID 再映射成进程名（进程快照只取名字，成本很低）。
// 默认只保留 LISTEN 与 ESTABLISHED，跳过 TIME_WAIT 之类的噪声；
// UDP 没有连接状态，state 记为 "listen"（等价于“无连接监听”），并在 README 里写明。

#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>
#include <iphlpapi.h>
#include <tlhelp32.h>

#include <algorithm>
#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

struct NetRow {
    bool udp = false;
    std::wstring local_addr;
    DWORD local_port = 0;
    std::wstring remote_addr;
    DWORD remote_port = 0;
    std::wstring state;
    DWORD pid = 0;
};

std::wstring StateText(DWORD state) {
    switch (state) {
        case MIB_TCP_STATE_CLOSED: return L"closed";
        case MIB_TCP_STATE_LISTEN: return L"listen";
        case MIB_TCP_STATE_SYN_SENT: return L"syn_sent";
        case MIB_TCP_STATE_SYN_RCVD: return L"syn_recvd";
        case MIB_TCP_STATE_ESTAB: return L"established";
        case MIB_TCP_STATE_FIN_WAIT1: return L"fin_wait1";
        case MIB_TCP_STATE_FIN_WAIT2: return L"fin_wait2";
        case MIB_TCP_STATE_CLOSE_WAIT: return L"close_wait";
        case MIB_TCP_STATE_CLOSING: return L"closing";
        case MIB_TCP_STATE_LAST_ACK: return L"last_ack";
        case MIB_TCP_STATE_TIME_WAIT: return L"time_wait";
        case MIB_TCP_STATE_DELETE_TCB: return L"delete_tcb";
        default: return L"unknown";
    }
}

bool StateVisible(const std::wstring& state) {
    return state == L"listen" || state == L"established";
}

DWORD PortOf(DWORD raw) {
    return static_cast<DWORD>(::ntohs(static_cast<unsigned short>(raw & 0xFFFF)));
}

std::wstring AddrV4(DWORD addr) {
    // dwLocalAddr 是网络字节序；在小端机上按字节读出来就是人类顺序
    const unsigned char* b = reinterpret_cast<const unsigned char*>(&addr);
    wchar_t buf[32];
    ::swprintf_s(buf, L"%u.%u.%u.%u", static_cast<unsigned int>(b[0]),
                 static_cast<unsigned int>(b[1]), static_cast<unsigned int>(b[2]),
                 static_cast<unsigned int>(b[3]));
    return buf;
}

std::wstring AddrV6(const UCHAR addr[16], DWORD scope) {
    sockaddr_in6 sa{};
    sa.sin6_family = AF_INET6;
    sa.sin6_scope_id = scope;
    ::memcpy(&sa.sin6_addr, addr, 16);
    wchar_t buf[128] = {};
    if (::InetNtopW(AF_INET6, &sa.sin6_addr, buf, 128) == nullptr) return L"";
    return buf;
}

bool FetchTcp(std::vector<BYTE>* buf, ULONG family) {
    DWORD size = 0;
    DWORD rc = ::GetExtendedTcpTable(nullptr, &size, FALSE, family, TCP_TABLE_OWNER_PID_ALL, 0);
    if (rc != ERROR_INSUFFICIENT_BUFFER || size == 0) return false;
    buf->assign(static_cast<size_t>(size), 0);
    rc = ::GetExtendedTcpTable(buf->data(), &size, FALSE, family, TCP_TABLE_OWNER_PID_ALL, 0);
    return rc == NO_ERROR;
}

bool FetchUdp(std::vector<BYTE>* buf, ULONG family) {
    DWORD size = 0;
    DWORD rc = ::GetExtendedUdpTable(nullptr, &size, FALSE, family, UDP_TABLE_OWNER_PID, 0);
    if (rc != ERROR_INSUFFICIENT_BUFFER || size == 0) return false;
    buf->assign(static_cast<size_t>(size), 0);
    rc = ::GetExtendedUdpTable(buf->data(), &size, FALSE, family, UDP_TABLE_OWNER_PID, 0);
    return rc == NO_ERROR;
}

}  // namespace

CmdResult CmdNet(Ctx& ctx) {
    WSAStartup(MAKEWORD(2, 2), nullptr);  // InetNtopW 需要 Winsock 已加载

    std::vector<NetRow> rows;
    std::vector<BYTE> buf;

    // IPv4 TCP
    if (FetchTcp(&buf, AF_INET)) {
        auto* table = reinterpret_cast<MIB_TCPTABLE_OWNER_PID*>(buf.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const MIB_TCPROW_OWNER_PID& row = table->table[i];
            NetRow nr;
            nr.local_addr = AddrV4(row.dwLocalAddr);
            nr.local_port = PortOf(row.dwLocalPort);
            nr.remote_addr = AddrV4(row.dwRemoteAddr);
            nr.remote_port = PortOf(row.dwRemotePort);
            nr.state = StateText(row.dwState);
            nr.pid = row.dwOwningPid;
            rows.push_back(std::move(nr));
        }
    }

    // IPv6 TCP
    if (FetchTcp(&buf, AF_INET6)) {
        auto* table = reinterpret_cast<MIB_TCP6TABLE_OWNER_PID*>(buf.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const MIB_TCP6ROW_OWNER_PID& row = table->table[i];
            NetRow nr;
            nr.local_addr = AddrV6(row.ucLocalAddr, row.dwLocalScopeId);
            nr.local_port = PortOf(row.dwLocalPort);
            nr.remote_addr = AddrV6(row.ucRemoteAddr, row.dwRemoteScopeId);
            nr.remote_port = PortOf(row.dwRemotePort);
            nr.state = StateText(row.dwState);
            nr.pid = row.dwOwningPid;
            rows.push_back(std::move(nr));
        }
    }

    // UDP（v4 + v6）
    if (FetchUdp(&buf, AF_INET)) {
        auto* table = reinterpret_cast<MIB_UDPTABLE_OWNER_PID*>(buf.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const MIB_UDPROW_OWNER_PID& row = table->table[i];
            NetRow nr;
            nr.udp = true;
            nr.local_addr = AddrV4(row.dwLocalAddr);
            nr.local_port = PortOf(row.dwLocalPort);
            nr.state = L"listen";
            nr.pid = row.dwOwningPid;
            rows.push_back(std::move(nr));
        }
    }
    if (FetchUdp(&buf, AF_INET6)) {
        auto* table = reinterpret_cast<MIB_UDP6TABLE_OWNER_PID*>(buf.data());
        for (DWORD i = 0; i < table->dwNumEntries; ++i) {
            const MIB_UDP6ROW_OWNER_PID& row = table->table[i];
            NetRow nr;
            nr.udp = true;
            nr.local_addr = AddrV6(row.ucLocalAddr, row.dwLocalScopeId);
            nr.local_port = PortOf(row.dwLocalPort);
            nr.state = L"listen";
            nr.pid = row.dwOwningPid;
            rows.push_back(std::move(nr));
        }
    }

    // PID → 进程名
    std::vector<std::pair<DWORD, std::wstring>> proc_map;
    HANDLE snapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        if (::Process32FirstW(snapshot, &entry)) {
            do {
                proc_map.emplace_back(entry.th32ProcessID, std::wstring(entry.szExeFile));
            } while (::Process32NextW(snapshot, &entry));
        }
        ::CloseHandle(snapshot);
    }

    auto name_of = [&proc_map](DWORD pid) -> std::wstring {
        for (const auto& kv : proc_map) {
            if (kv.first == pid) return kv.second;
        }
        return L"";
    };

    // 默认只看 LISTEN / ESTABLISHED
    std::vector<NetRow> filtered;
    for (auto& row : rows) {
        if (row.udp || StateVisible(row.state)) filtered.push_back(row);
    }

    std::stable_sort(filtered.begin(), filtered.end(), [](const NetRow& a, const NetRow& b) {
        if (a.udp != b.udp) return !a.udp;  // tcp 在前
        if (a.local_port != b.local_port) return a.local_port < b.local_port;
        return a.pid < b.pid;
    });

    std::vector<JsonValue> items;
    for (const NetRow& row : filtered) {
        JsonValue item = JsonValue::Object();
        item.set("proto", JsonValue::Str(row.udp ? "udp" : "tcp"));
        item.set("local_addr", JStr(row.local_addr));
        item.set("local_port", JsonValue::Int(static_cast<long long>(row.local_port)));
        item.set("remote_addr", JStrOrNull(row.remote_addr));
        item.set("remote_port",
                 row.remote_port != 0 ? JsonValue::Int(static_cast<long long>(row.remote_port))
                                      : JsonValue::Null());
        item.set("state", JStr(row.state));
        item.set("pid", JsonValue::Int(static_cast<long long>(row.pid)));
        item.set("process", JStrOrNull(name_of(row.pid)));
        items.push_back(std::move(item));
    }

    WSACleanup();

    CmdResult r;
    r.body = MakeList(ctx, std::move(items), static_cast<long long>(filtered.size()));
    return r;
}

// cmd_sys.cpp —— version / sys
//
// sys 是整机概况（一个对象，不是列表）：主机名、系统版本、CPU、内存、分页文件、显卡。
// 版本号走 ntdll!RtlGetVersion：注册表 HKLM\...\CurrentVersion 的数值是给老程序看的
// 兼容性谎言（Win10 上最高只报到 6.2/10.0），不能用它判断。
// 分页文件大小由 GetPerformanceInfo 的提交上限推算：提交上限 = 物理内存 + 分页文件。

#include <windows.h>

#include <dxgi.h>
#include <psapi.h>
#include <winternl.h>

#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

typedef LONG(WINAPI* RtlGetVersionFn)(PRTL_OSVERSIONINFOW);

bool QueryVersion(RTL_OSVERSIONINFOW* vi) {
    HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    RtlGetVersionFn fn =
        reinterpret_cast<RtlGetVersionFn>(::GetProcAddress(ntdll, "RtlGetVersion"));
    if (!fn) return false;
    ::ZeroMemory(vi, sizeof(*vi));
    vi->dwOSVersionInfoSize = sizeof(*vi);
    return fn(vi) == 0;  // STATUS_SUCCESS
}

std::wstring EditionName() {
    std::wstring id;
    ::RegReadString(HKEY_LOCAL_MACHINE,
                    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"EditionID", &id);
    if (id.empty()) return L"";

    struct Map {
        const wchar_t* id;
        const wchar_t* name;
    };
    static const Map kMap[] = {
        {L"Professional", L"专业版"},
        {L"ProfessionalN", L"专业版 N"},
        {L"ProfessionalWorkstation", L"专业工作站版"},
        {L"ProfessionalEducation", L"专业教育版"},
        {L"Core", L"家庭版"},
        {L"CoreN", L"家庭版 N"},
        {L"CoreSingleLanguage", L"家庭单语言版"},
        {L"CoreCountrySpecific", L"家庭中文版"},
        {L"Education", L"教育版"},
        {L"Enterprise", L"企业版"},
        {L"EnterpriseS", L"企业版 LTSC"},
        {L"IoTEnterprise", L"物联网企业版"},
        {L"IoTEnterpriseS", L"物联网企业版 LTSC"},
        {L"ServerRdsh", L"多人会话版"},
    };
    for (const auto& m : kMap) {
        if (id == m.id) return m.name;
    }
    return id;  // 未知版本直接给注册表里的原名，不猜
}

std::wstring ArchName() {
    SYSTEM_INFO si{};
    ::GetNativeSystemInfo(&si);
    switch (si.wProcessorArchitecture) {
        case PROCESSOR_ARCHITECTURE_AMD64: return L"x64";
        case PROCESSOR_ARCHITECTURE_ARM64: return L"arm64";
        case PROCESSOR_ARCHITECTURE_INTEL: return L"x86";
        case PROCESSOR_ARCHITECTURE_ARM: return L"arm";
        default: return L"unknown";
    }
}

void CpuInfo(std::wstring* name, int* physical, int* logical, long long* mhz) {
    ::RegReadString(HKEY_LOCAL_MACHINE,
                    L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                    L"ProcessorNameString", name);
    *name = Trim(*name);

    DWORD mhz_value = 0;
    if (::RegReadDword(HKEY_LOCAL_MACHINE,
                       L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz",
                       &mhz_value)) {
        *mhz = static_cast<long long>(mhz_value);
    } else {
        *mhz = -1;
    }

    // 物理核数：按 RelationProcessorCore 条目数算（混合架构下 P 核 + E 核各算一个）
    *physical = 0;
    DWORD len = 0;
    ::GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len > 0) {
        std::vector<BYTE> buf(static_cast<size_t>(len));
        if (::GetLogicalProcessorInformationEx(
                RelationProcessorCore,
                reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buf.data()),
                &len)) {
            DWORD off = 0;
            while (off + sizeof(DWORD) <= len) {
                auto* entry = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(
                    buf.data() + off);
                if (entry->Relationship == RelationProcessorCore) ++*physical;
                if (entry->Size == 0) break;
                off += entry->Size;
            }
        }
    }
    *logical = static_cast<int>(::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
}

std::wstring GpuName() {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(::CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                   reinterpret_cast<void**>(&factory))) ||
        !factory) {
        return L"";
    }
    std::wstring name;
    for (UINT i = 0;; ++i) {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(i, &adapter) != S_OK) break;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) &&
            (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            // 跳过“基础显示适配器”之类的软件实现，取第一块真卡
            name.assign(desc.Description);
            adapter->Release();
            if (!name.empty()) break;
            continue;
        }
        adapter->Release();
    }
    factory->Release();
    return name;
}

}  // namespace

CmdResult CmdVersion(Ctx& ctx) {
    (void)ctx;
    CmdResult r;
    r.body.set("name", JsonValue::Str("fzs"));
    r.body.set("version", JsonValue::Str("0.1.0"));
    r.body.set("build", JsonValue::Str("2026-12-12"));
    r.body.set("arch", JsonValue::Str("x64"));
    return r;
}

CmdResult CmdSys(Ctx& ctx) {
    (void)ctx;
    CmdResult r;

    WCHAR computer[256] = {};
    DWORD computer_len = 256;
    bool has_computer = ::GetComputerNameW(computer, &computer_len) != FALSE;
    std::wstring computer_name = has_computer
                                     ? std::wstring(computer, computer_len)
                                     : std::wstring();

    RTL_OSVERSIONINFOW vi{};
    bool has_version = QueryVersion(&vi);

    std::wstring family;
    std::wstring version_text;
    long long build = -1;
    if (has_version) {
        // 22000 是 Win11 的起点；19045 这类都属于 Win10 分支
        family = (vi.dwMajorVersion >= 10 && vi.dwBuildNumber >= 22000) ? L"Windows 11"
                                                                       : L"Windows 10";
        wchar_t buf[64];
        ::swprintf_s(buf, L"%lu.%lu.%lu", vi.dwMajorVersion, vi.dwMinorVersion,
                     vi.dwBuildNumber);
        version_text = buf;
        build = static_cast<long long>(vi.dwBuildNumber);
    } else {
        family = L"Windows";
    }
    std::wstring edition = EditionName();
    std::wstring os_name = edition.empty() ? family : family + L" " + edition;

    std::wstring arch = ArchName();

    long long uptime_sec = static_cast<long long>(::GetTickCount64() / 1000);
    long long boot_time = UnixNow() - uptime_sec;

    std::wstring cpu_name;
    int physical = 0;
    int logical = 0;
    long long mhz = -1;
    CpuInfo(&cpu_name, &physical, &logical, &mhz);

    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    long long mem_total = -1;
    long long mem_available = -1;
    double mem_used_pct = 0.0;
    if (::GlobalMemoryStatusEx(&mem)) {
        mem_total = static_cast<long long>(mem.ullTotalPhys);
        mem_available = static_cast<long long>(mem.ullAvailPhys);
        if (mem_total > 0) {
            mem_used_pct = static_cast<double>(mem_total - mem_available) * 100.0 /
                           static_cast<double>(mem_total);
        }
    }

    // 分页文件：提交上限减去物理内存即分页文件容量；
    // 已用部分取“已提交但不在物理内存里”的量，和任务管理器口径接近。
    long long pagefile_total = -1;
    long long pagefile_used = -1;
    PERFORMANCE_INFORMATION perf{};
    if (::GetPerformanceInfo(&perf, sizeof(perf))) {
        ULONGLONG page = perf.PageSize;
        ULONGLONG phys_total = static_cast<ULONGLONG>(perf.PhysicalTotal) * page;
        ULONGLONG phys_avail = static_cast<ULONGLONG>(perf.PhysicalAvailable) * page;
        ULONGLONG commit_limit = static_cast<ULONGLONG>(perf.CommitLimit) * page;
        ULONGLONG commit_total = static_cast<ULONGLONG>(perf.CommitTotal) * page;
        pagefile_total =
            commit_limit > phys_total ? static_cast<long long>(commit_limit - phys_total) : 0;
        ULONGLONG phys_used = phys_total > phys_avail ? phys_total - phys_avail : 0;
        pagefile_used =
            commit_total > phys_used ? static_cast<long long>(commit_total - phys_used) : 0;
    }

    r.body.set("computer_name", JStr(computer_name));
    r.body.set("os_name", JStr(os_name));
    r.body.set("os_version", JStr(version_text));
    r.body.set("os_build", JIntOrNull(build));
    r.body.set("arch", JStr(arch));
    r.body.set("boot_time", JsonValue::Int(boot_time));
    r.body.set("uptime_sec", JsonValue::Int(uptime_sec));
    r.body.set("cpu_name", JStr(cpu_name));
    r.body.set("cpu_cores_physical", JsonValue::Int(physical));
    r.body.set("cpu_cores_logical", JsonValue::Int(logical));
    r.body.set("cpu_mhz", JIntOrNull(mhz));
    r.body.set("mem_total", JIntOrNull(mem_total));
    r.body.set("mem_available", JIntOrNull(mem_available));
    r.body.set("mem_used_pct", JsonValue::Real(mem_used_pct));
    r.body.set("pagefile_total", JIntOrNull(pagefile_total));
    r.body.set("pagefile_used", JIntOrNull(pagefile_used));
    r.body.set("gpu_name", JStrOrNull(GpuName()));
    // 整机概况同样是“一条记录”，--fields 一样要能裁剪，不然调用方无法省流量
    if (!ctx.opt.fields.empty()) ::ApplyFields(r.body, ctx.opt.fields);
    return r;
}

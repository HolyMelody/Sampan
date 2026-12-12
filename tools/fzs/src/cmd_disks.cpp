// cmd_disks.cpp —— disks：卷与物理盘
//
// 卷走 GetLogicalDriveStringsW + GetDriveTypeW + GetVolumeInformationW +
// GetDiskFreeSpaceExW；物理盘走 \\.\PhysicalDriveN + IOCTL_STORAGE_QUERY_PROPERTY。
// 健康状态用 IOCTL_STORAGE_PREDICT_FAILURE（SMART 预测故障位），非管理员常常打不开
// 物理盘句柄，这时 health 明确给 "unknown"，不猜。
//
// 温度（temp_c）：只有 NVMe 盘尝试读 SMART/Health 日志页（LID 0x02）。
// SATA 温度需要 ATA SMART 直通命令，各家驱动行为不一致，实现里没有做，
// 所以 SATA 盘的 temp_c 一律 null —— 宁可空着，也不编一个看起来合理的数字。

#include <windows.h>

#include <winioctl.h>

#include <algorithm>
#include <cwchar>
#include <string>
#include <vector>

#include "commands.h"
#include "util.h"

namespace {

std::wstring DriveTypeName(DWORD type) {
    switch (type) {
        case DRIVE_FIXED: return L"fixed";
        case DRIVE_REMOVABLE: return L"removable";
        case DRIVE_REMOTE: return L"network";
        case DRIVE_CDROM: return L"cdrom";
        case DRIVE_RAMDISK: return L"ramdisk";
        default: return L"unknown";
    }
}

double Percent(long long used, long long total) {
    if (total <= 0) return 0.0;
    double pct = static_cast<double>(used) * 100.0 / static_cast<double>(total);
    if (pct < 0.0) pct = 0.0;
    if (pct > 100.0) pct = 100.0;
    return pct;
}

std::wstring InterfaceName(STORAGE_BUS_TYPE bus) {
    switch (bus) {
        case BusTypeNvme: return L"NVMe";
        case BusTypeSata: return L"SATA";
        case BusTypeAtapi: return L"SATA";
        case BusTypeAta: return L"SATA";
        case BusTypeUsb: return L"USB";
        case BusTypeScsi: return L"SCSI";
        case BusTypeSas: return L"SAS";
        case BusTypeMmc: return L"MMC";
        case BusTypeSd: return L"SD";
        case BusTypeRAID: return L"RAID";
        default: return L"other";
    }
}

// NVMe SMART/Health 日志页里前两字节是复合温度（开尔文）。
// 返回摄氏度；拿不到或不合理（例如厂商用 0 表示不支持）给 -1。
int NvmeTempC(HANDLE h) {
    struct Buffer {
        STORAGE_PROTOCOL_SPECIFIC_DATA data;
        BYTE payload[512];
    };
    Buffer buf{};
    buf.data.ProtocolType = ProtocolTypeNvme;
    buf.data.DataType = NVMeDataTypeLogPage;
    buf.data.ProtocolDataRequestValue = 2;  // SMART / Health Information
    buf.data.ProtocolDataRequestSubValue = 0;
    buf.data.ProtocolDataOffset = static_cast<DWORD>(sizeof(STORAGE_PROTOCOL_SPECIFIC_DATA));
    buf.data.ProtocolDataLength = static_cast<DWORD>(sizeof(buf.payload));

    DWORD returned = 0;
    if (!::DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &buf, sizeof(buf), &buf,
                           sizeof(buf), &returned, nullptr)) {
        return -1;
    }
    unsigned int kelvin = static_cast<unsigned int>(buf.payload[0]) |
                          (static_cast<unsigned int>(buf.payload[1]) << 8);
    // 合理区间：0~100 ℃（273~373 K）。超出说明数据布局与预期不同，不采信。
    if (kelvin < 273 || kelvin > 373) return -1;
    return static_cast<int>(kelvin) - 273;
}

JsonValue VolumeItem(const std::wstring& root) {
    DWORD type = ::GetDriveTypeW(root.c_str());

    WCHAR label[128] = {};
    WCHAR fs[64] = {};
    ::GetVolumeInformationW(root.c_str(), label, 128, nullptr, nullptr, nullptr, fs, 64);

    ULARGE_INTEGER free_to_caller{};
    ULARGE_INTEGER total{};
    ULARGE_INTEGER total_free{};
    long long total_bytes = 0;
    long long free_bytes = 0;
    // 光驱无盘、断开的网络盘会失败：容量给 0，但条目保留（“这个盘位存在”本身是信息）
    if (::GetDiskFreeSpaceExW(root.c_str(), &free_to_caller, &total, &total_free)) {
        total_bytes = static_cast<long long>(total.QuadPart);
        free_bytes = static_cast<long long>(total_free.QuadPart);
    }

    JsonValue item = JsonValue::Object();
    item.set("letter", JStr(root.substr(0, 2)));
    item.set("label", JStrOrNull(std::wstring(label)));
    item.set("fs", JStrOrNull(std::wstring(fs)));
    item.set("total", JsonValue::Int(total_bytes));
    item.set("free", JsonValue::Int(free_bytes));
    item.set("used_pct", JsonValue::Real(Percent(total_bytes - free_bytes, total_bytes)));
    item.set("type", JStr(DriveTypeName(type)));
    return item;
}

JsonValue PhysicalItem(int index, HANDLE h) {
    STORAGE_PROPERTY_QUERY query{};
    query.PropertyId = StorageDeviceProperty;
    query.QueryType = PropertyStandardQuery;

    // 描述符长度不定，缓冲区给足，后面按 Offset 取字符串
    BYTE buffer[1024] = {};
    DWORD returned = 0;
    JsonValue item = JsonValue::Object();
    item.set("index", JsonValue::Int(index));

    std::wstring model;
    STORAGE_BUS_TYPE bus = BusTypeUnknown;
    if (::DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), buffer,
                          sizeof(buffer), &returned, nullptr)) {
        auto* desc = reinterpret_cast<STORAGE_DEVICE_DESCRIPTOR*>(buffer);
        bus = desc->BusType;
        std::wstring vendor;
        std::wstring product;
        // 描述符里的厂商/型号是 ANSI 字符串，按系统代码页转宽字符
        if (desc->VendorIdOffset != 0 && desc->VendorIdOffset < returned) {
            vendor = Trim(FromAnsi(reinterpret_cast<const char*>(buffer + desc->VendorIdOffset)));
        }
        if (desc->ProductIdOffset != 0 && desc->ProductIdOffset < returned) {
            product =
                Trim(FromAnsi(reinterpret_cast<const char*>(buffer + desc->ProductIdOffset)));
        }
        model = vendor.empty() ? product : (product.empty() ? vendor : vendor + L" " + product);
        model = Trim(model);
    }

    GET_LENGTH_INFORMATION length{};
    long long size = -1;
    if (::DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, nullptr, 0, &length,
                          sizeof(length), &returned, nullptr)) {
        size = static_cast<long long>(length.Length.QuadPart);
    }
    if (size < 0) {
        // 零访问句柄下 GET_LENGTH_INFO 往往被拒（它要读权限），
        // 几何信息这条路径在查询级别就能过，拿到的 DiskSize 是同一个数
        BYTE geometry[sizeof(DISK_GEOMETRY_EX) + 512] = {};
        if (::DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, nullptr, 0, geometry,
                              sizeof(geometry), &returned, nullptr)) {
            auto* geo = reinterpret_cast<DISK_GEOMETRY_EX*>(geometry);
            size = static_cast<long long>(geo->DiskSize.QuadPart);
        }
    }

    // SMART 预测故障：非管理员通常打不开物理盘，失败就是 unknown
    std::wstring health = L"unknown";
    STORAGE_PREDICT_FAILURE predict{};
    if (::DeviceIoControl(h, IOCTL_STORAGE_PREDICT_FAILURE, nullptr, 0, &predict,
                          sizeof(predict), &returned, nullptr)) {
        health = predict.PredictFailure != 0 ? L"warning" : L"ok";
    }

    int temp = bus == BusTypeNvme ? NvmeTempC(h) : -1;

    item.set("model", JStrOrNull(model));
    item.set("size", JIntOrNull(size));
    item.set("interface", JStr(InterfaceName(bus)));
    item.set("health", JStr(health));
    item.set("temp_c", temp >= 0 ? JsonValue::Int(temp) : JsonValue::Null());
    return item;
}

}  // namespace

CmdResult CmdDisks(Ctx& ctx) {
    CmdResult r;

    // 卷
    WCHAR drives[1024] = {};
    DWORD len = ::GetLogicalDriveStringsW(1023, drives);
    std::vector<JsonValue> volumes;
    if (len > 0) {
        for (const WCHAR* p = drives; *p; p += std::wcslen(p) + 1) {
            volumes.push_back(VolumeItem(std::wstring(p)));
        }
    }

    // 物理盘：编号连续，遇到“文件不存在”就认为到头了
    std::vector<JsonValue> physical;
    for (int index = 0; index < 32; ++index) {
        wchar_t path[64];
        ::swprintf_s(path, L"\\\\.\\PhysicalDrive%d", index);
        HANDLE h = ::CreateFileW(path, GENERIC_READ,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                 OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD err = ::GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) break;
            if (err == ERROR_ACCESS_DENIED) {
                // 非管理员通常没有物理盘的读权限；零访问句柄还能放行一部分 IOCTL，
                // 能拿到多少算多少，拿不到的字段给 null
                h = ::CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                  OPEN_EXISTING, 0, nullptr);
                if (h == INVALID_HANDLE_VALUE) continue;
            } else {
                continue;
            }
        }
        physical.push_back(PhysicalItem(index, h));
        ::CloseHandle(h);
    }

    JsonValue body = JsonValue::Object();
    JsonValue vol_arr = JsonValue::Array();
    for (auto& v : volumes) {
        if (!ctx.opt.fields.empty()) ::ApplyFields(v, ctx.opt.fields);
        vol_arr.push(std::move(v));
    }
    JsonValue phy_arr = JsonValue::Array();
    for (auto& p : physical) {
        if (!ctx.opt.fields.empty()) ::ApplyFields(p, ctx.opt.fields);
        phy_arr.push(std::move(p));
    }
    body.set("volumes", std::move(vol_arr));
    body.set("physical", std::move(phy_arr));
    r.body = std::move(body);
    return r;
}

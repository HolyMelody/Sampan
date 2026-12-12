// util.h —— 通用小工具
//
// 编码转换、时间换算、注册表读取、文件版本信息、命令行拆解。
// 全部走 Win32 API：不调 shell、不调 powershell、不写任何临时文件。

#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

std::string ToUtf8(const std::wstring& w);
// 系统 API 里有些字符串仍是 ANSI（例如物理盘描述符里的厂商名），按 ACP 转宽字符
std::wstring FromAnsi(const char* s);
std::wstring Trim(const std::wstring& s);

// 大小写不敏感子串 / 相等（只按 ASCII 折叠，够用于进程名、服务名这类标识符）
bool IContains(const std::wstring& haystack, const std::wstring& needle);
bool IEqual(const std::wstring& a, const std::wstring& b);

long long UnixNow();
// FILETIME → Unix 秒；无效（早于 1970 或为 0）时 valid=false 并返回 0
long long FileTimeToUnix(const FILETIME& ft, bool* valid);

// 注册表读取。extra 传 KEY_WOW64_64KEY / KEY_WOW64_32KEY，用来显式选视图。
bool RegReadString(HKEY root, const wchar_t* subkey, const wchar_t* name,
                   std::wstring* out, DWORD extra = 0);
bool RegReadDword(HKEY root, const wchar_t* subkey, const wchar_t* name,
                  DWORD* out, DWORD extra = 0);
bool RegReadBinary(HKEY root, const wchar_t* subkey, const wchar_t* name,
                   std::vector<BYTE>* out, DWORD extra = 0);

// 已经持有子键句柄时用这三个，免得为了读一个值再按路径打开一次
bool RegValueString(HKEY key, const wchar_t* name, std::wstring* out);
bool RegValueDword(HKEY key, const wchar_t* name, DWORD* out);
bool RegValueBinary(HKEY key, const wchar_t* name, std::vector<BYTE>* out);

// 从启动命令行里取出可执行文件路径："C:\a\b.exe" -x → C:\a\b.exe
std::wstring CommandExePath(const std::wstring& command);
// 文件版本信息里的 CompanyName；拿不到返回空串（可能是无版本资源的脚本、批处理）
std::wstring FileCompanyName(const std::wstring& path);
// 路径含空格就加双引号，重新拼出可读的命令行
std::wstring QuotePath(const std::wstring& path);

// 注册表多字符串（REG_MULTI_SZ）拼成一行便于阅读
std::wstring JoinMultiSz(const std::vector<std::wstring>& parts);

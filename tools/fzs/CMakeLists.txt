# fzs（飞舟系统）独立工程
#
# 这个文件自成一体，不参与主程序构建：不往根 CMakeLists 挂 add_subdirectory，
# 也不读主仓库的任何 cmake 模块。目标只有一个：tools/fzs/build/fzs.exe。
#
#   cmake -S tools\fzs -B tools\fzs\build -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build tools\fzs\build
#
# 产物是静态链接 CRT 的单文件，拷到没装 VC 运行库的机器上也能跑。

cmake_minimum_required(VERSION 3.20)
project(fzs VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(fzs
    src/main.cpp
    src/json.cpp
    src/util.cpp
    src/options.cpp
    src/commands.cpp
    src/cmd_sys.cpp
    src/cmd_disks.cpp
    src/cmd_procs.cpp
    src/cmd_services.cpp
    src/cmd_net.cpp
    src/cmd_startup.cpp
    src/cmd_tasks.cpp
    src/taskwalk.cpp
    src/cmd_soft.cpp
    src/cmd_accounts.cpp
    src/cmd_shares.cpp
    src/cmd_env.cpp
    src/selftest.cpp
)

if(NOT MSVC)
    message(FATAL_ERROR "fzs 只支持 MSVC：纯 Win32 API + 静态 CRT 是既定约束。")
endif()

# 静态 CRT：目标机不装 VC 运行库也能跑（验收项：dumpbin 里不能出现 VCRUNTIME*.dll）
set_property(TARGET fzs PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")

target_compile_definitions(fzs PRIVATE
    UNICODE _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _CRT_SECURE_NO_WARNINGS
)
# /O2 /LTCG 让单文件尽量小；/W4 下必须零警告
target_compile_options(fzs PRIVATE /W4 /O2 /utf-8 /EHsc /GL /Gw)
target_link_options(fzs PRIVATE /LTCG /OPT:REF /OPT:ICF)

# 全是系统自带的导入库，没有第三方依赖
target_link_libraries(fzs PRIVATE
    psapi       # GetProcessMemoryInfo / GetPerformanceInfo
    advapi32    # 注册表、服务控制、令牌
    netapi32    # NetUserEnum / NetShareEnum / NetLocalGroupGetMembers
    userenv     # 无（shell 侧仍留作兜底）
    shell32     # SHGetKnownFolderPath / IShellLink
    ole32       # COM（计划任务、快捷方式）
    oleaut32    # VARIANT / SysAllocString
    dxgi        # 显卡名
    version     # 文件版本信息里的公司名
    ws2_32      # 地址格式化
    iphlpapi    # GetExtendedTcpTable / GetExtendedUdpTable
    taskschd    # 计划任务 CLSID/IID 定义
    uuid        # CLSID / IID 符号
)

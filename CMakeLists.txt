# 1. 基础要求：最低 CMake 版本和 C++ 版本
cmake_minimum_required(VERSION 3.12)
project(sitekeeper VERSION 1.0.0 LANGUAGES C CXX)

include(CTest)

# 2. 强制使用 C++11（不依赖编译器默认设置）
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF) # 使用 -std=c++11 而不是 gnu++11

# 3. 设置可执行文件输出目录（统一放到根目录的 out/ 下）
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/out)
# 对于多配置生成器（如 VS2019），每个配置单独建子文件夹
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_SOURCE_DIR}/out/Debug)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_SOURCE_DIR}/out/Release)

# 4. 寻找多线程库 (Linux 下必须，Windows 下自动兼容)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

# 5. 收集源码 (自动搜索 src/ 下所有的 .cpp 文件；CONFIGURE_DEPENDS 便于新增文件后自动重配置)
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "src/*.cpp")

# 5.1 libmodbus：Windows 用内置源码编静态库；Linux 直接链接系统 libmodbus
if(WIN32)
    set(LIBMODBUS_DIR ${CMAKE_SOURCE_DIR}/third_party/libmodbus)

    # 生成版本头：modbus.h 会 include "modbus-version.h"，仓库里只有 .in 模板
    set(LIBMODBUS_VERSION_MAJOR 3)
    set(LIBMODBUS_VERSION_MINOR 1)
    set(LIBMODBUS_VERSION_MICRO 10)
    set(LIBMODBUS_VERSION "3.1.10")
    configure_file(${LIBMODBUS_DIR}/src/modbus-version.h.in
                   ${CMAKE_BINARY_DIR}/libmodbus-version/modbus-version.h @ONLY)

    add_library(modbus STATIC
        ${LIBMODBUS_DIR}/src/modbus.c
        ${LIBMODBUS_DIR}/src/modbus-data.c
        ${LIBMODBUS_DIR}/src/modbus-rtu.c
        ${LIBMODBUS_DIR}/src/modbus-tcp.c)
    target_include_directories(modbus PUBLIC
        ${LIBMODBUS_DIR}/src
        ${CMAKE_BINARY_DIR}/libmodbus-version)
    target_compile_definitions(modbus PUBLIC MODBUS_STATIC)
    target_link_libraries(modbus PUBLIC ws2_32)
else()
    # Debian: apt install libmodbus-dev（无需 pkg-config）
    find_path(LIBMODBUS_INCLUDE_DIR NAMES modbus.h PATH_SUFFIXES modbus)
    find_library(LIBMODBUS_LIBRARY NAMES modbus)
    if(NOT LIBMODBUS_INCLUDE_DIR OR NOT LIBMODBUS_LIBRARY)
        message(FATAL_ERROR "未找到系统 libmodbus，请安装 libmodbus-dev")
    endif()
    add_library(modbus INTERFACE)
    target_include_directories(modbus INTERFACE ${LIBMODBUS_INCLUDE_DIR})
    target_link_libraries(modbus INTERFACE ${LIBMODBUS_LIBRARY})
endif()

# 5.2 mathexpr：表达式求值（第三方源码编静态库）
add_library(mathexpr STATIC
    ${CMAKE_SOURCE_DIR}/third_party/mathexpr/mathexpr.cpp
    ${CMAKE_SOURCE_DIR}/third_party/mathexpr/math_expr.c)
target_include_directories(mathexpr PUBLIC ${CMAKE_SOURCE_DIR}/third_party/mathexpr)
if(MSVC)
    target_compile_options(mathexpr PRIVATE /bigobj)
endif()

# 6. 生成主程序目标
add_executable(${PROJECT_NAME} ${SOURCES})

# 7. 链接多线程库、libmodbus 与 mathexpr
target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads modbus mathexpr)

# 8. 头文件搜索路径：src 为根相对包含，third_party 放 header-only 库
target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/third_party)

# 9. MSVC 下源码含中文，强制按 UTF-8 解析
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8)
endif()

# 10. 本地调试用 Modbus TCP 从站模拟器
add_executable(modbus_sim tools/modbus_sim.cpp)
target_link_libraries(modbus_sim PRIVATE modbus)
if(MSVC)
    target_compile_options(modbus_sim PRIVATE /utf-8)
endif()

# 11. 功能测试（ctest 运行），排除含 main 的入口文件
if(BUILD_TESTING)
    set(TEST_SOURCES ${SOURCES})
    list(FILTER TEST_SOURCES EXCLUDE REGEX "/sitekeeper\\.cpp$")
    add_executable(sitekeeper_tests tests/sitekeeper_tests.cpp ${TEST_SOURCES})
    target_link_libraries(sitekeeper_tests PRIVATE Threads::Threads modbus mathexpr)
    target_include_directories(sitekeeper_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/third_party)
    if(MSVC)
        target_compile_options(sitekeeper_tests PRIVATE /utf-8)
    endif()
    add_test(NAME sitekeeper_tests COMMAND sitekeeper_tests)
endif()
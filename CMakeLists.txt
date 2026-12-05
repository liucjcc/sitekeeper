# 1. 基础要求：最低 CMake 版本和 C++ 版本
cmake_minimum_required(VERSION 3.10)
project(sitekeeper VERSION 1.0.0 LANGUAGES C CXX)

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

# 5. 收集源码 (自动搜索 src/ 下所有的 .cpp 文件)
file(GLOB_RECURSE SOURCES "src/*.cpp")

# 5.1 内置 libmodbus（上游不带 CMake，直接编源文件为静态库）
set(LIBMODBUS_DIR ${CMAKE_SOURCE_DIR}/third_party/libmodbus)
add_library(modbus STATIC
    ${LIBMODBUS_DIR}/src/modbus.c
    ${LIBMODBUS_DIR}/src/modbus-data.c
    ${LIBMODBUS_DIR}/src/modbus-rtu.c
    ${LIBMODBUS_DIR}/src/modbus-tcp.c)
target_include_directories(modbus PUBLIC ${LIBMODBUS_DIR}/src)
target_compile_definitions(modbus PUBLIC MODBUS_STATIC)
if(WIN32)
    target_link_libraries(modbus PUBLIC ws2_32)
endif()

# 6. 生成主程序目标
add_executable(${PROJECT_NAME} ${SOURCES})

# 7. 链接多线程库与 libmodbus
target_link_libraries(${PROJECT_NAME} PRIVATE Threads::Threads modbus)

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
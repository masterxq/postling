# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: BSD-3-Clause

# The measurement module, built on its own (not part of the application's
# build): cmake -S autotests/perf -B <dir> && cmake --build <dir>
cmake_minimum_required(VERSION 3.20)
project(postling-perf LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui DBus Qml Quick)

add_library(postling-perf MODULE perf.cpp)
target_link_libraries(postling-perf PRIVATE Qt6::Core Qt6::Gui Qt6::DBus Qt6::Qml Qt6::Quick)

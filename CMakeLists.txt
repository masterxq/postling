# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: BSD-3-Clause
cmake_minimum_required(VERSION 3.20)
project(postling LANGUAGES CXX VERSION 0.3.0)

# TUXLING: the build for the tuxling system (lull for background work, the
# system-wide back navigation of its Kirigami).
option(TUXLING "Build with the extensions of the tuxling system" OFF)
# The inboxes on a car display: the service answers org.linauto.CarApp1, the car user interface of linauto draws them.
option(LINAUTO "Inboxes on a car display through linauto (needs liblinauto-car)" ON)

find_package(ECM 6.0 REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})
include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(ECMAddTests)
include(ECMQmlModule)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui DBus Network Qml Quick QuickControls2 WebEngineQuick)
find_package(KF6 6.0 REQUIRED COMPONENTS CoreAddons Config I18n Notifications DBusAddons Kirigami People Mime)
find_package(KPim6IMAP REQUIRED)
find_package(KPim6SMTP REQUIRED)
find_package(SQLite3 REQUIRED)
if(TUXLING)
    find_package(LullClient 0.2 REQUIRED)
endif()
if(LINAUTO)
    find_package(LinautoCar 1 REQUIRED)
endif()

add_subdirectory(src)
add_subdirectory(data)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_subdirectory(autotests)
endif()

ki18n_install(po)
message(STATUS "TUXLING: ${TUXLING}, LINAUTO: ${LINAUTO}")

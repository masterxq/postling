# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: BSD-3-Clause

# Shared by the service and the application: schema and SQLite access.
add_library(postling-common STATIC
    common/schema.cpp
    common/settings.cpp
    common/sqlite.cpp
)
set_target_properties(postling-common PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(postling-common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/common)
target_link_libraries(postling-common PUBLIC Qt6::Core SQLite3::SQLite3 PRIVATE KF6::ConfigCore)
target_compile_definitions(postling-common PUBLIC POSTLING_VERSION="${PROJECT_VERSION}")
if(TUXLING)
    target_compile_definitions(postling-common PUBLIC TUXLING)
endif()

# The writer; also linked into the tests.
add_library(postlingd-core STATIC
    daemon/accounts.cpp
    daemon/engine.cpp
    daemon/idlewatch.cpp
    daemon/imaprun.cpp
    daemon/mime.cpp
    daemon/notifier.cpp
    daemon/service.cpp
    daemon/store.cpp
)
target_include_directories(postlingd-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/daemon)
target_link_libraries(postlingd-core PUBLIC postling-common Qt6::DBus Qt6::Network KPim6::IMAP KPim6::SMTP KF6::Mime
    KF6::ConfigCore KF6::I18n KF6::Notifications KF6::People)

if(TUXLING)
    target_link_libraries(postlingd-core PUBLIC Lull::Client)
endif()

add_executable(postlingd daemon/main.cpp)
target_link_libraries(postlingd PRIVATE postlingd-core)
if(LINAUTO)
    target_sources(postlingd PRIVATE daemon/carapp.cpp)
    target_link_libraries(postlingd PRIVATE Linauto::Car)
    target_compile_definitions(postlingd PRIVATE LINAUTO)
endif()
install(TARGETS postlingd DESTINATION ${KDE_INSTALL_LIBEXECDIR})

# For development: one synchronisation of one server into a database.
add_executable(postling-probe daemon/probe.cpp)
target_link_libraries(postling-probe PRIVATE postlingd-core)

# For development and tests: KOnlineAccounts with one account of a test server.
add_executable(postling-fakeaccounts daemon/fakeaccounts.cpp)
target_link_libraries(postling-fakeaccounts PRIVATE Qt6::Core Qt6::DBus)

# The application
qt_add_executable(postling
    app/addresses.cpp
    app/backend.cpp
    app/composer.cpp
    app/config.cpp
    app/foldermodel.cpp
    app/main.cpp
    app/message.cpp
    app/messagemodel.cpp
)
foreach(file AccountPage ComposePage HtmlHost FolderDrawer FolderPicker Main MessageDelegate MessageListPage MessagePage SettingsPage)
    set_source_files_properties(app/qml/${file}.qml PROPERTIES QT_RESOURCE_ALIAS ${file}.qml)
endforeach()
# BackHandler takes part in the system-wide back navigation with TUXLING;
# the Kirigami of other systems does not have it.
# (POSTLING_BACK_NAVIGATION=OFF: for a TUXLING build that runs with such a
# Kirigami, as in the development container.)
option(POSTLING_BACK_NAVIGATION "Take part in the system-wide back navigation" ${TUXLING})
if(POSTLING_BACK_NAVIGATION)
    set(back_handler app/qml/tuxling/BackHandler.qml)
else()
    set(back_handler app/qml/plain/BackHandler.qml)
endif()
set_source_files_properties(${back_handler} PROPERTIES QT_RESOURCE_ALIAS BackHandler.qml)
qt_add_qml_module(postling
    URI io.github.masterxq.postling
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    QML_FILES
        ${back_handler}
        app/qml/AccountPage.qml
        app/qml/ComposePage.qml
        app/qml/FolderDrawer.qml
        app/qml/HtmlHost.qml
        app/qml/FolderPicker.qml
        app/qml/Main.qml
        app/qml/MessageDelegate.qml
        app/qml/MessageListPage.qml
        app/qml/MessagePage.qml
        app/qml/SettingsPage.qml
)
target_include_directories(postling PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app)
target_link_libraries(postling PRIVATE postling-common Qt6::Quick Qt6::QuickControls2 Qt6::DBus KF6::I18n KF6::CoreAddons KF6::ConfigCore KF6::DBusAddons KF6::People KF6::PeopleBackend)
install(TARGETS postling ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})

# Messages as designed by their sender (HTML), with Qt WebEngine. A module of
# its own, loaded when such a message is opened: the application starts
# without the web engine.
ecm_add_qml_module(postling-html URI io.github.masterxq.postling.html VERSION 1.0 GENERATE_PLUGIN_SOURCE
    OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin/io/github/masterxq/postling/html)
target_sources(postling-html PRIVATE html/mailview.cpp html/mailview.h)
ecm_target_qml_sources(postling-html SOURCES html/HtmlBody.qml)
target_include_directories(postling-html PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/html)
target_link_libraries(postling-html PRIVATE postling-common Qt6::Quick Qt6::WebEngineQuick)
ecm_finalize_qml_module(postling-html DESTINATION ${KDE_INSTALL_QMLDIR})

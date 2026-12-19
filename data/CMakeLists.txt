# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: BSD-3-Clause

set(LIBEXEC ${CMAKE_INSTALL_PREFIX}/${KDE_INSTALL_LIBEXECDIR})
set(BINDIR ${CMAKE_INSTALL_PREFIX}/${KDE_INSTALL_BINDIR})
foreach(file io.github.masterxq.Postling1.service io.github.masterxq.postling.service postlingd.service io.github.masterxq.postlingd.desktop)
    configure_file(${file}.in ${file} @ONLY)
endforeach()
if(LINAUTO)
    # The launcher entry announces the inboxes to the car: its only group
    # gets the keys of linauto, and the bus name for the car starts the service.
    file(READ io.github.masterxq.postling.desktop POSTLING_DESKTOP)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/io.github.masterxq.postling.desktop
        "${POSTLING_DESKTOP}X-Linauto-Car=template\nX-Linauto-BusName=io.github.masterxq.Postling.Car\nX-Linauto-Api=1\nX-Linauto-Categories=messaging;\n")
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/io.github.masterxq.postling.desktop DESTINATION ${KDE_INSTALL_APPDIR})
    configure_file(io.github.masterxq.Postling.Car.service.in io.github.masterxq.Postling.Car.service @ONLY)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/io.github.masterxq.Postling.Car.service DESTINATION ${KDE_INSTALL_DBUSSERVICEDIR})
else()
    install(FILES io.github.masterxq.postling.desktop DESTINATION ${KDE_INSTALL_APPDIR})
endif()
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/io.github.masterxq.postlingd.desktop DESTINATION ${KDE_INSTALL_APPDIR})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/io.github.masterxq.Postling1.service ${CMAKE_CURRENT_BINARY_DIR}/io.github.masterxq.postling.service
    DESTINATION ${KDE_INSTALL_DBUSSERVICEDIR})
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/postlingd.service DESTINATION ${KDE_INSTALL_SYSTEMDUSERUNITDIR})
install(FILES postling.notifyrc DESTINATION ${KDE_INSTALL_KNOTIFYRCDIR})
install(FILES io.github.masterxq.postling.metainfo.xml DESTINATION ${KDE_INSTALL_METAINFODIR})
install(FILES icons/io.github.masterxq.postling.svg DESTINATION ${KDE_INSTALL_ICONDIR}/hicolor/scalable/apps)

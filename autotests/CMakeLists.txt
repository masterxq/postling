# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: BSD-3-Clause

find_package(Qt6 REQUIRED COMPONENTS Test)

ecm_add_tests(
    storetest.cpp
    mimetest.cpp
    LINK_LIBRARIES postlingd-core Qt6::Test
)

# Against a Dovecot started by mailserver.py; skipped unless root and dovecot
# are there.
ecm_add_test(imapruntest.cpp mailserver.h
    TEST_NAME imapruntest
    LINK_LIBRARIES postlingd-core Qt6::Test Qt6::Network
)
target_compile_definitions(imapruntest PRIVATE MAILSERVER_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/mailserver.py"
                                               SMTPSINK_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/smtpsink.py")
set_tests_properties(imapruntest PROPERTIES TIMEOUT 600 SKIP_REGULAR_EXPRESSION "SKIP   : ImapRunTest::initTestCase")

# The runs of lull against stand-ins on a session bus of their own.
find_program(DBUS_RUN_SESSION dbus-run-session)
if(TUXLING AND DBUS_RUN_SESSION)
    add_executable(windowtest windowtest.cpp)
    target_link_libraries(windowtest PRIVATE postlingd-core Qt6::Test Qt6::Network)
    target_compile_definitions(windowtest PRIVATE FAKEACCOUNTS="$<TARGET_FILE:postling-fakeaccounts>")
    add_dependencies(windowtest postling-fakeaccounts)
    add_test(NAME windowtest COMMAND ${DBUS_RUN_SESSION} -- $<TARGET_FILE:windowtest>)
    set_tests_properties(windowtest PROPERTIES TIMEOUT 300 ENVIRONMENT "POSTLING_TEST_BUS=1")
endif()

if(LINAUTO)
    ecm_add_test(carapptest.cpp ../src/daemon/carapp.cpp
        TEST_NAME carapptest
        LINK_LIBRARIES postlingd-core Linauto::Car Qt6::Test
    )
endif()

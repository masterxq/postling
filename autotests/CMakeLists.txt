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

if(LINAUTO)
    ecm_add_test(carapptest.cpp ../src/daemon/carapp.cpp
        TEST_NAME carapptest
        LINK_LIBRARIES postlingd-core Linauto::Car Qt6::Test
    )
endif()

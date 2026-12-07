find_package(GTest REQUIRED)

add_executable(fastshell_tests
    test_core.cpp
    test_telnet.cpp
    test_screen.cpp
    test_serial.cpp
    test_ssh_login.cpp
    test_security.cpp
    test_fileserver.cpp
    bench_parser.cpp)
target_link_libraries(fastshell_tests PRIVATE fsterminal fsbackends ssh GTest::gtest GTest::gtest_main)
target_include_directories(fastshell_tests PRIVATE ${PROJECT_SOURCE_DIR}/src)

include(GoogleTest)
gtest_discover_tests(fastshell_tests DISCOVERY_MODE PRE_TEST)

# Session store (app code without the GUI)
add_executable(fastshell_session_tests
    test_sessions.cpp
    test_update.cpp
    test_app_security.cpp
    test_editor.cpp
    test_mcp.cpp
    test_vault.cpp
    test_search.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SessionSearch.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SessionSearch.h
    ${PROJECT_SOURCE_DIR}/src/app/Vault.cpp
    ${PROJECT_SOURCE_DIR}/src/app/Vault.h
    ${PROJECT_SOURCE_DIR}/src/app/McpProtocol.cpp
    ${PROJECT_SOURCE_DIR}/src/app/McpStdioBridge.cpp
    ${PROJECT_SOURCE_DIR}/src/app/CloudTunnel.cpp
    ${PROJECT_SOURCE_DIR}/src/app/CloudTunnel.h
    test_recovery.cpp
    ${PROJECT_SOURCE_DIR}/src/app/BootRecovery.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SerialTools.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SerialTools.h
    ${PROJECT_SOURCE_DIR}/src/app/BootRecovery.h
    ${PROJECT_SOURCE_DIR}/src/app/EditorText.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SessionStore.cpp
    ${PROJECT_SOURCE_DIR}/src/app/SessionStore.h
    ${PROJECT_SOURCE_DIR}/src/app/UpdateCheck.cpp
    ${PROJECT_SOURCE_DIR}/src/app/UpdateCheck.h)
target_include_directories(fastshell_session_tests PRIVATE ${PROJECT_SOURCE_DIR}/src)
target_link_libraries(fastshell_session_tests PRIVATE fscore Qt6::Gui Qt6::Network GTest::gtest GTest::gtest_main)
if(WIN32)
    target_link_libraries(fastshell_session_tests PRIVATE crypt32)
endif()
gtest_discover_tests(fastshell_session_tests DISCOVERY_MODE PRE_TEST)

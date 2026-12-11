cmake_minimum_required(VERSION 3.5)
project(DiskSonde VERSION 0.1.4 LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "DiskSonde uses Linux storage interfaces")
endif()

include(GNUInstallDirs)
include(CTest)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(DISKSONDE_STATIC_CLI "Link disksonde as a standalone static executable" ON)
set(DISKSONDE_HTTP_PREFIX "" CACHE PATH "Prefix containing static libcurl and OpenSSL")

add_library(disksonde_backends STATIC src/os.c src/ata.c src/nvme.c src/emmc.c)
set_target_properties(disksonde_backends PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)
target_include_directories(disksonde_backends PRIVATE include src)
target_compile_definitions(disksonde_backends PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
target_compile_options(disksonde_backends PRIVATE -Wall -Wextra -Wpedantic)
# Pre-glibc 2.17 ARM toolchains keep clock_gettime in librt.
target_link_libraries(disksonde_backends PUBLIC rt)

add_library(disksonde SHARED src/disksonde.c)
set_target_properties(disksonde PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 1
    C_VISIBILITY_PRESET hidden)
target_include_directories(disksonde PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_definitions(disksonde PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
target_compile_options(disksonde PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(disksonde PRIVATE disksonde_backends)
set_property(TARGET disksonde APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--no-undefined")

add_executable(disksonde_cli src/cli.c src/help.c src/mcp.c src/mcp_json.c)
set_target_properties(disksonde_cli PROPERTIES OUTPUT_NAME disksonde)
target_compile_options(disksonde_cli PRIVATE -Wall -Wextra -Wpedantic)
target_compile_definitions(disksonde_cli PRIVATE DISKSONDE_VERSION="${PROJECT_VERSION}")
target_link_libraries(disksonde_cli PRIVATE rt)
if(DISKSONDE_STATIC_CLI)
    target_sources(disksonde_cli PRIVATE src/disksonde.c)
    target_include_directories(disksonde_cli PRIVATE include)
    target_compile_definitions(disksonde_cli PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
    target_link_libraries(disksonde_cli PRIVATE disksonde_backends)
    set_property(TARGET disksonde_cli APPEND_STRING PROPERTY LINK_FLAGS " -static")
else()
    set_target_properties(disksonde_cli PROPERTIES
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "$ORIGIN;$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    target_link_libraries(disksonde_cli PRIVATE disksonde)
endif()

if(DISKSONDE_HTTP_PREFIX)
    if(NOT DISKSONDE_STATIC_CLI)
        message(FATAL_ERROR "Static HTTP transport requires a static DiskSonde CLI")
    endif()
    set(http_libdir "${DISKSONDE_HTTP_PREFIX}/lib")
    foreach(library curl ssl crypto)
        if(NOT EXISTS "${http_libdir}/lib${library}.a")
            message(FATAL_ERROR "Missing static archive ${http_libdir}/lib${library}.a")
        endif()
    endforeach()
    target_sources(disksonde_cli PRIVATE src/lane_http.c)
    target_include_directories(disksonde_cli PRIVATE "${DISKSONDE_HTTP_PREFIX}/include")
    target_compile_definitions(disksonde_cli PRIVATE DISKSONDE_LANE_HTTP)
    target_link_libraries(disksonde_cli PRIVATE "${http_libdir}/libcurl.a"
        "${http_libdir}/libssl.a" "${http_libdir}/libcrypto.a" pthread dl m)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^arm")
        target_link_libraries(disksonde_cli PRIVATE atomic)
    endif()
endif()

if(BUILD_TESTING)
    add_executable(disksonde_ata_test tests/test_ata.c)
    target_include_directories(disksonde_ata_test PRIVATE include src)
    target_compile_options(disksonde_ata_test PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
    add_test(NAME ata_parser COMMAND disksonde_ata_test)

    add_executable(disksonde_os_test tests/test_os.c)
    target_include_directories(disksonde_os_test PRIVATE include src)
    target_compile_definitions(disksonde_os_test PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
    target_compile_options(disksonde_os_test PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(disksonde_os_test PRIVATE disksonde_backends)
    add_test(NAME linux_os COMMAND disksonde_os_test)

    add_executable(disksonde_emmc_test tests/test_emmc.c)
    target_include_directories(disksonde_emmc_test PRIVATE include src)
    target_compile_options(disksonde_emmc_test PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
    target_link_libraries(disksonde_emmc_test PRIVATE disksonde_backends)
    add_test(NAME emmc_ext_csd COMMAND disksonde_emmc_test)

    add_executable(disksonde_emmc_kernel_test tests/test_emmc_kernel.c)
    target_include_directories(disksonde_emmc_kernel_test PRIVATE include src)
    target_compile_definitions(disksonde_emmc_kernel_test PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
    target_compile_options(disksonde_emmc_kernel_test PRIVATE -Wall -Wextra -Wpedantic -UNDEBUG)
    target_link_libraries(disksonde_emmc_kernel_test PRIVATE disksonde_backends)
    add_test(NAME emmc_kernel COMMAND disksonde_emmc_kernel_test)

    add_executable(disksonde_startup_test tests/test_startup.c)
    target_link_libraries(disksonde_startup_test PRIVATE disksonde)
    add_test(NAME startup_report
        COMMAND disksonde_startup_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/x02-kernel.log
                 ${CMAKE_CURRENT_SOURCE_DIR}/tests/normal-kernel.log)

    add_test(NAME cli_help_and_mcp
        COMMAND ${CMAKE_COMMAND} -DDS_CLI=$<TARGET_FILE:disksonde_cli>
            -DDS_TEST_DIR=${CMAKE_CURRENT_BINARY_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_cli_mcp.cmake)
    set_tests_properties(cli_help_and_mcp PROPERTIES TIMEOUT 20)
    add_test(NAME cli_run_bounded
        COMMAND ${CMAKE_COMMAND} -DDS_CLI=$<TARGET_FILE:disksonde_cli>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_run_bounded.cmake)
    set_tests_properties(cli_run_bounded PROPERTIES TIMEOUT 12)
endif()

install(TARGETS disksonde disksonde_cli
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES include/disksonde.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

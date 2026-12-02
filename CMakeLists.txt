cmake_minimum_required(VERSION 3.5)
project(DiskSonde VERSION 0.1.0 LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "DiskSonde uses Linux storage interfaces")
endif()

include(GNUInstallDirs)
include(CTest)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(disksonde_backends STATIC src/os.c src/ata.c src/nvme.c)
set_target_properties(disksonde_backends PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden)
target_include_directories(disksonde_backends PRIVATE include src)
target_compile_definitions(disksonde_backends PRIVATE _GNU_SOURCE _FILE_OFFSET_BITS=64)
target_compile_options(disksonde_backends PRIVATE -Wall -Wextra -Wpedantic)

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

add_executable(disksonde_cli src/cli.c)
set_target_properties(disksonde_cli PROPERTIES
    OUTPUT_NAME disksonde
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "$ORIGIN;$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
target_compile_options(disksonde_cli PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(disksonde_cli PRIVATE disksonde)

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
    add_executable(disksonde_startup_test tests/test_startup.c)
    target_link_libraries(disksonde_startup_test PRIVATE disksonde)
    add_test(NAME startup_report
        COMMAND disksonde_startup_test ${CMAKE_CURRENT_SOURCE_DIR}/tests/x02-kernel.log
                 ${CMAKE_CURRENT_SOURCE_DIR}/tests/normal-kernel.log)
endif()

install(TARGETS disksonde disksonde_cli
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES include/disksonde.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

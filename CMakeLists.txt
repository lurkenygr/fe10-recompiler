cmake_minimum_required(VERSION 3.20)
project(wii_static_recompiler VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(WII_RECOMP_BUILD_TESTS "Build unit and integration tests" ON)

find_package(Threads REQUIRED)

# Core recompiler library (C++20, decoupled from GUI)
add_library(recomp_core STATIC
    src/core/dump_scanner.cpp
    src/core/ppc_decoder.cpp
    src/core/cfg_builder.cpp
    src/core/lifter.cpp
    src/core/pipeline.cpp
)

target_include_directories(recomp_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_options(recomp_core
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wno-unused-parameter
)

target_link_libraries(recomp_core
    PUBLIC
        Threads::Threads
)

# Headless CLI executable
add_executable(wii_recomp
    src/cli/main.cpp
)

target_link_libraries(wii_recomp
    PRIVATE
        recomp_core
)

target_compile_definitions(wii_recomp
    PRIVATE
        WII_RECOMP_RUNTIME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/runtime"
)

target_compile_options(wii_recomp
    PRIVATE
        -Wall
        -Wextra
        -Wpedantic
)

if(WII_RECOMP_BUILD_TESTS)
    enable_testing()
    add_executable(test_recompiler
        tests/test_recompiler.cpp
    )
    target_link_libraries(test_recompiler
        PRIVATE
            recomp_core
    )
    target_compile_definitions(test_recompiler
        PRIVATE
            WII_RECOMP_RUNTIME_DIR="${CMAKE_CURRENT_SOURCE_DIR}/runtime"
    )
    target_compile_options(test_recompiler
        PRIVATE
            -Wall
            -Wextra
            -Wpedantic
    )
    add_test(NAME recompiler_suite COMMAND test_recompiler)
endif()

include(GNUInstallDirs)
install(TARGETS wii_recomp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY runtime/ DESTINATION ${CMAKE_INSTALL_DATADIR}/wii_recomp/runtime)
install(FILES gui/wii_recomp_gui.py DESTINATION ${CMAKE_INSTALL_DATADIR}/wii_recomp/gui
        PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

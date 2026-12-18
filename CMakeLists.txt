cmake_minimum_required(VERSION 3.21)
project(cmr VERSION 0.1.0 DESCRIPTION "C++20 Earth science data discovery using NASA CMR-GraphQL" LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(CMR_BUILD_CLI "Build the cmr command-line tool" ${PROJECT_IS_TOP_LEVEL})
option(CMR_BUILD_EXAMPLES "Build the C++ examples" ${PROJECT_IS_TOP_LEVEL})
option(CMR_BUILD_TESTS "Build the offline test suite" ${PROJECT_IS_TOP_LEVEL})
option(CMR_LIVE_TESTS "Include opt-in network tests against public NASA endpoints" OFF)

find_package(CURL 7.76 REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(Threads REQUIRED)
if(NOT TARGET SQLite3::SQLite3) # CMake before 4.3
    add_library(SQLite3::SQLite3 ALIAS SQLite::SQLite3)
endif()

# Bundled headers stay private. The public interface uses only the standard library.
add_library(cmr STATIC src/client.cpp src/cache.cpp src/search.cpp src/http.cpp)
add_library(cmr::cmr ALIAS cmr)
target_compile_features(cmr PUBLIC cxx_std_20)
set_target_properties(cmr PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
target_include_directories(cmr PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_include_directories(cmr SYSTEM PRIVATE third_party/nlohmann/include)
target_link_libraries(cmr PRIVATE CURL::libcurl SQLite3::SQLite3 Threads::Threads)

if(CMR_BUILD_CLI)
    add_executable(cmr_cli cli/main.cpp)
    set_target_properties(cmr_cli PROPERTIES OUTPUT_NAME cmr)
    target_compile_definitions(cmr_cli PRIVATE CMR_VERSION="${PROJECT_VERSION}")
    target_include_directories(cmr_cli SYSTEM PRIVATE third_party/CLI11/include third_party/nlohmann/include)
    target_link_libraries(cmr_cli PRIVATE cmr::cmr)
    install(TARGETS cmr_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES third_party/CLI11/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/cmr/licenses RENAME CLI11.txt)
endif()

if(CMR_BUILD_EXAMPLES)
    foreach(example IN ITEMS munich discover)
        add_executable(cmr_${example} examples/${example}.cpp)
        target_link_libraries(cmr_${example} PRIVATE cmr::cmr)
    endforeach()
endif()

if(CMR_BUILD_TESTS)
    enable_testing()
    foreach(suite IN ITEMS client http)
        add_executable(test_${suite} tests/${suite}.cpp)
        target_include_directories(test_${suite} SYSTEM PRIVATE third_party/nlohmann/include)
        target_link_libraries(test_${suite} PRIVATE cmr::cmr)
        add_test(NAME ${suite} COMMAND test_${suite})
    endforeach()
    if(CMR_BUILD_CLI)
        find_package(Python3 COMPONENTS Interpreter)
        if(Python3_Interpreter_FOUND)
            add_test(NAME cli COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.py $<TARGET_FILE:cmr_cli>)
        endif()
    endif()
    if(CMR_LIVE_TESTS)
        add_executable(test_live tests/live.cpp)
        target_link_libraries(test_live PRIVATE cmr::cmr)
        add_test(NAME live COMMAND test_live)
        set_tests_properties(live PROPERTIES LABELS network TIMEOUT 120)
    endif()
endif()

set(cmr_config_dir "${CMAKE_INSTALL_LIBDIR}/cmake/cmr")
install(TARGETS cmr EXPORT cmrTargets ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES third_party/nlohmann/LICENSE.MIT DESTINATION ${CMAKE_INSTALL_DATADIR}/cmr/licenses RENAME nlohmann-json.txt)
install(EXPORT cmrTargets NAMESPACE cmr:: DESTINATION "${cmr_config_dir}")
configure_package_config_file(cmake/cmrConfig.cmake.in ${CMAKE_CURRENT_BINARY_DIR}/cmrConfig.cmake
    INSTALL_DESTINATION "${cmr_config_dir}")
write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/cmrConfigVersion.cmake
    COMPATIBILITY SameMinorVersion)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/cmrConfig.cmake
              ${CMAKE_CURRENT_BINARY_DIR}/cmrConfigVersion.cmake DESTINATION "${cmr_config_dir}")

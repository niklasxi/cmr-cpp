cmake_minimum_required(VERSION 3.21)
project(cmr_examples LANGUAGES CXX)

find_package(cmr 0.1 CONFIG REQUIRED)
foreach(example IN ITEMS discover munich)
    add_executable(${example} ${example}.cpp)
    target_link_libraries(${example} PRIVATE cmr::cmr)
endforeach()

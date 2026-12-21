cmake_minimum_required(VERSION 3.22)
project(SpinTheWheel LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(SFML_STATIC_LIBRARIES TRUE)
find_package(SFML 3 REQUIRED COMPONENTS Graphics Main)

add_executable(SpinTheWheel WIN32 main.cpp)
target_link_libraries(SpinTheWheel PRIVATE SFML::Graphics SFML::Main)
target_link_options(SpinTheWheel PRIVATE -static)
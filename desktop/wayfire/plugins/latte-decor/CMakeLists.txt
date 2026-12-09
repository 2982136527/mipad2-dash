cmake_minimum_required(VERSION 3.20)
project(latte-decor LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYFIRE REQUIRED IMPORTED_TARGET wayfire)
pkg_check_modules(WLROOTS REQUIRED IMPORTED_TARGET wlroots-0.18)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
pkg_check_modules(PANGO REQUIRED IMPORTED_TARGET pango pangocairo)
pkg_check_modules(PIXMAN REQUIRED IMPORTED_TARGET pixman-1)

add_library(latte-decor MODULE
    decoration.cpp
    deco-subsurface.cpp
    deco-button.cpp
    deco-layout.cpp
    deco-theme.cpp)

target_link_libraries(latte-decor PRIVATE
    PkgConfig::WAYFIRE
    PkgConfig::WLROOTS
    PkgConfig::CAIRO
    PkgConfig::PANGO
    PkgConfig::PIXMAN)

set_target_properties(latte-decor PROPERTIES PREFIX "lib")

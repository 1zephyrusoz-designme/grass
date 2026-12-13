cmake_minimum_required(VERSION 3.21)

project(GrassCollisionNG VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# CommonLibSSE-NG is cloned into extern/ (the GitHub workflow does this for you).
set(BUILD_TESTS OFF CACHE BOOL "Disable CommonLib tests" FORCE)
add_subdirectory(extern/CommonLibSSE-NG CommonLibSSE EXCLUDE_FROM_ALL)

add_commonlibsse_plugin(${PROJECT_NAME}
    AUTHOR "GrassCollisionNG"
    USE_ADDRESS_LIBRARY
    SOURCES
        src/main.cpp
        src/Gs.cpp
        src/Gs.h
        src/Config.cpp
        src/Config.h
        src/MathUtil.h
)

target_include_directories(${PROJECT_NAME} PRIVATE src)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)

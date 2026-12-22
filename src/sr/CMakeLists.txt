cmake_minimum_required(VERSION 4.2)
project(SR VERSION 21.3.0 LANGUAGES CXX)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# SSE without contraction is the arithmetic of the clients that predict the movements. The engine's assembly calls in
# with a 4 byte aligned stack, and its structs are read through mirrors of our own.
set(CMAKE_CXX_FLAGS "-m32 -msse2 -mfpmath=sse -ffp-contract=off -mstackrealign -fno-strict-aliasing")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# CMake
set(CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(ClangTools)

# CPack
set(CPACK_PROJECT_NAME ${PROJECT_NAME})
set(CPACK_PROJECT_VERSION ${PROJECT_VERSION})
set(CPACK_GENERATOR 7Z)
include(CPack)

# Dependencies
find_package(CoD4DM1 CONFIG REQUIRED)
find_package(GLM REQUIRED)
find_package(Libsamplerate REQUIRED)
find_package(Minimp3 REQUIRED)
find_package(Opus REQUIRED)
find_package(speex CONFIG REQUIRED)

# Build
add_subdirectory(src)

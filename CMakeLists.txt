# cmake_minimum_required(VERSION 3.20)

# project(Dance_App)

# set(CMAKE_CXX_STANDARD 20)
# set(CMAKE_CXX_STANDARD_REQUIRED ON)

# add_executable(Dance_App
#     src/main.cpp
# )

cmake_minimum_required(VERSION 3.20)

project(Dance_App)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

FetchContent_Declare(
    SFML
    GIT_REPOSITORY https://github.com/SFML/SFML.git
    GIT_TAG 3.0.2
)

FetchContent_MakeAvailable(SFML)

add_executable(Dance_App
    src/main.cpp
)

target_link_libraries(Dance_App PRIVATE
    SFML::Graphics
)

# Bake the GCC runtime into the exe so it never picks up the old
# C:\mingw64\bin\libstdc++-6.dll from PATH at runtime.
if(MINGW)
    target_link_options(Dance_App PRIVATE -static)
endif()
cmake_minimum_required(VERSION 3.16)
project(copy-commando VERSION 2.1.0 LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJC)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BUILD_GUI "Build TeraCopy-style desktop GUI (Dear ImGui + GLFW + NFD)" ON)

find_package(Threads REQUIRED)

# Core library
add_library(copy_commando_core STATIC
    src/copy_engine.cpp
    src/crc32.cpp
    src/sha256.cpp
    src/shell_integration.cpp
)
target_include_directories(copy_commando_core PUBLIC src)
target_link_libraries(copy_commando_core PUBLIC Threads::Threads)

if(WIN32)
    target_link_libraries(copy_commando_core PUBLIC advapi32 shell32)
endif()

if(MSVC)
    target_compile_options(copy_commando_core PRIVATE /W4 /O2)
    target_compile_definitions(copy_commando_core PUBLIC _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(copy_commando_core PRIVATE -Wall -Wextra -O3)
endif()

# CLI executable
add_executable(copy-commando
    src/main.cpp
)
target_link_libraries(copy-commando PRIVATE copy_commando_core)

# Desktop GUI executable
if(BUILD_GUI)
    include(FetchContent)

    find_package(OpenGL REQUIRED)

    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        glfw
        GIT_REPOSITORY https://github.com/glfw/glfw.git
        GIT_TAG 3.4
        GIT_SHALLOW TRUE
    )

    FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG v1.91.5
        GIT_SHALLOW TRUE
    )

    set(NFD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        nfd
        GIT_REPOSITORY https://github.com/btzy/nativefiledialog-extended.git
        GIT_TAG v1.2.1
        GIT_SHALLOW TRUE
    )

    FetchContent_MakeAvailable(glfw imgui nfd)

    add_library(imgui_lib STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
    )
    target_include_directories(imgui_lib PUBLIC
        ${imgui_SOURCE_DIR}
        ${imgui_SOURCE_DIR}/backends
    )
    target_link_libraries(imgui_lib PUBLIC glfw OpenGL::GL)
    if(APPLE)
        target_compile_definitions(imgui_lib PRIVATE GL_SILENCE_DEPRECATION)
    endif()

    if(WIN32)
        add_executable(copy-commando-gui WIN32 src/gui_main.cpp)
        set_target_properties(copy-commando-gui PROPERTIES LINK_FLAGS "/ENTRY:mainCRTStartup")
    else()
        add_executable(copy-commando-gui src/gui_main.cpp)
    endif()

    target_link_libraries(copy-commando-gui PRIVATE
        copy_commando_core
        imgui_lib
        glfw
        nfd
        OpenGL::GL
    )

    if(APPLE)
        target_compile_definitions(copy-commando-gui PRIVATE GL_SILENCE_DEPRECATION)
    endif()
endif()

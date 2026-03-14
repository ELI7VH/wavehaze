cmake_minimum_required(VERSION 3.22)
project(wavehaze LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ── SDL2 ──────────────────────────────────────────────────
# Try system SDL2 first, fall back to FetchContent
find_package(SDL2 QUIET)
if(NOT SDL2_FOUND)
    include(FetchContent)
    FetchContent_Declare(SDL2
        GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
        GIT_TAG        release-2.30.0
        GIT_SHALLOW    TRUE
    )
    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON  CACHE BOOL "" FORCE)
    set(SDL_TEST   OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(SDL2)
endif()

# ── wavehaze (main visualizer) ────────────────────────────
add_executable(wavehaze src/wavehaze.c)

target_include_directories(wavehaze PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(wavehaze PRIVATE _USE_MATH_DEFINES)
if(MSVC)
    target_compile_options(wavehaze PRIVATE /wd5105)
endif()

target_link_libraries(wavehaze PRIVATE
    SDL2::SDL2-static
    SDL2::SDL2main
    opengl32
    winhttp
    mfplat mf mfreadwrite mfuuid ole32
)

# Copy default shader next to exe
add_custom_command(TARGET wavehaze POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/default.glsl
        $<TARGET_FILE_DIR:wavehaze>/default.glsl
)

# ── whip-wasapi connector ─────────────────────────────────
add_executable(whip-wasapi connectors/whip-wasapi/whip-wasapi.c)
target_include_directories(whip-wasapi PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(whip-wasapi PRIVATE ole32)
if(MSVC)
    target_compile_options(whip-wasapi PRIVATE /wd5105)
endif()

# ── whip-waveloop connector ───────────────────────────────
add_executable(whip-waveloop connectors/whip-waveloop/whip-waveloop.c)
target_include_directories(whip-waveloop PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(whip-waveloop PRIVATE /wd5105)
endif()

# ── whip-asio connector (optional — requires ASIO SDK) ────
# Uncomment and set ASIO_SDK_DIR to build:
# set(ASIO_SDK_DIR "" CACHE PATH "Path to Steinberg ASIO SDK")
# if(ASIO_SDK_DIR)
#     add_executable(whip-asio connectors/whip-asio/whip-asio.c)
#     target_include_directories(whip-asio PRIVATE
#         ${CMAKE_CURRENT_SOURCE_DIR}/src
#         ${ASIO_SDK_DIR}/common
#     )
#     target_link_libraries(whip-asio PRIVATE ole32)
# endif()

cmake_minimum_required(VERSION 3.22.1)
project(3dsrecomp_android C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

get_filename_component(ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../.." ABSOLUTE)
set(GAME "mm3d" CACHE STRING "Game name")
option(RECOMP_VULKAN "Enable Vulkan backend (requires Turnip/libadrenotools + shaderc on Adreno 6xx)" OFF)
set(RECOMP_GAMECODE_PREBUILT "${ROOT_DIR}/build-android-arm64/lib${GAME}_gamecode_arm64.a"
    CACHE FILEPATH "Prebuilt ARM64 static gamecode archive (.a)")

# ---------------------------------------------------------------------------
# Runtime sources (Android minimal set: cloud_none + aac_none, no fontconfig)
# ---------------------------------------------------------------------------
file(GLOB RT_SRC CONFIGURE_DEPENDS
    "${ROOT_DIR}/runtime/*.cpp"
    "${ROOT_DIR}/runtime/services/*.cpp"
    "${ROOT_DIR}/runtime/gpu/*.cpp"
    "${ROOT_DIR}/runtime/audio/*.cpp"
)

set(RT_EXCLUDE
    "${ROOT_DIR}/runtime/audio/aac_audiotoolbox.cpp"
    "${ROOT_DIR}/runtime/audio/aac_ffmpeg.cpp"
    "${ROOT_DIR}/runtime/cloud_curl.cpp"
)
file(GLOB RT_VULKAN CONFIGURE_DEPENDS
    "${ROOT_DIR}/runtime/gpu/vulkan*.cpp"
    "${ROOT_DIR}/runtime/gpu/vk_*.cpp"
)
list(REMOVE_ITEM RT_SRC ${RT_EXCLUDE})
if(NOT RECOMP_VULKAN AND RT_VULKAN)
    list(REMOVE_ITEM RT_SRC ${RT_VULKAN})
endif()

# ---------------------------------------------------------------------------
# Prebuilt gamecode (compiled on Moto G100 via Termux)
# ---------------------------------------------------------------------------
if(EXISTS "${RECOMP_GAMECODE_PREBUILT}")
    add_library(gamecode STATIC IMPORTED)
    set_target_properties(gamecode PROPERTIES IMPORTED_LOCATION "${RECOMP_GAMECODE_PREBUILT}")
else()
    file(GLOB GEN_SRC CONFIGURE_DEPENDS "${ROOT_DIR}/generated/${GAME}/*.c")
    add_library(gamecode STATIC ${GEN_SRC})
    target_include_directories(gamecode PRIVATE "${ROOT_DIR}/runtime" "${ROOT_DIR}/generated/${GAME}")
    target_compile_options(gamecode PRIVATE -O2 -w -ffp-contract=off -fno-strict-aliasing -std=gnu11)
endif()

# ---------------------------------------------------------------------------
# External dependencies expected under external/ (or prebuilt CMake prefixes):
#   - SDL3 (required): external/SDL
#   - FreeType + HarfBuzz (optional, for text_freetype.cpp overlays)
#   - volk + libadrenotools + shaderc (when RECOMP_VULKAN=ON for Turnip)
# ---------------------------------------------------------------------------
if(EXISTS "${ROOT_DIR}/external/SDL/CMakeLists.txt")
    add_subdirectory("${ROOT_DIR}/external/SDL" "${CMAKE_BINARY_DIR}/sdl3")
else()
    find_package(SDL3 REQUIRED CONFIG)
endif()

if(EXISTS "${ROOT_DIR}/external/freetype/CMakeLists.txt")
    set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
    add_subdirectory("${ROOT_DIR}/external/freetype" "${CMAKE_BINARY_DIR}/freetype")
endif()

if(EXISTS "${ROOT_DIR}/external/harfbuzz/CMakeLists.txt")
    set(HB_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    if(TARGET freetype)
        set(HB_HAVE_FREETYPE ON CACHE BOOL "" FORCE)
    endif()
    add_subdirectory("${ROOT_DIR}/external/harfbuzz" "${CMAKE_BINARY_DIR}/harfbuzz")
endif()

if(RECOMP_VULKAN)
    if(EXISTS "${ROOT_DIR}/external/volk/CMakeLists.txt")
        add_subdirectory("${ROOT_DIR}/external/volk" "${CMAKE_BINARY_DIR}/volk")
    endif()
    if(EXISTS "${ROOT_DIR}/external/libadrenotools/CMakeLists.txt")
        add_subdirectory("${ROOT_DIR}/external/libadrenotools" "${CMAKE_BINARY_DIR}/libadrenotools")
    endif()
endif()

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/turnip_loader.cpp")
    list(APPEND RT_SRC "${CMAKE_CURRENT_SOURCE_DIR}/turnip_loader.cpp")
endif()

add_library(main SHARED ${RT_SRC})
target_include_directories(main PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${ROOT_DIR}/runtime"
    "${ROOT_DIR}/third_party"
    "${ROOT_DIR}/third_party/mm3d_dekui"
)
target_compile_definitions(main PRIVATE
    RECOMP_GAME="${GAME}"
    RECOMP_SOURCE_DIR=""
)
target_compile_options(main PRIVATE
    -O2 -g -Wall -Wno-unused-function -Wno-unused-variable
)
target_link_options(main PRIVATE -Wl,--export-dynamic)

target_link_libraries(main PRIVATE
    gamecode
    SDL3::SDL3
    android
    log
    dl
    m
)

if(TARGET freetype)
    target_link_libraries(main PRIVATE freetype)
endif()
if(TARGET harfbuzz)
    target_link_libraries(main PRIVATE harfbuzz)
endif()
if(RECOMP_VULKAN)
    # Turnip (Adreno 650): link adrenotools + volk + shaderc instead of system libvulkan.so
    target_compile_definitions(main PRIVATE RECOMP_USE_VOLK)
    if(TARGET volk)
        target_link_libraries(main PRIVATE volk)
    endif()
    if(TARGET adrenotools)
        target_compile_definitions(main PRIVATE HAVE_ADRENOTOOLS)
        target_link_libraries(main PRIVATE adrenotools)
    endif()
    set(SHADERC_NDK_DIR "${CMAKE_ANDROID_NDK}/sources/third_party/shaderc")
    set(SHADERC_BUILT_A "${ROOT_DIR}/external/shaderc-android/obj/local/${CMAKE_ANDROID_ARCH_ABI}/libshaderc_combined.a")
    set(SHADERC_BUILT_ALT "${ROOT_DIR}/external/shaderc-android/libs/${CMAKE_ANDROID_ARCH_ABI}/libshaderc.a")
    if(EXISTS "${SHADERC_NDK_DIR}/libshaderc/include")
        target_include_directories(main PRIVATE "${SHADERC_NDK_DIR}/libshaderc/include")
    endif()
    if(EXISTS "${SHADERC_BUILT_A}")
        add_library(shaderc_combined STATIC IMPORTED)
        set_target_properties(shaderc_combined PROPERTIES IMPORTED_LOCATION "${SHADERC_BUILT_A}")
        target_link_libraries(main PRIVATE shaderc_combined)
    elseif(EXISTS "${SHADERC_BUILT_ALT}")
        add_library(shaderc_combined STATIC IMPORTED)
        set_target_properties(shaderc_combined PROPERTIES IMPORTED_LOCATION "${SHADERC_BUILT_ALT}")
        target_link_libraries(main PRIVATE shaderc_combined)
    else()
        find_library(SHADERC_LIB shaderc_combined)
        if(SHADERC_LIB)
            target_link_libraries(main PRIVATE "${SHADERC_LIB}")
        else()
            message(WARNING
                "RECOMP_VULKAN=ON, but libshaderc_combined.a was not found in "
                "external/shaderc-android or via find_library.")
        endif()
    endif()
endif()

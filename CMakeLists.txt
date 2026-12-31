cmake_minimum_required(VERSION 3.22)
project(rustyloader LANGUAGES CXX)

if(NOT ANDROID)
    message(FATAL_ERROR
            "rustyloader is an Android runtime target. "
            "Use it only from an Android toolchain build.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# A parent project may build this runtime under a different name. `RUSTYLOADER_LIBRARY_NAME` is the
# current spelling; `RUSTYLOADER_LIBRARY_NAME` is accepted for a client that has not been updated yet,
# so an old build still links the same library. The default is the standalone target.
if(NOT DEFINED RUSTYLOADER_LIBRARY_NAME)
    if(DEFINED RUSTYLOADER_LIBRARY_NAME)
        set(RUSTYLOADER_LIBRARY_NAME ${RUSTYLOADER_LIBRARY_NAME})
    else()
        set(RUSTYLOADER_LIBRARY_NAME rustyloader)
    endif()
endif()
set(RUSTYLOADER_IMGUI_TARGET ${RUSTYLOADER_LIBRARY_NAME}_imgui)

# Gradle passes no build type, so without this the Release branch of the flags below never fires and
# only the unconditional -O2 applies (audit item 81). Default it here; an explicit -DCMAKE_BUILD_TYPE
# from CI or a local build still wins.
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    message(STATUS "rustyloader: CMAKE_BUILD_TYPE defaulted to Release")
endif()

# Make the build reproducible across machines: the compiler embeds the source path in debug info and
# in __FILE__, which otherwise differs per checkout (audit item 106).
add_compile_options(-ffile-prefix-map=${CMAKE_SOURCE_DIR}=.)

set(RUSTYLOADER_SOURCES
        src/pl/Mod.cpp
        src/pl/RustyLoader.cpp
        src/pl/internal/LoadedModRegistry.cpp
        src/pl/internal/ModManifest.cpp
        src/pl/internal/ModManager.cpp
        src/pl/internal/NativeModLifecycle.cpp
        src/pl/legacy/LegacyHook.cpp
        src/pl/legacy/LegacyInput.cpp
        src/pl/legacy/LegacyPatch.cpp
        src/pl/legacy/LegacySignature.cpp
        src/pl/memory/ElfBuildId.cpp
        src/pl/memory/Hook.cpp
        src/pl/memory/HookTarget.cpp
        src/pl/memory/ModulePathMatch.cpp
        src/pl/memory/Patch.cpp
        src/pl/memory/Signature.cpp
        src/pl/memory/SignatureScanCache.cpp
        src/pl/memory/Vtable.cpp
        src/pl/cosmetics/geometry/BedrockModelParser.cpp
        src/pl/cosmetics/NativeModelMatrix.cpp
        src/pl/cosmetics/NativeCosmeticData.cpp
        src/pl/cosmetics/NativeCosmeticContext.cpp
        src/pl/cosmetics/NativeRenderHook.cpp
        src/pl/cosmetics/BoneProbe.cpp
        src/pl/cosmetics/animation/AnimationSolver.cpp
        src/pl/cosmetics/animation/AnimationJni.cpp
        src/pl/cosmetics/network/CosmeticSocketProtocol.cpp
        src/pl/cosmetics/network/CosmeticSocketClient.cpp
        src/pl/cosmetics/network/CosmeticSyncJni.cpp
        src/pl/render/CameraSource.cpp
        src/pl/render/GlesProbe.cpp
        src/pl/render/PresentFrameEffect.cpp
        src/pl/render/RenderApi.cpp
        src/pl/menu/MenuTheme.cpp
        src/pl/menu/MenuWidgets.cpp
        src/pl/menu/MenuRender.cpp
        src/pl/menu/MenuCharacterPreview.cpp
        src/pl/menu/MenuMerge.cpp
        src/pl/menu/MenuFilter.cpp
        src/pl/menu/MenuHost.cpp
        src/pl/menu/MenuJni.cpp
        src/pl/replay/Crpl2Archive.cpp
        src/pl/replay/Crpl2WorldRecords.cpp
        src/pl/replay/WorldApplier.cpp
        src/pl/replay/WorldOffsets.cpp
        src/pl/replay/WorldSeam.cpp
        src/pl/replay/WorldSeamDevice.cpp
        src/pl/replay/SeamWorldSink.cpp
        src/pl/replay/ReplayUiModel.cpp
        src/pl/replay/ReplayPlaybackController.cpp
        src/pl/replay/ReplayPlaybackDevice.cpp
        src/pl/replay/Crpl2Playback.cpp
        src/pl/replay/Crpl2Player.cpp
        src/pl/replay/Crpl2Reader.cpp
        src/pl/replay/PacketHandlerRegistry.cpp
        src/pl/replay/PacketSeamDispatcher.cpp
        src/pl/replay/ReplayPlayback.cpp
        src/pl/replay/ReplayArchive.cpp
        src/pl/replay/CameraPath.cpp
        src/pl/replay/ReplayRecorder.cpp
        src/pl/replay/ReplayPacketTable.cpp
        src/pl/replay/PacketSeam.cpp
        src/pl/replay/PacketSeamDevice.cpp
        src/pl/replay/PacketCodec.cpp
        src/pl/replay/PacketCapture.cpp
        src/pl/replay/PacketCaptureHook.cpp
        src/pl/replay/ReplayController.cpp
        src/pl/replay/ReplayConfig.cpp
        src/pl/replay/ReplaySession.cpp
        src/pl/replay/ReplayRuntime.cpp
        src/pl/replay/ReplayCommand.cpp
        src/pl/replay/ReplayCommandHook.cpp
        src/pl/hooks/DobbyHookManager.cpp
        src/pl/runtime/FeatureAvailability.cpp
        src/pl/runtime/GameHookRules.cpp
        src/pl/runtime/GameHooks.cpp
        src/pl/runtime/HookSelfTest.cpp
        src/pl/runtime/GameCosmetics.cpp
        src/pl/runtime/GameCosmeticsJni.cpp
        src/pl/runtime/RegisterAwareHook.cpp
        src/pl/runtime/mce_image_hook.cpp
        src/pl/runtime/GameLocalPlayer.cpp
        src/pl/runtime/GamePlayerRender.cpp
        src/pl/runtime/SwapFrameBoundary.cpp
        src/pl/runtime/ModuleMap.cpp
        src/pl/runtime/GameResourcePackReload.cpp
        src/pl/runtime/OptifineConfig.cpp
        src/pl/runtime/OptifineMode.cpp
        src/pl/runtime/optifine/OptifineAllocator.cpp
        src/pl/runtime/optifine/OptifineDeviceRules.cpp
        src/pl/runtime/optifine/OptifineProcess.cpp
        src/pl/runtime/optifine/OptifineRenderPriority.cpp
        src/pl/runtime/optifine/OptifineCpuAffinity.cpp
        src/pl/runtime/optifine/OptifineRefreshRate.cpp
        src/pl/runtime/optifine/OptifineGovernor.cpp
        src/pl/runtime/optifine/OptifineHookSupport.cpp
        src/pl/runtime/optifine/OptifineRenderDistance.cpp
        src/pl/runtime/optifine/OptifineCallbackTrimming.cpp
        src/pl/runtime/optifine/OptifineOreUiStripping.cpp
        src/pl/runtime/optifine/OptifineEntityCulling.cpp
        src/pl/runtime/optifine/OptifineParticleCulling.cpp
        src/pl/runtime/OptifineJni.cpp
        src/pl/runtime/ExternalModBridgeJni.cpp
        src/pl/runtime/ProcessMemory.cpp
        src/pl/runtime/InputBridge.cpp
        src/pl/runtime/InputJni.cpp
        src/pl/runtime/JavaRuntime.cpp
        src/pl/runtime/ModMenuBridge.cpp
        src/pl/runtime/BerryApiBridge.cpp
        src/pl/runtime/BerryApiJni.cpp
        src/pl/runtime/InputInjection.cpp
        src/pl/engine/UniverseBridge.cpp
        src/pl/engine/UniverseHostTable.cpp
)

add_library(${RUSTYLOADER_LIBRARY_NAME} SHARED ${RUSTYLOADER_SOURCES})
set_target_properties(${RUSTYLOADER_LIBRARY_NAME} PROPERTIES OUTPUT_NAME ${RUSTYLOADER_LIBRARY_NAME})

target_include_directories(${RUSTYLOADER_LIBRARY_NAME}
        PUBLIC
        include
        PRIVATE
        src)
target_compile_definitions(${RUSTYLOADER_LIBRARY_NAME} PRIVATE RUSTYLOADER_EXPORT SWEETLOADER_EXPORT)
# Optimisation is set explicitly rather than left to the toolchain default, because the Gradle CMake
# arguments do not set a build type and a debug-flavoured default would ship an unoptimised library.
target_compile_options(${RUSTYLOADER_LIBRARY_NAME} PRIVATE
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:
            -fvisibility=hidden
            -fvisibility-inlines-hidden
            -ffunction-sections
            -fdata-sections>
        # -O2 always: the Gradle CMake arguments set no build type, so an unoptimised default would
        # otherwise ship. A Release configuration gets -O3 on top.
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-O2>
        $<$<AND:$<CONFIG:Release>,$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>>:-O3>
        # Explicit NDEBUG: without it the asserts in fmt / nlohmann / lunasvg stay live in a default
        # build, which is both slower and a crash surface (audit item 82).
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-DNDEBUG>
        # Warnings that catch the passthrough-detour class of defect (audit item 96). -Wall -Wextra
        # are advisory; the two -Werror= forms are hard errors because a missing return in a detour
        # or a format-string mismatch is a real bug, not a style nit.
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-Wall>
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-Wextra>
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-Werror=return-type>
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-Werror=format>)

# Hot files get -O3 even in a non-Release configure, and cold files get -Oz to cut page-ins at load
# (audit items 87, 88). The render/scanner/input paths run every frame or every event; the bridges and
# loaders run once at startup.
set_source_files_properties(
        src/pl/memory/Signature.cpp
        src/pl/runtime/GamePlayerRender.cpp
        src/pl/runtime/SwapFrameBoundary.cpp
        src/pl/runtime/InputBridge.cpp
        src/pl/runtime/GameLocalPlayer.cpp
        PROPERTIES COMPILE_OPTIONS "-O3")
set_source_files_properties(
        src/pl/runtime/ModMenuBridge.cpp
        src/pl/runtime/ExternalModBridgeJni.cpp
        PROPERTIES COMPILE_OPTIONS "-Oz")
target_link_options(${RUSTYLOADER_LIBRARY_NAME} PRIVATE
        # Dead code and unused data drop out once every function is in its own section.
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-Wl,--gc-sections>
        # Fold identical code and data. The four near-identical Optifine detours and the many fmt
        # instantiations fold together, shrinking the mapped image (audit item 84).
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-Wl,--icf=all>
        # Do not export the static archives' (fmt, lunasvg) symbols into the dynsym. This both shrinks
        # the dynamic symbol table (faster dlopen) and stops the rustyloader's copies clashing with the
        # game's or a mod's copies of the same libraries (audit item 85).
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-Wl,--exclude-libs,ALL>
        # Packed relocation format: smaller relocations and faster dlopen on the API range this
        # targets (audit item 86). Ignored by older linkers.
        $<$<AND:$<PLATFORM_ID:Android>,$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>>:-Wl,--pack-dyn-relocs=android>
        # 16 KB page alignment, required by newer Android releases and ignored by older ones.
        $<$<PLATFORM_ID:Android>:-Wl,-z,max-page-size=16384>)

include(FetchContent)

# Each dependency is guarded by its imported target. A parent project can build this runtime beside
# the shipped rustyloader, which declares the same dependencies; re-running MakeAvailable for an
# already-populated dependency from a sibling directory would try to create its targets twice.
set(FMT_DOC OFF CACHE BOOL "Disable fmt docs" FORCE)
set(FMT_TEST OFF CACHE BOOL "Disable fmt tests" FORCE)
set(FMT_INSTALL OFF CACHE BOOL "Disable fmt install rules" FORCE)
set(LUNASVG_BUILD_EXAMPLES OFF CACHE BOOL "Disable lunasvg examples" FORCE)
set(LUNASVG_DISABLE_LOAD_SYSTEM_FONTS ON CACHE BOOL "Disable lunasvg system font scan" FORCE)

if(NOT TARGET nlohmann_json::nlohmann_json)
    FetchContent_Declare(
            nlohmann_json
            GIT_REPOSITORY https://github.com/nlohmann/json.git
            # v3.11.3, pinned by commit so the build is reproducible (see NOTICE).
            GIT_TAG 9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03
    )
    set(_rustyloader_build_shared_libs ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(nlohmann_json)
    set(BUILD_SHARED_LIBS ${_rustyloader_build_shared_libs})
endif()

if(NOT TARGET Boost::pfr)
    FetchContent_Declare(
            boost_pfr
            GIT_REPOSITORY https://github.com/boostorg/pfr.git
            # boost-1.88.0, pinned by commit (see NOTICE).
            GIT_TAG 3fe5ce61eee743c6da097c28bc0b84bdf29f6cc4
    )
    set(_rustyloader_build_shared_libs ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(boost_pfr)
    set(BUILD_SHARED_LIBS ${_rustyloader_build_shared_libs})
endif()

if(NOT TARGET magic_enum::magic_enum)
    FetchContent_Declare(
            magic_enum
            GIT_REPOSITORY https://github.com/Neargye/magic_enum.git
            # v0.9.7, pinned by commit (see NOTICE).
            GIT_TAG e046b69a3736d314fad813e159b1c192eaef92cd
    )
    set(_rustyloader_build_shared_libs ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(magic_enum)
    set(BUILD_SHARED_LIBS ${_rustyloader_build_shared_libs})
endif()

if(NOT TARGET fmt::fmt)
    FetchContent_Declare(
            fmt
            GIT_REPOSITORY https://github.com/fmtlib/fmt.git
            # 11.2.0, pinned by commit (see NOTICE).
            GIT_TAG 40626af88bd7df9a5fb80be7b25ac85b122d6c21
    )
    set(_rustyloader_build_shared_libs ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(fmt)
    set(BUILD_SHARED_LIBS ${_rustyloader_build_shared_libs})
endif()

if(NOT TARGET lunasvg::lunasvg)
    FetchContent_Declare(
            lunasvg
            GIT_REPOSITORY https://github.com/sammycage/lunasvg.git
            # v3.5.0, pinned by commit (see NOTICE).
            GIT_TAG 83c58df8103dc7dca423dfd824992af94d49bed6
            EXCLUDE_FROM_ALL
    )
    set(_rustyloader_build_shared_libs ${BUILD_SHARED_LIBS})
    set(BUILD_SHARED_LIBS OFF)
    FetchContent_MakeAvailable(lunasvg)
    set(BUILD_SHARED_LIBS ${_rustyloader_build_shared_libs})
endif()

# --- Dear ImGui (vendored, not fetched) -------------------------------------------------------
# The in-game Mod Menu is drawn with Dear ImGui on the game's own GL context, from inside the
# present hook (pl::render::OnPresentBoundary -> pl::menu). The pack (Lynxifyy/CaramelClient-UI-pack)
# ships the menu as a renderer-agnostic library plus a GLFW desktop backend; GLFW has no Android
# path, so only the renderer-agnostic half is used and the backend is the GLES3 one, which the
# game's context already satisfies. Vendored rather than FetchContent'd because the network is not
# available to a normal Android build and the revision must be pinned for a reproducible binary.
# Licence: MIT (see third_party/imgui/LICENSE.txt and NOTICE).
add_library(${RUSTYLOADER_IMGUI_TARGET} STATIC
        third_party/imgui/imgui.cpp
        third_party/imgui/imgui_draw.cpp
        third_party/imgui/imgui_tables.cpp
        third_party/imgui/imgui_widgets.cpp
        third_party/imgui/backends/imgui_impl_opengl3.cpp)
target_include_directories(${RUSTYLOADER_IMGUI_TARGET} PUBLIC
        third_party/imgui
        third_party/imgui/backends)
# The game's context is GLES3, so the backend compiles against <GLES3/gl3.h> from the NDK and uses
# its own bundled loader. IMGUI_DISABLE_OBSOLETE_FUNCTIONS keeps the surface to the current API.
target_compile_definitions(${RUSTYLOADER_IMGUI_TARGET} PUBLIC
        IMGUI_IMPL_OPENGL_ES3
        IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
# ImGui is third-party code built with the project's strict flags (-Wall -Wextra); silence the
# advisory warnings it would otherwise raise so the build stays clean without touching the source.
target_compile_options(${RUSTYLOADER_IMGUI_TARGET} PRIVATE
        $<$<COMPILE_LANG_AND_ID:CXX,Clang,GNU>:-w>)

find_library(log-lib log REQUIRED)
find_library(android-lib android REQUIRED)
find_library(egl-lib EGL REQUIRED)
find_library(gles-lib GLESv3 REQUIRED)
find_library(z-lib z REQUIRED)
# dlopen/dlsym for the BerryAPI bridge. On the Android NDK these live in libdl, which is a separate
# stub library even though the implementation is in libc.
find_library(dl-lib dl REQUIRED)

# arm64-v8a is the only ABI the client ships (see the client's `ndk abiFilters`), and the only one
# GlossHook is vendored for here. A 32-bit build is not supported; refusing it is clearer than
# silently producing a library the client would never load.
if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR
            "rustyloader supports arm64-v8a only; got ${CMAKE_ANDROID_ARCH_ABI}")
endif()
set(GLOSSHOOK_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lib/ARM64/libGlossHook.a")

if(NOT EXISTS "${GLOSSHOOK_PATH}")
    message(FATAL_ERROR
            "GlossHook static library not found for ${CMAKE_ANDROID_ARCH_ABI}: "
            "${GLOSSHOOK_PATH}")
endif()

target_link_libraries(${RUSTYLOADER_LIBRARY_NAME}
        PUBLIC
        fmt::fmt
        PRIVATE
        ${RUSTYLOADER_IMGUI_TARGET}
        ${GLOSSHOOK_PATH}
        ${log-lib}
        ${android-lib}
        ${egl-lib}
        ${gles-lib}
        ${z-lib}
        ${dl-lib}
        nlohmann_json::nlohmann_json
        Boost::pfr
        magic_enum::magic_enum
        lunasvg::lunasvg
)

install(TARGETS ${RUSTYLOADER_LIBRARY_NAME}
        ARCHIVE DESTINATION lib
        LIBRARY DESTINATION lib
        RUNTIME DESTINATION bin)

install(DIRECTORY include/pl
        DESTINATION include
        FILES_MATCHING
        PATTERN "*.hpp"
        # The public C headers (BerryApiBridge.h, GameCosmetics.h) are part of the SDK surface too;
        # without this an install ships an incomplete header set (audit item 107).
        PATTERN "*.h")

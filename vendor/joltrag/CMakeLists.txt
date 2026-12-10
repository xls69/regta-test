# JoltRag: Jolt Physics (C++17) + the C++11-boundary ragdoll wrapper, built as a
# static lib so the C++11 reVC target can link it. reVC includes only
# src/ragdoll/RagdollPhysics.h (no Jolt headers), keeping the game itself at C++11.
#
# Jolt itself is the vendor/JoltPhysics submodule, pinned by its gitlink. Only its
# Jolt/ tree is compiled — upstream's own Build/CMakeLists.txt is deliberately NOT
# used: its defaults turn on AVX2/F16C/FMADD, which would make the game require a
# CPU we don't want to require, and warnings-as-errors on top.
set(JOLT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../JoltPhysics")
if(NOT EXISTS "${JOLT_DIR}/Jolt/Jolt.h")
    message(FATAL_ERROR "vendor/JoltPhysics is empty — run: git submodule update --init")
endif()

file(GLOB_RECURSE JOLT_SOURCES CONFIGURE_DEPENDS "${JOLT_DIR}/Jolt/*.cpp")

add_library(JoltRag STATIC
    ${JOLT_SOURCES}
    "${CMAKE_CURRENT_SOURCE_DIR}/RagdollPhysics.cpp"
)

# This lib is C++17 regardless of the game's C++11 — that's the whole point.
set_target_properties(JoltRag PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON   # reVC is a SHARED lib on Android; static dep must be PIC
)

# <Jolt/...> resolves from the submodule root; wrapper needs src/ for
# "ragdoll/RagdollPhysics.h".
target_include_directories(JoltRag
    PRIVATE
        "${PROJECT_SOURCE_DIR}/src"
    PUBLIC
        "${JOLT_DIR}"
)

# NDEBUG (Release) strips Jolt asserts; matches reVC's own per-config define.
target_compile_definitions(JoltRag PRIVATE $<IF:$<CONFIG:DEBUG>,,NDEBUG>)

# Jolt has no idea what a Switch is. devkitA64 targets aarch64-none-elf, so none of
# _WIN32 / __ANDROID__ / __linux__ / __APPLE__ is defined, Core.h leaves every
# JPH_PLATFORM_* unset, and the second chain in that same header stops at
# `#error Unknown platform`. Jolt's own escape hatch for consoles is JPH_PLATFORM_BLUE,
# which expects an NDA header we do not have; naming JPH_PLATFORM_LINUX instead takes the
# branch that is actually right for it - POSIX-ish libc, and the ARM breakpoint, which is
# what the CPU chain picks anyway. Set on the Jolt targets rather than patched into the
# submodule: it is someone else's tree and this is our build's business.
if(NINTENDO_SWITCH)
    target_compile_definitions(JoltRag PUBLIC JPH_PLATFORM_LINUX)
    # ...and GNU extensions on, which is the actual reason alloca and posix_memalign came
    # back "not declared in this scope" one after another. Both exist in newlib. Under
    # -std=c++17 the compiler defines __STRICT_ANSI__ and newlib's headers then hide
    # everything outside the C standard - so the missing pieces were never missing, only
    # invisible. -std=gnu++17 makes the same headers show them. One cause, not three.
    #
    # The force-included header stays for prctl alone, which newlib genuinely does not have.
    set_target_properties(JoltRag PROPERTIES CXX_EXTENSIONS ON)
    # ...and the one function newlib declares but does not ship. Compiled in rather than
    # inlined in a header: the declaration is real, so only a real definition satisfies the
    # linker without colliding with it.
    target_sources(JoltRag PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/switch-shims/revc_switch_compat.cpp)
    target_compile_options(JoltRag PUBLIC -include revc_switch_compat.h)
    # ...and <sys/prctl.h>, which newlib also lacks - Jolt asks for it to name its worker
    # threads. switch-shims/ holds a no-op, on the include path for these targets only.
    target_include_directories(JoltRag PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/switch-shims)
    if(TARGET Jolt)
        target_compile_definitions(Jolt PUBLIC JPH_PLATFORM_LINUX)
        set_target_properties(Jolt PROPERTIES CXX_EXTENSIONS ON)
        target_compile_options(Jolt PUBLIC -include revc_switch_compat.h)
        target_include_directories(Jolt PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/switch-shims)
    endif()
endif()

# Jolt's SIMD floor. On x86_64 use SSE4.2; arm64 (Android) uses NEON automatically.
if(NOT MSVC AND (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|amd64|AMD64"))
    target_compile_options(JoltRag PRIVATE -msse4.2)
endif()

find_package(Threads REQUIRED)
target_link_libraries(JoltRag PUBLIC Threads::Threads)

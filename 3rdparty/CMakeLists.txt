add_subdirectory(SDL)
add_subdirectory(imgui)

# HTTP server of the MCP server (header only), MIT.
add_library(httplib INTERFACE)
target_include_directories(httplib INTERFACE cpp-httplib)
find_package(Threads REQUIRED)
target_link_libraries(httplib INTERFACE Threads::Threads)

if (WIN32)
    target_link_libraries(httplib INTERFACE ws2_32)
endif()

# Code editor with syntax colors (shader editor), MIT.
add_library(ImGuiColorTextEdit STATIC ImGuiColorTextEdit/TextEditor.cpp)
target_include_directories(ImGuiColorTextEdit PUBLIC ImGuiColorTextEdit)
target_link_libraries(ImGuiColorTextEdit PUBLIC imgui)

# Speech recognition for the subtitles (whisper.cpp, MIT, cloned: see
# docs/ARCHITECTURE.md), static, on the GPU through Vulkan. Optional.
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/whisper.cpp/CMakeLists.txt")
    set(QUICKEDIT_WHISPER ON PARENT_SCOPE)

    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(WHISPER_BUILD_SERVER OFF CACHE BOOL "" FORCE)
    set(GGML_VULKAN ON CACHE BOOL "" FORCE)
    set(GGML_OPENMP OFF CACHE BOOL "" FORCE)

    # For the processors of the users, not the one of the machine building
    # it (an AVX-512 build machine gives an illegal instruction elsewhere):
    # AVX2, FMA and F16C, every x86-64 processor since 2013-2015.
    set(GGML_NATIVE OFF CACHE BOOL "" FORCE)
    set(GGML_AVX ON CACHE BOOL "" FORCE)
    set(GGML_AVX2 ON CACHE BOOL "" FORCE)
    set(GGML_FMA ON CACHE BOOL "" FORCE)
    set(GGML_F16C ON CACHE BOOL "" FORCE)

    add_subdirectory(whisper.cpp EXCLUDE_FROM_ALL)
endif()

# Color management (OB-COLOR-009e): OpenColorIO 2.4 (BSD-3-Clause), static,
# cloned: see docs/ARCHITECTURE.md. Optional: without it the OCIO nodes and
# the ACES mode report that the program was built without it.
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/OpenColorIO/CMakeLists.txt")
    set(QUICKEDIT_OCIO ON PARENT_SCOPE)

    set(OCIO_BUILD_APPS OFF CACHE BOOL "" FORCE)
    set(OCIO_BUILD_PYTHON OFF CACHE BOOL "" FORCE)
    set(OCIO_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(OCIO_BUILD_OPENFX OFF CACHE BOOL "" FORCE)
    set(OCIO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(OCIO_BUILD_GPU_TESTS OFF CACHE BOOL "" FORCE)
    set(OCIO_INSTALL_EXT_PACKAGES ALL CACHE STRING "" FORCE)
    set(OCIO_WARNING_AS_ERROR OFF CACHE BOOL "" FORCE)
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

    # OpenColorIO builds with C++17 at most and wants CMAKE_CXX_STANDARD in
    # the cache: its own scope, the rest of the project stays in C++20.
    set(CMAKE_CXX_STANDARD 17 CACHE STRING "" FORCE)

    function(quickedit_add_ocio)
        set(CMAKE_CXX_STANDARD 17)

        # The packages OpenColorIO builds itself come with old CMake files
        # (CMake 4 refuses them without a policy minimum), and must use the
        # static runtime of the rest of the project.
        set(packageArgs
            -DCMAKE_POLICY_VERSION_MINIMUM=3.5
            -DCMAKE_POLICY_DEFAULT_CMP0091=NEW
            -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded
            "-DCMAKE_C_FLAGS_RELEASE=/MT /O2 /Ob2 /DNDEBUG"
            "-DCMAKE_CXX_FLAGS_RELEASE=/MT /O2 /Ob2 /DNDEBUG"
            -DYAML_MSVC_SHARED_RT=OFF)

        # The module of expat of OpenColorIO names the library for the dynamic
        # runtime: ours is a copy for the static one.
        list(PREPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake/ocio")

        foreach(package expat EXPAT yaml-cpp pystring Imath ZLIB minizip-ng)
            set(${package}_CMAKE_ARGS ${packageArgs})
        endforeach()

        add_subdirectory(OpenColorIO EXCLUDE_FROM_ALL)
    endfunction()

    quickedit_add_ocio()
endif()

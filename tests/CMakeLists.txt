add_executable(QuickEditCoreTests CoreTests.cpp)
target_link_libraries(QuickEditCoreTests PRIVATE QuickEditCore QuickEditMedia)

if (MSVC)
    target_compile_options(QuickEditCoreTests PRIVATE /utf-8)
endif()

add_test(NAME CoreTests COMMAND QuickEditCoreTests)

if (WIN32)
    # FFmpeg DLLs next to the executable
    add_custom_command(TARGET QuickEditCoreTests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FFMPEG_RUNTIME_DLLS} $<TARGET_FILE_DIR:QuickEditCoreTests>
        COMMAND_EXPAND_LISTS
    )
endif()

# The color pipeline on the GPU (the target is in src/CMakeLists.txt); it needs
# OpenColorIO. The DLLs it uses are the ones next to the application.
if (QUICKEDIT_OCIO)
    add_test(NAME ColorPipelineTests COMMAND QuickEditColorTests)
endif()

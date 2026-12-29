find_program(ZRL_GLSL_VALIDATOR glslangValidator REQUIRED HINTS "$ENV{VULKAN_SDK}/Bin")

set(ZRL_RASTER_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/RasterShaders")
file(MAKE_DIRECTORY "${ZRL_RASTER_SHADER_OUT_DIR}")

set(ZRL_FULLSCREEN_VERT_SRC "${ZEN_RENDER_SOURCE_DIR}/Example/Fullscreen.vert")
set(ZRL_GRADIENT_FRAG_SRC "${ZEN_RENDER_SOURCE_DIR}/Example/Gradient.frag")
set(ZRL_COMPOSITE_FRAG_SRC "${ZEN_RENDER_SOURCE_DIR}/Example/Composite.frag")
set(ZRL_FILL_IMAGE_COMP_SRC "${PROJECT_SOURCE_DIR}/Examples/ComputeHost/Shaders/FillImageGuarded.comp")

foreach(req_shader IN ITEMS
    "${ZRL_FULLSCREEN_VERT_SRC}"
    "${ZRL_GRADIENT_FRAG_SRC}"
    "${ZRL_COMPOSITE_FRAG_SRC}"
    "${ZRL_FILL_IMAGE_COMP_SRC}")
    if(NOT EXISTS "${req_shader}")
        message(FATAL_ERROR "Expected shader source at ${req_shader}")
    endif()
endforeach()

set(ZRL_RASTER_SPV_OUTPUTS)
function(zrl_compile_raster_shader src_path out_name)
    set(out_spv "${ZRL_RASTER_SHADER_OUT_DIR}/${out_name}.spv")
    add_custom_command(
        OUTPUT "${out_spv}"
        COMMAND "${ZRL_GLSL_VALIDATOR}" --target-env vulkan1.2 -V "${src_path}" -o "${out_spv}"
        DEPENDS "${src_path}"
        VERBATIM)
    list(APPEND ZRL_RASTER_SPV_OUTPUTS "${out_spv}")
    set(ZRL_RASTER_SPV_OUTPUTS "${ZRL_RASTER_SPV_OUTPUTS}" PARENT_SCOPE)
endfunction()

zrl_compile_raster_shader("${ZRL_FULLSCREEN_VERT_SRC}" "Fullscreen.vert")
zrl_compile_raster_shader("${ZRL_GRADIENT_FRAG_SRC}" "Gradient.frag")
zrl_compile_raster_shader("${ZRL_COMPOSITE_FRAG_SRC}" "Composite.frag")
zrl_compile_raster_shader("${ZRL_FILL_IMAGE_COMP_SRC}" "FillImageGuarded.comp")

add_custom_target(ZenRenderLangRasterShaders DEPENDS ${ZRL_RASTER_SPV_OUTPUTS})

add_executable(ZenRenderLangRasterHost Main.cpp VisualOutput.cpp VisualOutput.h)
add_dependencies(ZenRenderLangRasterHost ZenRenderLangRasterShaders)
target_link_libraries(ZenRenderLangRasterHost PRIVATE ZenRenderLang::Compiler ZenRender::Features ZenRHI::Vulkan)
if(WIN32)
    target_link_libraries(ZenRenderLangRasterHost PRIVATE user32 gdi32 ole32 windowscodecs)
endif()
target_compile_definitions(ZenRenderLangRasterHost PRIVATE
    ZRL_RASTER_SHADER_DIR="${ZRL_RASTER_SHADER_OUT_DIR}")

if(MSVC)
    target_compile_options(ZenRenderLangRasterHost PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ZenRenderLangRasterHost PRIVATE -Wall -Wextra)
endif()

set(ZRL_RASTER_SHADER_DIR "${ZRL_RASTER_SHADER_OUT_DIR}" CACHE INTERNAL "Compiled M5 raster/mixed shader SPIR-V directory")

find_program(ZRL_GLSL_VALIDATOR glslangValidator REQUIRED HINTS "$ENV{VULKAN_SDK}/Bin")

set(ZRL_COMPUTE_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/ComputeShaders")
file(MAKE_DIRECTORY "${ZRL_COMPUTE_SHADER_OUT_DIR}")

set(ZRL_WRITE_PATTERN_SRC "${ZEN_RENDER_SOURCE_DIR}/Example/WritePattern.comp")
if(NOT EXISTS "${ZRL_WRITE_PATTERN_SRC}")
    message(FATAL_ERROR "Expected read-only WritePattern.comp at ${ZRL_WRITE_PATTERN_SRC}")
endif()

set(ZRL_COMPUTE_SPV_OUTPUTS)
function(zrl_compile_compute_shader src_path out_name)
    set(out_spv "${ZRL_COMPUTE_SHADER_OUT_DIR}/${out_name}.spv")
    add_custom_command(
        OUTPUT "${out_spv}"
        COMMAND "${ZRL_GLSL_VALIDATOR}" --target-env vulkan1.2 -V "${src_path}" -o "${out_spv}"
        DEPENDS "${src_path}"
        VERBATIM)
    list(APPEND ZRL_COMPUTE_SPV_OUTPUTS "${out_spv}")
    set(ZRL_COMPUTE_SPV_OUTPUTS "${ZRL_COMPUTE_SPV_OUTPUTS}" PARENT_SCOPE)
endfunction()

zrl_compile_compute_shader("${ZRL_WRITE_PATTERN_SRC}" "WritePattern.comp")
zrl_compile_compute_shader("${CMAKE_CURRENT_SOURCE_DIR}/Shaders/WritePatternGuarded.comp" "WritePatternGuarded.comp")
zrl_compile_compute_shader("${CMAKE_CURRENT_SOURCE_DIR}/Shaders/AddOffsetGuarded.comp" "AddOffsetGuarded.comp")
zrl_compile_compute_shader("${CMAKE_CURRENT_SOURCE_DIR}/Shaders/FillImageGuarded.comp" "FillImageGuarded.comp")

add_custom_target(ZenRenderLangComputeShaders DEPENDS ${ZRL_COMPUTE_SPV_OUTPUTS})

add_executable(ZenRenderLangComputeHost Main.cpp)
add_dependencies(ZenRenderLangComputeHost ZenRenderLangComputeShaders)
target_link_libraries(ZenRenderLangComputeHost PRIVATE ZenRenderLang::Compiler ZenRender::Features ZenRHI::Vulkan)
target_compile_definitions(ZenRenderLangComputeHost PRIVATE
    ZRL_COMPUTE_SHADER_DIR="${ZRL_COMPUTE_SHADER_OUT_DIR}")

if(MSVC)
    target_compile_options(ZenRenderLangComputeHost PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ZenRenderLangComputeHost PRIVATE -Wall -Wextra)
endif()

set(ZRL_COMPUTE_SHADER_DIR "${ZRL_COMPUTE_SHADER_OUT_DIR}" CACHE INTERNAL "Compiled M4 compute shader SPIR-V directory")

find_program(ZRL_GLSL_VALIDATOR glslangValidator REQUIRED HINTS "$ENV{VULKAN_SDK}/Bin")

set(ZRL_TEMPORAL_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/TemporalShaders")
file(MAKE_DIRECTORY "${ZRL_TEMPORAL_SHADER_OUT_DIR}")

set(ZRL_TEMPORAL_SPV_OUTPUTS)
function(zrl_compile_temporal_shader src_path out_name)
    set(out_spv "${ZRL_TEMPORAL_SHADER_OUT_DIR}/${out_name}.spv")
    add_custom_command(
        OUTPUT "${out_spv}"
        COMMAND "${ZRL_GLSL_VALIDATOR}" --target-env vulkan1.2 -V "${src_path}" -o "${out_spv}"
        DEPENDS "${src_path}"
        VERBATIM)
    list(APPEND ZRL_TEMPORAL_SPV_OUTPUTS "${out_spv}")
    set(ZRL_TEMPORAL_SPV_OUTPUTS "${ZRL_TEMPORAL_SPV_OUTPUTS}" PARENT_SCOPE)
endfunction()

zrl_compile_temporal_shader("${CMAKE_CURRENT_SOURCE_DIR}/Shaders/TemporalStep.comp" "TemporalStep.comp")
zrl_compile_temporal_shader("${CMAKE_CURRENT_SOURCE_DIR}/Shaders/TemporalPost.comp" "TemporalPost.comp")

add_custom_target(ZenRenderLangTemporalShaders DEPENDS ${ZRL_TEMPORAL_SPV_OUTPUTS})

set(ZRL_TEMPORAL_SHADER_DIR "${ZRL_TEMPORAL_SHADER_OUT_DIR}" CACHE INTERNAL "Compiled M6 temporal shader SPIR-V directory")

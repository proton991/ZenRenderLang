cmake_minimum_required(VERSION 3.24)
project(ZenRenderLangInstalledConsumer LANGUAGES CXX)

find_package(ZenRenderLang 0.2 CONFIG REQUIRED COMPONENTS Compiler)
find_package(ZenRHI 0.2 CONFIG REQUIRED COMPONENTS Vulkan)
find_program(ZRL_GLSL_VALIDATOR glslangValidator REQUIRED HINTS "$ENV{VULKAN_SDK}/Bin")

include(CTest)

set(CONSUMER_SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/Shaders")
file(MAKE_DIRECTORY "${CONSUMER_SHADER_OUT_DIR}")

set(CONSUMER_SPV_OUTPUTS)
function(consumer_compile_shader src_path out_name)
    set(out_spv "${CONSUMER_SHADER_OUT_DIR}/${out_name}.spv")
    add_custom_command(
        OUTPUT "${out_spv}"
        COMMAND "${ZRL_GLSL_VALIDATOR}" --target-env vulkan1.2 -V "${src_path}" -o "${out_spv}"
        DEPENDS "${src_path}"
        VERBATIM)
    list(APPEND CONSUMER_SPV_OUTPUTS "${out_spv}")
    set(CONSUMER_SPV_OUTPUTS "${CONSUMER_SPV_OUTPUTS}" PARENT_SCOPE)
endfunction()

consumer_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ConsumerTransformV1.comp" "ConsumerTransformV1.comp")
consumer_compile_shader("${CMAKE_CURRENT_SOURCE_DIR}/Shaders/ConsumerTransformV2.comp" "ConsumerTransformV2.comp")

add_custom_target(ConsumerShaders DEPENDS ${CONSUMER_SPV_OUTPUTS})

add_executable(ZenRenderLangInstalledConsumer Main.cpp)
add_dependencies(ZenRenderLangInstalledConsumer ConsumerShaders)
target_compile_features(ZenRenderLangInstalledConsumer PRIVATE cxx_std_20)
target_link_libraries(ZenRenderLangInstalledConsumer PRIVATE ZenRenderLang::Compiler ZenRHI::Vulkan)
target_compile_definitions(ZenRenderLangInstalledConsumer PRIVATE
    CONSUMER_SHADER_DIR="${CONSUMER_SHADER_OUT_DIR}"
    CONSUMER_ZRL_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Zrl"
    CONSUMER_WORK_DIR="${CMAKE_CURRENT_BINARY_DIR}/work")

if(MSVC)
    target_compile_options(ZenRenderLangInstalledConsumer PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ZenRenderLangInstalledConsumer PRIVATE -Wall -Wextra)
endif()

if(BUILD_TESTING)
    add_test(NAME InstalledConsumer.cpu COMMAND ZenRenderLangInstalledConsumer --cpu-only)
    set_tests_properties(InstalledConsumer.cpu PROPERTIES LABELS unit)

    foreach(exec_mode IN ITEMS inline threaded)
        foreach(async_mode IN ITEMS off on)
            set(test_name "InstalledConsumer.gpu.${exec_mode}.async_${async_mode}")
            add_test(NAME "${test_name}"
                COMMAND ZenRenderLangInstalledConsumer "--${exec_mode}" --async "${async_mode}")
            set_tests_properties("${test_name}" PROPERTIES LABELS gpu RUN_SERIAL TRUE)
        endforeach()
    endforeach()
endif()

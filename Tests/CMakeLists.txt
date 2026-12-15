add_executable(ZenRenderLangSkeletonTests CompilerSkeletonTests.cpp)
target_link_libraries(ZenRenderLangSkeletonTests PRIVATE ZenRenderLang::Compiler)

add_executable(ZenRenderLangFrontendTests ParserAndFrontendTests.cpp)
target_link_libraries(ZenRenderLangFrontendTests PRIVATE ZenRenderLang::Compiler)
target_compile_definitions(ZenRenderLangFrontendTests PRIVATE
    ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp")
if(TARGET zrlc)
    target_compile_definitions(ZenRenderLangFrontendTests PRIVATE
        ZRL_CLI_PATH="$<TARGET_FILE:zrlc>")
endif()

add_executable(ZenRenderLangCompositionTests CompositionAndCliTests.cpp)
target_link_libraries(ZenRenderLangCompositionTests PRIVATE ZenRenderLang::Compiler ZenRenderLangHostProfiles)
target_compile_definitions(ZenRenderLangCompositionTests PRIVATE
    ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp")
if(TARGET zrlc)
    target_compile_definitions(ZenRenderLangCompositionTests PRIVATE
        ZRL_CLI_PATH="$<TARGET_FILE:zrlc>")
endif()

add_executable(ZenRenderLangAuthoredComputeTransferTests AuthoredComputeTransferTests.cpp)
target_link_libraries(ZenRenderLangAuthoredComputeTransferTests PRIVATE ZenRenderLang::Compiler ZenRenderLangHostProfiles)
target_compile_definitions(ZenRenderLangAuthoredComputeTransferTests PRIVATE
    ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp")
if(TARGET zrlc)
    target_compile_definitions(ZenRenderLangAuthoredComputeTransferTests PRIVATE
        ZRL_CLI_PATH="$<TARGET_FILE:zrlc>")
endif()

add_executable(ZenRenderLangAuthoredRasterTests AuthoredRasterTests.cpp)
target_link_libraries(ZenRenderLangAuthoredRasterTests PRIVATE ZenRenderLang::Compiler ZenRenderLangHostProfiles)
target_compile_definitions(ZenRenderLangAuthoredRasterTests PRIVATE
    ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp")
if(TARGET zrlc)
    target_compile_definitions(ZenRenderLangAuthoredRasterTests PRIVATE
        ZRL_CLI_PATH="$<TARGET_FILE:zrlc>")
endif()

add_executable(ZenRenderLangTemporalUnitTests TemporalHistoryUnitTests.cpp)
target_link_libraries(ZenRenderLangTemporalUnitTests PRIVATE ZenRenderLang::Compiler ZenRenderLangHostProfiles)
target_compile_definitions(ZenRenderLangTemporalUnitTests PRIVATE
    ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp")
if(TARGET zrlc)
    target_compile_definitions(ZenRenderLangTemporalUnitTests PRIVATE
        ZRL_CLI_PATH="$<TARGET_FILE:zrlc>")
endif()

add_executable(ZenRenderLangReloadUnitTests ReloadUnitTests.cpp)
target_link_libraries(ZenRenderLangReloadUnitTests PRIVATE ZenRenderLang::Compiler ZenRenderLangHostProfiles)
target_compile_definitions(ZenRenderLangReloadUnitTests PRIVATE
    ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp")

if(MSVC)
    target_compile_options(ZenRenderLangSkeletonTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangFrontendTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangCompositionTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangAuthoredComputeTransferTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangAuthoredRasterTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangTemporalUnitTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangReloadUnitTests PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ZenRenderLangSkeletonTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangFrontendTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangCompositionTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangAuthoredComputeTransferTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangAuthoredRasterTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangTemporalUnitTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangReloadUnitTests PRIVATE -Wall -Wextra)
endif()

add_test(NAME ZenRenderLangSkeletonTests COMMAND ZenRenderLangSkeletonTests)
set_tests_properties(ZenRenderLangSkeletonTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangFrontendTests COMMAND ZenRenderLangFrontendTests)
set_tests_properties(ZenRenderLangFrontendTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangCompositionTests COMMAND ZenRenderLangCompositionTests)
set_tests_properties(ZenRenderLangCompositionTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangAuthoredComputeTransferTests COMMAND ZenRenderLangAuthoredComputeTransferTests)
set_tests_properties(ZenRenderLangAuthoredComputeTransferTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangAuthoredRasterTests COMMAND ZenRenderLangAuthoredRasterTests)
set_tests_properties(ZenRenderLangAuthoredRasterTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangTemporalUnitTests COMMAND ZenRenderLangTemporalUnitTests)
set_tests_properties(ZenRenderLangTemporalUnitTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangReloadUnitTests COMMAND ZenRenderLangReloadUnitTests)
set_tests_properties(ZenRenderLangReloadUnitTests PROPERTIES LABELS unit)

if(TARGET zrlc)
    add_test(NAME ZenRenderLangCliVersion COMMAND zrlc --version)
    set_tests_properties(ZenRenderLangCliVersion PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "zrlc 0\\.2\\.0 \\(ZenRender 0\\.2\\)")

    add_test(NAME ZenRenderLangCliHelp COMMAND zrlc --help)
    set_tests_properties(ZenRenderLangCliHelp PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "zrlc check \\[--syntax-only \\| --binary\\]")

    add_test(NAME ZenRenderLangCliCheckSpec01 COMMAND zrlc check --profile minimal "${PROJECT_SOURCE_DIR}/Examples/Spec/01_gate_with_bypass.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec01 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "full check passed")

    add_test(NAME ZenRenderLangCliInspectSpec01 COMMAND zrlc inspect --profile minimal "${PROJECT_SOURCE_DIR}/Examples/Spec/01_gate_with_bypass.zrl")
    set_tests_properties(ZenRenderLangCliInspectSpec01 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "Kind: Feature Graph")

    add_test(NAME ZenRenderLangCliCheckSpec02 COMMAND zrlc check --syntax-only "${PROJECT_SOURCE_DIR}/Examples/Spec/02_reused_subgraph.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec02 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "syntax-only check passed")

    add_test(NAME ZenRenderLangCliCheckSpec03 COMMAND zrlc check --syntax-only "${PROJECT_SOURCE_DIR}/Examples/Spec/03_typed_gi_bundle.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec03 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "syntax-only check passed")

    add_test(NAME ZenRenderLangCliCheckSpec04SyntaxOnly COMMAND zrlc check --syntax-only "${PROJECT_SOURCE_DIR}/Examples/Spec/04_two_pass_effect.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec04SyntaxOnly PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "syntax-only check passed")

    add_test(NAME ZenRenderLangCliCheckSpec04RasterProfile COMMAND zrlc check --profile raster "${PROJECT_SOURCE_DIR}/Examples/Spec/04_two_pass_effect.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec04RasterProfile PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "full check passed for pipeline 'TwoPassDemo' with profile 'raster'")

    add_test(NAME ZenRenderLangCliCheckPresentationOffscreen COMMAND zrlc check --profile raster "${PROJECT_SOURCE_DIR}/Examples/RasterHost/PresentationOffscreen.zrl")
    set_tests_properties(ZenRenderLangCliCheckPresentationOffscreen PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "full check passed for pipeline 'PresentationOffscreen' with profile 'raster'")

    add_test(NAME ZenRenderLangCliInspectPresentationOffscreen COMMAND zrlc inspect --profile raster "${PROJECT_SOURCE_DIR}/Examples/RasterHost/PresentationOffscreen.zrl")
    set_tests_properties(ZenRenderLangCliInspectPresentationOffscreen PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "Required programs \\(2\\):")

    add_test(NAME ZenRenderLangCliCheckMixedComputeRaster COMMAND zrlc check --profile raster "${PROJECT_SOURCE_DIR}/Examples/RasterHost/MixedComputeRaster.zrl")
    set_tests_properties(ZenRenderLangCliCheckMixedComputeRaster PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "full check passed for pipeline 'MixedComputeRaster' with profile 'raster'")

    add_test(NAME ZenRenderLangCliInspectMixedComputeRaster COMMAND zrlc inspect --profile raster "${PROJECT_SOURCE_DIR}/Examples/RasterHost/MixedComputeRaster.zrl")
    set_tests_properties(ZenRenderLangCliInspectMixedComputeRaster PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "Authored features \\(2\\):")

    add_test(NAME ZenRenderLangCliCheckUnusedTransientCulled COMMAND zrlc check --profile raster "${PROJECT_SOURCE_DIR}/Examples/RasterHost/UnusedTransientCulled.zrl")
    set_tests_properties(ZenRenderLangCliCheckUnusedTransientCulled PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "full check passed for pipeline 'UnusedTransientCulled' with profile 'raster'")

    add_test(NAME ZenRenderLangCliCheckComputeReadback COMMAND zrlc check --profile compute "${PROJECT_SOURCE_DIR}/Examples/ComputeHost/ComputeReadback.zrl")
    set_tests_properties(ZenRenderLangCliCheckComputeReadback PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "full check passed for pipeline 'ComputeReadback' with profile 'compute'")

    add_test(NAME ZenRenderLangCliInspectComputeReadback COMMAND zrlc inspect --profile compute "${PROJECT_SOURCE_DIR}/Examples/ComputeHost/ComputeReadback.zrl")
    set_tests_properties(ZenRenderLangCliInspectComputeReadback PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "Required programs \\(1\\):")

    add_test(NAME ZenRenderLangCliCheckTemporalAccum COMMAND zrlc check --profile temporal "${PROJECT_SOURCE_DIR}/Examples/TemporalHost/TemporalAccum.zrl")
    set_tests_properties(ZenRenderLangCliCheckTemporalAccum PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "full check passed for pipeline 'TemporalAccumDemo' with profile 'temporal'")

    add_test(NAME ZenRenderLangCliInspectTemporalAccum COMMAND zrlc inspect --profile temporal "${PROJECT_SOURCE_DIR}/Examples/TemporalHost/TemporalAccum.zrl")
    set_tests_properties(ZenRenderLangCliInspectTemporalAccum PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "Required programs \\(2\\):")
endif()

if(ZRL_BUILD_STOCK_PROFILE)
    add_executable(ZenRenderLangStockProfileTests StockProfileCheckTests.cpp)
    target_link_libraries(ZenRenderLangStockProfileTests PRIVATE ZenRenderLang::Compiler ZenRender::RenderCore)
    target_compile_definitions(ZenRenderLangStockProfileTests PRIVATE
        ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
        ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp")
    if(MSVC)
        target_compile_options(ZenRenderLangStockProfileTests PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(ZenRenderLangStockProfileTests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME ZenRenderLangStockProfileTests COMMAND ZenRenderLangStockProfileTests)
    set_tests_properties(ZenRenderLangStockProfileTests PROPERTIES LABELS unit)

    if(TARGET zrlc)
        add_test(NAME ZenRenderLangCliCheckStockFlat
            COMMAND zrlc check --profile stock "${PROJECT_SOURCE_DIR}/Examples/Stock/StockScene.zrl")
        set_tests_properties(ZenRenderLangCliCheckStockFlat PROPERTIES
            LABELS unit
            PASS_REGULAR_EXPRESSION "full check passed for pipeline 'StockScene' with profile 'stock'")

        add_test(NAME ZenRenderLangCliCheckStockGroupedGI
            COMMAND zrlc check --profile stock "${PROJECT_SOURCE_DIR}/Examples/Stock/StockSceneGroupedGI.zrl")
        set_tests_properties(ZenRenderLangCliCheckStockGroupedGI PROPERTIES
            LABELS unit
            PASS_REGULAR_EXPRESSION "full check passed for pipeline 'StockSceneGroupedGI' with profile 'stock'")

        add_test(NAME ZenRenderLangCliInspectStockGroupedGI
            COMMAND zrlc inspect --profile stock "${PROJECT_SOURCE_DIR}/Examples/Stock/StockSceneGroupedGI.zrl")
        set_tests_properties(ZenRenderLangCliInspectStockGroupedGI PROPERTIES
            LABELS unit
            PASS_REGULAR_EXPRESSION "Subgraphs \\(1\\):")
    endif()
endif()

if(ZRL_BUILD_GPU_TESTS)
    if(NOT TARGET ZenRHI::Vulkan)
        message(FATAL_ERROR "ZRL_BUILD_GPU_TESTS=ON requires target ZenRHI::Vulkan")
    endif()
    add_executable(ZenRenderLangTwoViewsGpuTests TwoViewsGpuTests.cpp)
    target_link_libraries(ZenRenderLangTwoViewsGpuTests PRIVATE ZenRenderLang::Compiler ZenRenderLangHostProfiles ZenRHI::Vulkan)
    target_compile_definitions(ZenRenderLangTwoViewsGpuTests PRIVATE
        ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
        ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp")
    if(MSVC)
        target_compile_options(ZenRenderLangTwoViewsGpuTests PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(ZenRenderLangTwoViewsGpuTests PRIVATE -Wall -Wextra)
    endif()

    foreach(exec_mode IN ITEMS inline threaded)
        foreach(async_mode IN ITEMS off on)
            set(test_name "ZenRenderLangTwoViewsGpu.${exec_mode}.async_${async_mode}")
            add_test(NAME "${test_name}" COMMAND ZenRenderLangTwoViewsGpuTests "--${exec_mode}" --async "${async_mode}")
            set_tests_properties("${test_name}" PROPERTIES LABELS gpu RUN_SERIAL TRUE)
        endforeach()
    endforeach()

    if(TARGET ZenRenderLangComputeHost)
        add_executable(ZenRenderLangComputeTransferGpuTests ComputeTransferGpuTests.cpp)
        add_dependencies(ZenRenderLangComputeTransferGpuTests ZenRenderLangComputeShaders ZenRenderLangComputeHost)
        target_link_libraries(ZenRenderLangComputeTransferGpuTests PRIVATE ZenRenderLang::Compiler ZenRender::Features ZenRHI::Vulkan)
        target_compile_definitions(ZenRenderLangComputeTransferGpuTests PRIVATE
            ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
            ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp"
            ZRL_COMPUTE_SHADER_DIR="${ZRL_COMPUTE_SHADER_DIR}"
            ZRL_COMPUTE_HOST_PATH="$<TARGET_FILE:ZenRenderLangComputeHost>")
        if(MSVC)
            target_compile_options(ZenRenderLangComputeTransferGpuTests PRIVATE /W4 /permissive- /utf-8)
        else()
            target_compile_options(ZenRenderLangComputeTransferGpuTests PRIVATE -Wall -Wextra)
        endif()

        foreach(exec_mode IN ITEMS inline threaded)
            foreach(async_mode IN ITEMS off on)
                set(test_name "ZenRenderLangComputeTransferGpu.${exec_mode}.async_${async_mode}")
                add_test(NAME "${test_name}" COMMAND ZenRenderLangComputeTransferGpuTests "--${exec_mode}" --async "${async_mode}")
                set_tests_properties("${test_name}" PROPERTIES LABELS gpu RUN_SERIAL TRUE)
            endforeach()
        endforeach()
    endif()

    if(TARGET ZenRenderLangRasterHost)
        add_executable(ZenRenderLangRasterMixedGpuTests RasterMixedGpuTests.cpp)
        add_dependencies(ZenRenderLangRasterMixedGpuTests ZenRenderLangRasterShaders ZenRenderLangRasterHost)
        target_link_libraries(ZenRenderLangRasterMixedGpuTests PRIVATE ZenRenderLang::Compiler ZenRender::Features ZenRHI::Vulkan)
        target_compile_definitions(ZenRenderLangRasterMixedGpuTests PRIVATE
            ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
            ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp"
            ZRL_RASTER_SHADER_DIR="${ZRL_RASTER_SHADER_DIR}"
            ZRL_RASTER_HOST_PATH="$<TARGET_FILE:ZenRenderLangRasterHost>")
        if(MSVC)
            target_compile_options(ZenRenderLangRasterMixedGpuTests PRIVATE /W4 /permissive- /utf-8)
        else()
            target_compile_options(ZenRenderLangRasterMixedGpuTests PRIVATE -Wall -Wextra)
        endif()

        foreach(exec_mode IN ITEMS inline threaded)
            foreach(async_mode IN ITEMS off on)
                set(test_name "ZenRenderLangRasterMixedGpu.${exec_mode}.async_${async_mode}")
                add_test(NAME "${test_name}" COMMAND ZenRenderLangRasterMixedGpuTests "--${exec_mode}" --async "${async_mode}")
                set_tests_properties("${test_name}" PROPERTIES LABELS gpu RUN_SERIAL TRUE)
            endforeach()
        endforeach()
    endif()

    if(TARGET ZenRenderLangTemporalShaders)
        add_executable(ZenRenderLangTemporalGpuTests TemporalHistoryGpuTests.cpp)
        add_dependencies(ZenRenderLangTemporalGpuTests ZenRenderLangTemporalShaders)
        target_link_libraries(ZenRenderLangTemporalGpuTests PRIVATE ZenRenderLang::Compiler ZenRender::Features ZenRHI::Vulkan)
        target_compile_definitions(ZenRenderLangTemporalGpuTests PRIVATE
            ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
            ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp"
            ZRL_TEMPORAL_SHADER_DIR="${ZRL_TEMPORAL_SHADER_DIR}")
        if(MSVC)
            target_compile_options(ZenRenderLangTemporalGpuTests PRIVATE /W4 /permissive- /utf-8)
        else()
            target_compile_options(ZenRenderLangTemporalGpuTests PRIVATE -Wall -Wextra)
        endif()

        foreach(exec_mode IN ITEMS inline threaded)
            foreach(async_mode IN ITEMS off on)
                set(test_name "ZenRenderLangTemporalGpu.${exec_mode}.async_${async_mode}")
                add_test(NAME "${test_name}" COMMAND ZenRenderLangTemporalGpuTests "--${exec_mode}" --async "${async_mode}")
                set_tests_properties("${test_name}" PROPERTIES LABELS gpu RUN_SERIAL TRUE)
            endforeach()
        endforeach()
    endif()

    if(ZRL_BUILD_STOCK_PROFILE)
        add_executable(ZenRenderLangStockSceneGpuTests StockSceneGpuTests.cpp)
        target_link_libraries(ZenRenderLangStockSceneGpuTests PRIVATE ZenRenderLang::Compiler ZenRender::RenderCore ZenRHI::Vulkan)
        set(zrl_stock_shaders "${CMAKE_CURRENT_BINARY_DIR}/SpvShaders")
        zen_render_compile_shaders(ZenRenderLangStockShaders "${zrl_stock_shaders}")
        add_dependencies(ZenRenderLangStockSceneGpuTests ZenRenderLangStockShaders)
        target_compile_definitions(ZenRenderLangStockSceneGpuTests PRIVATE
            ZRL_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
            ZRL_TEST_TMP_DIR="${PROJECT_BINARY_DIR}/zrl_test_tmp"
            ZRL_STOCK_SHADER_DIR="${zrl_stock_shaders}")
        if(MSVC)
            target_compile_options(ZenRenderLangStockSceneGpuTests PRIVATE /W4 /permissive- /utf-8)
        else()
            target_compile_options(ZenRenderLangStockSceneGpuTests PRIVATE -Wall -Wextra)
        endif()

        foreach(exec_mode IN ITEMS inline threaded)
            foreach(async_mode IN ITEMS off on)
                set(test_name "ZenRenderLangStockSceneGpu.${exec_mode}.async_${async_mode}")
                add_test(NAME "${test_name}" COMMAND ZenRenderLangStockSceneGpuTests "--${exec_mode}" --async "${async_mode}")
                set_tests_properties("${test_name}" PROPERTIES LABELS gpu RUN_SERIAL TRUE)
            endforeach()
        endforeach()
    endif()
endif()

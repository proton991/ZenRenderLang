add_executable(ZenRenderLangSkeletonTests CompilerSkeletonTests.cpp)
target_link_libraries(ZenRenderLangSkeletonTests PRIVATE ZenRenderLang::Compiler)

add_executable(ZenRenderLangFrontendTests ParserAndFrontendTests.cpp)
target_link_libraries(ZenRenderLangFrontendTests PRIVATE ZenRenderLang::Compiler)
target_compile_definitions(ZenRenderLangFrontendTests PRIVATE
    ZRL_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    ZRL_TEST_TMP_DIR="${CMAKE_BINARY_DIR}/zrl_test_tmp")
if(TARGET zrlc)
    target_compile_definitions(ZenRenderLangFrontendTests PRIVATE
        ZRL_CLI_PATH="$<TARGET_FILE:zrlc>")
endif()

add_executable(ZenRenderLangCompositionTests CompositionAndCliTests.cpp)
target_link_libraries(ZenRenderLangCompositionTests PRIVATE ZenRenderLang::Compiler ZenRenderLangHostProfiles)
target_compile_definitions(ZenRenderLangCompositionTests PRIVATE
    ZRL_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    ZRL_TEST_TMP_DIR="${CMAKE_BINARY_DIR}/zrl_test_tmp")
if(TARGET zrlc)
    target_compile_definitions(ZenRenderLangCompositionTests PRIVATE
        ZRL_CLI_PATH="$<TARGET_FILE:zrlc>")
endif()

if(MSVC)
    target_compile_options(ZenRenderLangSkeletonTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangFrontendTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangCompositionTests PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ZenRenderLangSkeletonTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangFrontendTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangCompositionTests PRIVATE -Wall -Wextra)
endif()

add_test(NAME ZenRenderLangSkeletonTests COMMAND ZenRenderLangSkeletonTests)
set_tests_properties(ZenRenderLangSkeletonTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangFrontendTests COMMAND ZenRenderLangFrontendTests)
set_tests_properties(ZenRenderLangFrontendTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangCompositionTests COMMAND ZenRenderLangCompositionTests)
set_tests_properties(ZenRenderLangCompositionTests PROPERTIES LABELS unit)

if(TARGET zrlc)
    add_test(NAME ZenRenderLangCliVersion COMMAND zrlc --version)
    set_tests_properties(ZenRenderLangCliVersion PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "zrlc 0\\.2\\.0 \\(ZenRender 0\\.2\\)")

    add_test(NAME ZenRenderLangCliHelp COMMAND zrlc --help)
    set_tests_properties(ZenRenderLangCliHelp PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "zrlc check \\[--syntax-only \\| --binary\\]")

    add_test(NAME ZenRenderLangCliCheckSpec01 COMMAND zrlc check --profile minimal "${CMAKE_SOURCE_DIR}/Examples/Spec/01_gate_with_bypass.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec01 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "full check passed")

    add_test(NAME ZenRenderLangCliInspectSpec01 COMMAND zrlc inspect --profile minimal "${CMAKE_SOURCE_DIR}/Examples/Spec/01_gate_with_bypass.zrl")
    set_tests_properties(ZenRenderLangCliInspectSpec01 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "Kind: Feature Graph")

    add_test(NAME ZenRenderLangCliCheckSpec02 COMMAND zrlc check --syntax-only "${CMAKE_SOURCE_DIR}/Examples/Spec/02_reused_subgraph.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec02 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "syntax-only check passed")

    add_test(NAME ZenRenderLangCliCheckSpec03 COMMAND zrlc check --syntax-only "${CMAKE_SOURCE_DIR}/Examples/Spec/03_typed_gi_bundle.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec03 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "syntax-only check passed")

    add_test(NAME ZenRenderLangCliCheckSpec04RejectsPassBody COMMAND zrlc check "${CMAKE_SOURCE_DIR}/Examples/Spec/04_two_pass_effect.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec04RejectsPassBody PROPERTIES
        LABELS unit
        WILL_FAIL TRUE)
endif()

if(ZRL_BUILD_STOCK_PROFILE)
    add_executable(ZenRenderLangStockProfileTests StockProfileCheckTests.cpp)
    target_link_libraries(ZenRenderLangStockProfileTests PRIVATE ZenRenderLang::Compiler ZenRender::RenderCore)
    target_compile_definitions(ZenRenderLangStockProfileTests PRIVATE
        ZRL_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
        ZRL_TEST_TMP_DIR="${CMAKE_BINARY_DIR}/zrl_test_tmp")
    if(MSVC)
        target_compile_options(ZenRenderLangStockProfileTests PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(ZenRenderLangStockProfileTests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME ZenRenderLangStockProfileTests COMMAND ZenRenderLangStockProfileTests)
    set_tests_properties(ZenRenderLangStockProfileTests PROPERTIES LABELS unit)

    if(TARGET zrlc)
        add_test(NAME ZenRenderLangCliCheckStockFlat
            COMMAND zrlc check --profile stock "${CMAKE_SOURCE_DIR}/Examples/Stock/StockScene.zrl")
        set_tests_properties(ZenRenderLangCliCheckStockFlat PROPERTIES
            LABELS unit
            PASS_REGULAR_EXPRESSION "full check passed for pipeline 'StockScene' with profile 'stock'")

        add_test(NAME ZenRenderLangCliCheckStockGroupedGI
            COMMAND zrlc check --profile stock "${CMAKE_SOURCE_DIR}/Examples/Stock/StockSceneGroupedGI.zrl")
        set_tests_properties(ZenRenderLangCliCheckStockGroupedGI PROPERTIES
            LABELS unit
            PASS_REGULAR_EXPRESSION "full check passed for pipeline 'StockSceneGroupedGI' with profile 'stock'")

        add_test(NAME ZenRenderLangCliInspectStockGroupedGI
            COMMAND zrlc inspect --profile stock "${CMAKE_SOURCE_DIR}/Examples/Stock/StockSceneGroupedGI.zrl")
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
        ZRL_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
        ZRL_TEST_TMP_DIR="${CMAKE_BINARY_DIR}/zrl_test_tmp")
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

    if(ZRL_BUILD_STOCK_PROFILE)
        add_executable(ZenRenderLangStockSceneGpuTests StockSceneGpuTests.cpp)
        target_link_libraries(ZenRenderLangStockSceneGpuTests PRIVATE ZenRenderLang::Compiler ZenRender::RenderCore ZenRHI::Vulkan)
        set(zrl_stock_shaders "${CMAKE_CURRENT_BINARY_DIR}/SpvShaders")
        zen_render_compile_shaders(ZenRenderLangStockShaders "${zrl_stock_shaders}")
        add_dependencies(ZenRenderLangStockSceneGpuTests ZenRenderLangStockShaders)
        target_compile_definitions(ZenRenderLangStockSceneGpuTests PRIVATE
            ZRL_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
            ZRL_TEST_TMP_DIR="${CMAKE_BINARY_DIR}/zrl_test_tmp"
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

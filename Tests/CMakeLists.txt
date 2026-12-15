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

if(MSVC)
    target_compile_options(ZenRenderLangSkeletonTests PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(ZenRenderLangFrontendTests PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ZenRenderLangSkeletonTests PRIVATE -Wall -Wextra)
    target_compile_options(ZenRenderLangFrontendTests PRIVATE -Wall -Wextra)
endif()

add_test(NAME ZenRenderLangSkeletonTests COMMAND ZenRenderLangSkeletonTests)
set_tests_properties(ZenRenderLangSkeletonTests PROPERTIES LABELS unit)

add_test(NAME ZenRenderLangFrontendTests COMMAND ZenRenderLangFrontendTests)
set_tests_properties(ZenRenderLangFrontendTests PROPERTIES LABELS unit)

if(TARGET zrlc)
    add_test(NAME ZenRenderLangCliVersion COMMAND zrlc --version)
    set_tests_properties(ZenRenderLangCliVersion PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "zrlc 0\\.2\\.0 \\(ZenRender 0\\.2\\)")

    add_test(NAME ZenRenderLangCliHelp COMMAND zrlc --help)
    set_tests_properties(ZenRenderLangCliHelp PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "zrlc check \\[--syntax-only\\]")

    add_test(NAME ZenRenderLangCliCheckSpec01 COMMAND zrlc check "${CMAKE_SOURCE_DIR}/Examples/Spec/01_gate_with_bypass.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec01 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "syntax-only check passed")

    add_test(NAME ZenRenderLangCliCheckSpec02 COMMAND zrlc check --syntax-only "${CMAKE_SOURCE_DIR}/Examples/Spec/02_reused_subgraph.zrl")
    set_tests_properties(ZenRenderLangCliCheckSpec02 PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "syntax-only check passed")

    add_test(NAME ZenRenderLangCliCheckSpec03 COMMAND zrlc check "${CMAKE_SOURCE_DIR}/Examples/Spec/03_typed_gi_bundle.zrl")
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
    if(MSVC)
        target_compile_options(ZenRenderLangStockProfileTests PRIVATE /W4 /permissive-)
    else()
        target_compile_options(ZenRenderLangStockProfileTests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME ZenRenderLangStockProfileTests COMMAND ZenRenderLangStockProfileTests)
    set_tests_properties(ZenRenderLangStockProfileTests PROPERTIES LABELS unit)
endif()

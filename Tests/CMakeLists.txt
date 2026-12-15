add_executable(ZenRenderLangSkeletonTests CompilerSkeletonTests.cpp)
target_link_libraries(ZenRenderLangSkeletonTests PRIVATE ZenRenderLang::Compiler)

if(MSVC)
    target_compile_options(ZenRenderLangSkeletonTests PRIVATE /W4 /permissive-)
else()
    target_compile_options(ZenRenderLangSkeletonTests PRIVATE -Wall -Wextra)
endif()

add_test(NAME ZenRenderLangSkeletonTests COMMAND ZenRenderLangSkeletonTests)
set_tests_properties(ZenRenderLangSkeletonTests PROPERTIES LABELS unit)

if(TARGET zrlc)
    add_test(NAME ZenRenderLangCliVersion COMMAND zrlc --version)
    set_tests_properties(ZenRenderLangCliVersion PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "zrlc 0\\.2\\.0 \\(ZenRender 0\\.2\\)")

    add_test(NAME ZenRenderLangCliHelp COMMAND zrlc --help)
    set_tests_properties(ZenRenderLangCliHelp PROPERTIES
        LABELS unit
        PASS_REGULAR_EXPRESSION "zrlc check <file\\.zrl>")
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

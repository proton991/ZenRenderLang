cmake_minimum_required(VERSION 3.24)
project(ZenRenderLangMinimalConsumer LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
    find_package(ZenRenderLang CONFIG REQUIRED)
    include(CTest)
endif()

add_executable(ZenRenderLangMinimalConsumer Main.cpp)
target_link_libraries(ZenRenderLangMinimalConsumer PRIVATE ZenRenderLang::Compiler)

if(MSVC)
    target_compile_options(ZenRenderLangMinimalConsumer PRIVATE /W4 /permissive-)
else()
    target_compile_options(ZenRenderLangMinimalConsumer PRIVATE -Wall -Wextra)
endif()

if(ZRL_BUILD_TESTS OR BUILD_TESTING)
    add_test(NAME ZenRenderLangMinimalConsumer COMMAND ZenRenderLangMinimalConsumer)
    set_tests_properties(ZenRenderLangMinimalConsumer PROPERTIES LABELS unit)
endif()

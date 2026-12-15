cmake_minimum_required(VERSION 3.24)
project(ZenRenderLang VERSION 0.2.0 LANGUAGES C CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(ZRL_ZEN_RELEASE "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")

option(ZRL_BUILD_CLI "Build the zrlc command-line compiler driver" ON)
option(ZRL_BUILD_TESTS "Build ZenRenderLang tests" ${PROJECT_IS_TOP_LEVEL})
option(ZRL_BUILD_EXAMPLES "Build ZenRenderLang examples" ${PROJECT_IS_TOP_LEVEL})
option(ZRL_BUILD_STOCK_PROFILE "Enable optional ZenRender::RenderCore validation client" OFF)
option(ZRL_BUILD_GPU_TESTS "Enable GPU test targets (active starting M2)" OFF)
option(ZRL_INSTALL "Install ZenRenderLang and its CMake package" ${PROJECT_IS_TOP_LEVEL})

set(ZEN_RENDER_SOURCE_DIR "" CACHE PATH "Path to local read-only ZenRender source checkout")
set(ZEN_RHI_SOURCE_DIR "" CACHE PATH "Path to local read-only ZenRHI source checkout")
set(ZEN_FOUNDATION_SOURCE_DIR "" CACHE PATH "Path to local read-only ZenFoundation source checkout")
set(ZEN_EXTERNAL_DIR "" CACHE PATH "Path to local read-only third-party dependency sources")

if(NOT TARGET ZenRender::Renderer)
    if(ZEN_RENDER_SOURCE_DIR)
        include(CMake/LocalDependencies.cmake)
        zrl_register_local_externals("${ZEN_EXTERNAL_DIR}")

        set(ZENFOUNDATION_INSTALL OFF CACHE BOOL "Disable nested ZenFoundation install" FORCE)
        set(ZENFOUNDATION_BUILD_TESTS OFF CACHE BOOL "Disable nested ZenFoundation tests" FORCE)
        set(ZENRHI_INSTALL OFF CACHE BOOL "Disable nested ZenRHI install" FORCE)
        set(ZENRHI_BUILD_TESTS OFF CACHE BOOL "Disable nested ZenRHI tests" FORCE)
        set(ZENRHI_BUILD_EXAMPLES OFF CACHE BOOL "Disable nested ZenRHI examples" FORCE)
        set(ZENRENDER_INSTALL OFF CACHE BOOL "Disable nested ZenRender install" FORCE)
        set(ZENRENDER_BUILD_TESTS OFF CACHE BOOL "Disable nested ZenRender tests" FORCE)
        set(ZENRENDER_BUILD_EXAMPLES OFF CACHE BOOL "Disable nested ZenRender examples" FORCE)
        set(ZENRENDER_BUILD_RENDERER ON CACHE BOOL "Enable ZenRender::Renderer for ZenRenderLang" FORCE)

        if(ZRL_BUILD_CLI OR ZRL_BUILD_TESTS)
            set(ZENRENDER_BUILD_FEATURES ON CACHE BOOL "Enable ZenRender::Features for CLI and test host profiles" FORCE)
        endif()

        if(ZRL_BUILD_STOCK_PROFILE)
            set(ZENRENDER_BUILD_RENDERCORE ON CACHE BOOL "Enable ZenRender::RenderCore for stock validation" FORCE)
        endif()

        add_subdirectory("${ZEN_RENDER_SOURCE_DIR}" "${PROJECT_BINARY_DIR}/ZenRender" EXCLUDE_FROM_ALL)

        get_directory_property(zenrender_version DIRECTORY "${ZEN_RENDER_SOURCE_DIR}" DEFINITION PROJECT_VERSION)
        string(REGEX MATCH "^[0-9]+\\.[0-9]+" zenrender_release "${zenrender_version}")
        if(NOT zenrender_release STREQUAL ZRL_ZEN_RELEASE)
            message(FATAL_ERROR
                "ZenRenderLang ${PROJECT_VERSION} requires ZenRender ${ZRL_ZEN_RELEASE}.x, found ${zenrender_version}")
        endif()
    else()
        set(zrl_zenrender_components Renderer)
        if(ZRL_BUILD_CLI OR ZRL_BUILD_TESTS)
            list(APPEND zrl_zenrender_components Features)
        endif()
        if(ZRL_BUILD_STOCK_PROFILE)
            list(APPEND zrl_zenrender_components RenderCore)
        endif()
        find_package(ZenRender ${ZRL_ZEN_RELEASE} CONFIG REQUIRED COMPONENTS ${zrl_zenrender_components})
    endif()
endif()

if((ZRL_BUILD_CLI OR ZRL_BUILD_TESTS) AND NOT TARGET ZenRender::Features)
    message(FATAL_ERROR "ZRL_BUILD_CLI/ZRL_BUILD_TESTS require target ZenRender::Features")
endif()

if(ZRL_BUILD_STOCK_PROFILE AND NOT TARGET ZenRender::RenderCore)
    message(FATAL_ERROR "ZRL_BUILD_STOCK_PROFILE=ON requires target ZenRender::RenderCore")
endif()

get_target_property(zrl_foundation_abi ZenFoundation::Foundation INTERFACE_ZenFoundation_ABI)
if(NOT zrl_foundation_abi STREQUAL ZRL_ZEN_RELEASE)
    message(FATAL_ERROR
        "ZenRenderLang ${PROJECT_VERSION} requires ZenFoundation ${ZRL_ZEN_RELEASE}.x, found ABI ${zrl_foundation_abi}")
endif()

# Primary compiler library: strictly CPU-only, depends only on ZenRender::Renderer.
add_library(ZenRenderLangCompiler STATIC
    Source/Diagnostics.cpp
    Source/DiagnosticSink.cpp
    Source/SourceResolver.cpp
    Source/HostContracts.cpp
    Source/HistoryStorage.cpp
    Source/Lexer.cpp
    Source/Parser.cpp
    Source/ModuleLoader.cpp
    Source/SyntaxChecker.cpp
    Source/AuthoredFeatureEval.cpp
    Source/AuthoredFeatureRuntime.cpp
    Source/AuthoredFeature.cpp
    Source/PipelineLowerer.cpp
    Source/PipelineExport.cpp
    Source/Compiler.cpp
    Source/Reload.cpp)
add_library(ZenRenderLang::Compiler ALIAS ZenRenderLangCompiler)
set_target_properties(ZenRenderLangCompiler PROPERTIES
    EXPORT_NAME Compiler
    OUTPUT_NAME ZenRenderLangCompiler)
target_compile_features(ZenRenderLangCompiler PUBLIC cxx_std_20)
target_include_directories(ZenRenderLangCompiler
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/Include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Source)
target_link_libraries(ZenRenderLangCompiler PUBLIC ZenRender::Renderer)

if(MSVC)
    target_compile_options(ZenRenderLangCompiler PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ZenRenderLangCompiler PRIVATE -Wall -Wextra)
endif()

if(ZRL_BUILD_CLI OR ZRL_BUILD_TESTS)
    add_subdirectory(Tools)
endif()

if(ZRL_BUILD_EXAMPLES)
    add_subdirectory(Examples/MinimalConsumer)
    if(ZRL_BUILD_GPU_TESTS AND TARGET ZenRHI::Vulkan)
        add_subdirectory(Examples/ComputeHost)
        add_subdirectory(Examples/RasterHost)
        add_subdirectory(Examples/TemporalHost)
    endif()
endif()

if(ZRL_BUILD_TESTS)
    enable_testing()
    add_subdirectory(Tests)
endif()

if(ZRL_INSTALL)
    set(zrl_package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/ZenRenderLang")
    install(TARGETS ZenRenderLangCompiler EXPORT ZenRenderLangTargets)
    if(TARGET zrlc)
        install(TARGETS zrlc RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    endif()
    install(DIRECTORY Include/ZenRenderLang DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(FILES
        README.md
        Docs/LanguageSpec.md
        Docs/UsageGuide.md
        DESTINATION "${CMAKE_INSTALL_DOCDIR}")
    install(DIRECTORY Examples/
        DESTINATION "${CMAKE_INSTALL_DATADIR}/ZenRenderLang/examples"
        PATTERN "build" EXCLUDE
        PATTERN "build/*" EXCLUDE)
    install(EXPORT ZenRenderLangTargets
        NAMESPACE ZenRenderLang::
        DESTINATION "${zrl_package_dir}")
    configure_package_config_file(
        CMake/ZenRenderLangConfig.cmake.in
        "${CMAKE_CURRENT_BINARY_DIR}/ZenRenderLangConfig.cmake"
        INSTALL_DESTINATION "${zrl_package_dir}")
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/ZenRenderLangConfigVersion.cmake"
        COMPATIBILITY SameMinorVersion)
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/ZenRenderLangConfig.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/ZenRenderLangConfigVersion.cmake"
        DESTINATION "${zrl_package_dir}")
endif()

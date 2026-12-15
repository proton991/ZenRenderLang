# Local read-only third-party dependency wiring for offline development alongside ZenEngine.
# Never invokes FetchContent and never writes into ZEN_EXTERNAL_DIR.

function(zrl_register_local_externals external_dir)
    if(NOT external_dir OR NOT EXISTS "${external_dir}")
        return()
    endif()

    if(NOT TARGET spdlog::spdlog AND EXISTS "${external_dir}/spdlog/CMakeLists.txt")
        set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "Build spdlog examples" FORCE)
        set(SPDLOG_BUILD_EXAMPLE_HO OFF CACHE BOOL "Build header-only spdlog examples" FORCE)
        set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "Build spdlog tests" FORCE)
        set(SPDLOG_BUILD_TESTS_HO OFF CACHE BOOL "Build header-only spdlog tests" FORCE)
        set(SPDLOG_BUILD_BENCH OFF CACHE BOOL "Build spdlog benchmarks" FORCE)
        set(SPDLOG_INSTALL OFF CACHE BOOL "Install spdlog" FORCE)
        add_subdirectory("${external_dir}/spdlog" "${PROJECT_BINARY_DIR}/_deps/spdlog" EXCLUDE_FROM_ALL)
    endif()

    if(NOT TARGET spirv-reflect AND EXISTS "${external_dir}/spirv-reflect/spirv_reflect.c")
        add_library(spirv-reflect STATIC EXCLUDE_FROM_ALL "${external_dir}/spirv-reflect/spirv_reflect.c")
        target_include_directories(spirv-reflect PUBLIC "${external_dir}/spirv-reflect")
    endif()

    if((NOT TARGET volk AND EXISTS "${external_dir}/volk/volk.c")
       OR (NOT TARGET vma AND EXISTS "${external_dir}/vma/include"))
        find_package(Vulkan REQUIRED)
    endif()

    if(NOT TARGET volk AND EXISTS "${external_dir}/volk/volk.c")
        add_library(volk STATIC EXCLUDE_FROM_ALL "${external_dir}/volk/volk.c")
        set_target_properties(volk PROPERTIES POSITION_INDEPENDENT_CODE ON)
        target_include_directories(volk PUBLIC "${external_dir}/volk")
        target_link_libraries(volk PUBLIC Vulkan::Headers ${CMAKE_DL_LIBS})
        target_compile_definitions(volk PUBLIC VK_NO_PROTOTYPES)
    endif()

    if(NOT TARGET vma AND EXISTS "${external_dir}/vma/include")
        add_library(vma INTERFACE)
        target_include_directories(vma INTERFACE "${external_dir}/vma/include")
        target_link_libraries(vma INTERFACE Vulkan::Headers)
        target_compile_definitions(vma INTERFACE VK_NO_PROTOTYPES)
    endif()

    if(NOT TARGET glm::glm AND NOT TARGET glm AND EXISTS "${external_dir}/glm")
        add_library(glm INTERFACE)
        add_library(glm::glm ALIAS glm)
        target_include_directories(glm INTERFACE "${external_dir}/glm")
        target_compile_definitions(glm INTERFACE
            GLM_FORCE_SWIZZLE
            GLM_FORCE_RADIANS
            GLM_FORCE_CTOR_INIT
            GLM_ENABLE_EXPERIMENTAL)
    endif()
endfunction()

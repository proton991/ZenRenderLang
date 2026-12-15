add_library(ZenRenderLangHostProfiles STATIC
    Profiles/HostProfiles.cpp)
target_include_directories(ZenRenderLangHostProfiles
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ZenRenderLangHostProfiles
    PUBLIC
        ZenRenderLang::Compiler
    PRIVATE
        ZenRender::Features)

if(ZRL_BUILD_STOCK_PROFILE)
    target_link_libraries(ZenRenderLangHostProfiles PRIVATE ZenRender::RenderCore)
    target_compile_definitions(ZenRenderLangHostProfiles PRIVATE ZRL_HAS_STOCK_PROFILE=1)
endif()

if(MSVC)
    target_compile_options(ZenRenderLangHostProfiles PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(ZenRenderLangHostProfiles PRIVATE -Wall -Wextra)
endif()

if(ZRL_BUILD_CLI)
    add_executable(zrlc zrlc/Main.cpp)
    target_link_libraries(zrlc PRIVATE ZenRenderLang::Compiler ZenRenderLangHostProfiles)

    if(MSVC)
        target_compile_options(zrlc PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(zrlc PRIVATE -Wall -Wextra)
    endif()
endif()

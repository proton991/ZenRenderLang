add_executable(zrlc zrlc/Main.cpp)
target_link_libraries(zrlc PRIVATE ZenRenderLang::Compiler)

if(MSVC)
    target_compile_options(zrlc PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(zrlc PRIVATE -Wall -Wextra)
endif()

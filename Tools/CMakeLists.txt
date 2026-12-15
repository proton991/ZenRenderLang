add_executable(zrlc zrlc/Main.cpp)
target_link_libraries(zrlc PRIVATE ZenRenderLang::Compiler)

if(MSVC)
    target_compile_options(zrlc PRIVATE /W4 /permissive-)
else()
    target_compile_options(zrlc PRIVATE -Wall -Wextra)
endif()

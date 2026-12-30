cmake_minimum_required(VERSION 4.5)

if(APPLE AND CMAKE_CXX_COMPILER MATCHES "homebrew")
    execute_process(COMMAND brew --prefix llvm OUTPUT_VARIABLE LLVM_PREFIX OUTPUT_STRIP_TRAILING_WHITESPACE)
    set(CMAKE_CXX_STDLIB_MODULES_JSON "${LLVM_PREFIX}/lib/c++/libc++.modules.json")
    set(CMAKE_CXX_FLAGS_INIT "-stdlib=libc++ -nostdinc++ -isystem ${LLVM_PREFIX}/include/c++/v1")
    set(CMAKE_EXE_LINKER_FLAGS_INIT "-L${LLVM_PREFIX}/lib/c++ -Wl,-rpath,${LLVM_PREFIX}/lib/c++ -lc++")
endif()

project(gweshi LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_MODULE_STD 1)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(CURL REQUIRED)
find_package(Threads REQUIRED)
find_package(ftxui REQUIRED)

set(CORE_SOURCES
    src/main.cc
    src/tui.cc
    src/scanner.cc
    src/commands.cc
    src/config.cc
    src/project.cc
    src/context.cc
    src/edit.cc
)

if(APPLE)
    set(PLATFORM_SOURCES
        src/platform/macos/runtime.cc
        src/platform/macos/verify.cc
    )
else()
    message(FATAL_ERROR "Currently only macOS (Apple Silicon) is supported. Linux/Windows platform layers coming soon.")
endif()

add_executable(gweshi
    ${CORE_SOURCES}
    ${PLATFORM_SOURCES}
)

target_include_directories(gweshi PRIVATE include src)
target_link_libraries(gweshi PRIVATE
    CURL::libcurl
    Threads::Threads
    ftxui::screen
    ftxui::dom
    ftxui::component
)

cmake_minimum_required(VERSION 3.28)

if(APPLE)
    execute_process(COMMAND brew --prefix llvm OUTPUT_VARIABLE LLVM_PREFIX OUTPUT_STRIP_TRAILING_WHITESPACE)
    set(CMAKE_CXX_COMPILER "${LLVM_PREFIX}/bin/clang++")
    set(CMAKE_CXX_STDLIB_MODULES_JSON "${LLVM_PREFIX}/lib/c++/libc++.modules.json")
    set(CMAKE_CXX_FLAGS_INIT "-stdlib=libc++ -nostdinc++ -isystem ${LLVM_PREFIX}/include/c++/v1")
    set(CMAKE_EXE_LINKER_FLAGS_INIT "-L${LLVM_PREFIX}/lib/c++ -Wl,-rpath,${LLVM_PREFIX}/lib/c++ -lc++")
endif()

project(gweshi VERSION 0.5.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_MODULE_STD 1)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(CURL REQUIRED)
find_package(Threads REQUIRED)

if(APPLE)
    find_package(ftxui REQUIRED)
elseif(UNIX)
    include(FetchContent)
    FetchContent_Declare(
        ftxui
        GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI.git
        GIT_TAG v7.0.3
    )
    FetchContent_MakeAvailable(ftxui)
endif()

if(UNIX)
    set(PLATFORM_SOURCES
        src/platform/posix/runtime.cc
        src/platform/posix/verify.cc
    )
else()
    message(FATAL_ERROR "Unsupported platform. Only macOS and Linux (POSIX) are currently supported.")
endif()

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

add_executable(gweshi
    ${CORE_SOURCES}
    ${PLATFORM_SOURCES}
)

target_compile_definitions(gweshi PRIVATE GWESHI_VERSION="${PROJECT_VERSION}")

target_include_directories(gweshi PRIVATE include src)
target_link_libraries(gweshi PRIVATE
    CURL::libcurl
    Threads::Threads
    ftxui::screen
    ftxui::dom
    ftxui::component
)

install(TARGETS gweshi DESTINATION bin)

#!/usr/bin/env bash
set -euo pipefail

OS="$(uname -s)"

if [[ "$OS" == "Linux" ]]; then
    if [[ ! -f "build/build.ninja" ]]; then
        cmake -B build -G Ninja \
            -DCMAKE_CXX_COMPILER=clang++ \
            -DCMAKE_CXX_FLAGS="-stdlib=libc++" \
            -DCMAKE_EXE_LINKER_FLAGS="-stdlib=libc++ -lc++abi"
    fi
    cmake --build build
    mkdir -p "$HOME/.local/bin"
    cmake --install build --prefix "$HOME/.local"
    echo "Installed gweshi to $HOME/.local/bin/gweshi"

elif [[ "$OS" == "Darwin" ]]; then
    if [[ ! -f "build/build.ninja" ]]; then
        LLVM_CXX="$(brew --prefix llvm)/bin/clang++"
        if [[ -x "$LLVM_CXX" ]]; then
            cmake -B build -G Ninja -DCMAKE_CXX_COMPILER="$LLVM_CXX"
        else
            cmake -B build -G Ninja
        fi
    fi
    cmake --build build
    cmake --install build --prefix /usr/local
    echo "Installed gweshi to /usr/local/bin/gweshi"

else
    echo "Unsupported OS: $OS"
    exit 1
fi

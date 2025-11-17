#!/bin/bash

# MusicFy Build Script v1.2.3
# Organized project structure with proper paths

set -e  # Exit on any error

echo "Building MusicFy v1.2.3..."

echo "installing dependencies..."
sudo dnf install -y glfw-devel libcurl-devel json-c-devel gcc-c++ make


# Create build directory if it doesn't exist
mkdir -p build

# Change to build directory for compilation
cd build

# Clean previous builds
rm -f main *.o

echo "Compiling..."

# Compile with proper include paths
g++ \
    ../src/main.cpp \
    ../lib/imgui.cpp \
    ../lib/imgui_draw.cpp \
    ../lib/imgui_tables.cpp \
    ../lib/imgui_widgets.cpp \
    ../lib/imgui_impl_glfw.cpp \
    ../lib/imgui_impl_opengl3.cpp \
    -I../lib \
    -I../src \
    -lglfw \
    -lGL \
    -ldl \
    -lpthread \
    -lcurl \
    -ljson-c \
    -O2 \
    -o main

if [ $? -eq 0 ]; then
    echo "✅ Build successful!"
    echo "📁 Project structure:"
    echo "   lib/     - ImGui and external libraries"
    echo "   src/     - Source code"
    echo "   data/    - Config and data files"
    echo "   build/   - Compiled binaries"
    echo ""
    echo "🚀 Running MusicFy..."
    ./main
else
    echo "❌ Build failed!"
    exit 1
fi

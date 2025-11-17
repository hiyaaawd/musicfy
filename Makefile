# MusicFy Makefile
# Modern music player with Spotify integration

# Project info
PROJECT = musicfy
VERSION = 1.2.3

# Directories
SRCDIR = src
LIBDIR = lib
DATADIR = data
BUILDDIR = build

# Compiler settings
CXX = g++
CXXFLAGS = -std=c++17 -O2 -Wall -Wextra
INCLUDES = -I$(LIBDIR) -I$(SRCDIR)
LIBS = -lglfw -lGL -ldl -lpthread -lcurl -ljson-c

# Source files
SOURCES = $(SRCDIR)/main.cpp \
          $(LIBDIR)/imgui.cpp \
          $(LIBDIR)/imgui_draw.cpp \
          $(LIBDIR)/imgui_tables.cpp \
          $(LIBDIR)/imgui_widgets.cpp \
          $(LIBDIR)/imgui_impl_glfw.cpp \
          $(LIBDIR)/imgui_impl_opengl3.cpp

# Object files
OBJECTS = $(SOURCES:%.cpp=$(BUILDDIR)/%.o)

# Main target
TARGET = $(BUILDDIR)/$(PROJECT)

# Default target
all: $(TARGET)

# Create build directories
$(BUILDDIR):
	@echo "📁 Creating build directories..."
	@mkdir -p $(BUILDDIR)/$(SRCDIR) $(BUILDDIR)/$(LIBDIR)

# Build main executable
$(TARGET): $(BUILDDIR) $(OBJECTS)
	@echo "🔗 Linking $(PROJECT) v$(VERSION)..."
	$(CXX) $(OBJECTS) $(LIBS) -o $@
	@echo "✅ Build successful!"

# Compile source files
$(BUILDDIR)/%.o: %.cpp
	@echo "🔨 Compiling $<..."
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

# Run the application
run: $(TARGET)
	@echo "🚀 Running $(PROJECT)..."
	cd $(BUILDDIR) && ./$(PROJECT)

# Clean build files
clean:
	@echo "🧹 Cleaning build files..."
	rm -rf $(BUILDDIR)

# Install dependencies (Fedora)
deps-fedora:
	@echo "📦 Installing dependencies for Fedora..."
	sudo dnf install -y glfw-devel libcurl-devel json-c-devel
	sudo dnf install -y playerctl wmctrl xdotool pulseaudio-utils
	sudo dnf install -y mpv ffmpeg vlc

# Install Spotify (Flatpak)
spotify-flatpak:
	@echo "🎵 Installing Spotify via Flatpak..."
	flatpak install -y flathub com.spotify.Client

# Debug build
debug: CXXFLAGS += -g -DDEBUG
debug: $(TARGET)

# Release build
release: CXXFLAGS += -DNDEBUG -march=native
release: $(TARGET)

# Check project structure
check:
	@echo "📋 Project Structure Check:"
	@echo "Source files:"
	@find $(SRCDIR) -name "*.cpp" -o -name "*.h" 2>/dev/null || echo "  No source files found"
	@echo "Library files:"
	@find $(LIBDIR) -name "*.cpp" -o -name "*.h" 2>/dev/null || echo "  No library files found"
	@echo "Data files:"
	@find $(DATADIR) -type f 2>/dev/null || echo "  No data files found"

# Show help
help:
	@echo "MusicFy v$(VERSION) Build System"
	@echo ""
	@echo "Available targets:"
	@echo "  all          - Build the project (default)"
	@echo "  run          - Build and run the application"
	@echo "  clean        - Remove build files"
	@echo "  debug        - Build with debug symbols"
	@echo "  release      - Build optimized release version"
	@echo "  deps-fedora  - Install dependencies on Fedora"
	@echo "  spotify-flatpak - Install Spotify via Flatpak"
	@echo "  check        - Check project structure"
	@echo "  help         - Show this help message"

# Phony targets
.PHONY: all run clean debug release deps-fedora spotify-flatpak check help

# Default goal
.DEFAULT_GOAL := all

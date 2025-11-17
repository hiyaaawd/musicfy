# MusicFy 🎵

A modern music player with Spotify integration and local file support, built with C++ and ImGui.
<img width="758" height="834" alt="image" src="https://github.com/user-attachments/assets/0a2888d7-df1f-4164-82e5-210ab2abf570" />


## Features

✅ **Spotify Integration**
- Full track playback via invisible desktop app control
- Playlist browsing and management
- Headless Spotify launch (no window stealing focus)
- Smart fallback to preview URLs when needed

✅ **Local Music Support**
- Play local audio files (WAV, MP3, etc.)
- Custom playlist creation and management
- Automatic playlist saving/loading

✅ **Modern UI**
- Clean ImGui interface
- Real-time playback controls
- Audio status monitoring
- Token validation and management

## Project Structure

```
music/
├── src/                    # Source code
│   ├── main.cpp           # Main application
│   ├── spotify_connect.cpp # Spotify Connect API (unused)
│   └── headless_player.cpp # Headless audio player
├── lib/                   # External libraries
│   ├── imgui.*           # ImGui core
│   ├── imgui_impl_*      # ImGui implementations
│   └── im*.h             # ImGui headers
├── data/                  # Data files
│   ├── spotify_token.txt # Spotify API token
│   ├── playlists.json    # Saved playlists
│   └── imgui.ini         # UI settings
├── build/                 # Compiled binaries
│   └── main              # Executable
├── build.sh              # Build script
└── README.md             # This file
```

## Installation

### Fedora 43

```bash
# Install development dependencies
sudo dnf install glfw-devel libcurl-devel json-c-devel

# Install audio control tools
sudo dnf install playerctl wmctrl xdotool pulseaudio-utils

# Install audio players
sudo dnf install mpv ffmpeg vlc

# Install Spotify (choose one):
# Option 1: Flatpak (recommended)
flatpak install flathub com.spotify.Client

# Option 2: RPM package
sudo dnf install spotify-client

# Option 3: Snap
sudo snap install spotify
```

### Other Linux Distributions

Adjust package names for your distribution:
- Ubuntu/Debian: `apt install libglfw3-dev libcurl4-openssl-dev libjson-c-dev`
- Arch: `pacman -S glfw curl json-c`

## Setup

1. **Get Spotify Token** (required for Spotify features):
   - Go to: https://developer.spotify.com/console/get-playlists/
   - Click "Get Token"
   - Select scopes: `user-read-private`, `playlist-read-private`
   - Copy the token
   - Save to `data/spotify_token.txt`

2. **Build and Run**:
   ```bash
   ./build.sh
   ```

## Usage

### First Launch
1. The app will try to authenticate with Spotify using your token
2. If successful, it will load your playlists automatically
3. A local playlist is created for your audio files

### Playing Music

**Spotify Tracks:**
- Click any Spotify track to play via desktop app
- The app launches Spotify invisibly in the background
- Full tracks play without showing Spotify window
- Falls back to 30-second previews if app control fails

**Local Files:**
- Click "Add Local File" to add audio files
- Supports WAV, MP3, and other formats via mpv/ffplay
- Files are saved to your local playlist automatically

### Controls
- **Play/Pause**: Control current track
- **Stop**: Stop playback and reset position
- **Previous/Next**: Navigate tracks (works with Spotify app)
- **Check Audio**: Troubleshoot audio issues

### Playlists
- **Create Playlist**: Make custom playlists
- **Save Playlists**: Manually save playlist data
- **Clear Local Playlist**: Remove all local files
- Right-click custom playlists to delete them

## Troubleshooting

### Token Issues
- **401 Error**: Token expired (they last ~1 hour)
- **Solution**: Get new token from Spotify Console
- Use "Test Token" button to verify

### No Audio from Spotify
1. Click "Check Audio" button
2. Ensure system audio isn't muted: `pactl get-sink-mute @DEFAULT_SINK@`
3. Check if Spotify process is running: `pgrep spotify`
4. Verify playerctl can see Spotify: `playerctl -l`

### Spotify Window Appears
- The app automatically hides Spotify windows
- Install `wmctrl` and `xdotool` for better window management
- Windows are moved to workspace 10 by default

### Build Errors
- Ensure all development packages are installed
- Check that GLFW, curl, and json-c headers are available
- Verify compiler has access to required libraries

## Technical Details

### Audio Architecture
- **Spotify**: Controls desktop app via `playerctl`/`dbus`
- **Local Files**: Uses `mpv`/`ffplay`/`vlc` as audio backends
- **Fallback**: Preview URLs for Spotify when app control fails

### Window Management
- Spotify launched with headless flags when possible
- Multiple hiding methods: `wmctrl`, `xdotool`, workspace switching
- Periodic checks to keep windows hidden

### Data Storage
- Playlists saved as JSON in `data/playlists.json`
- Token stored in plain text (for development)
- UI settings saved by ImGui

## Version History

- **v1.2.3**: Current version with organized structure
- Added proper project organization
- Improved token handling and error messages
- Enhanced audio troubleshooting

## License

This project is for educational/personal use. Spotify integration requires compliance with Spotify's terms of service.

## Contributing

This is a personal project, but feel free to fork and modify for your own use!

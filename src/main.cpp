#include "../lib/imgui.h"
#include "../lib/imgui_impl_glfw.h"
#include "../lib/imgui_impl_opengl3.h"
#include <GLFW/glfw3.h>

// Version info
#define MUSICFY_VERSION "v.1"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <stdint.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <dirent.h>
#include <curl/curl.h>
#include <json-c/json.h>
#include <vector>
#include <string>
#include <algorithm>

// Music player with Spotify integration and local file support
// Features: Spotify login, playlists, mixed local+Spotify tracks

struct Track {
    std::string name;
    std::string artist;
    std::string album;
    std::string uri;        // Spotify URI or local file path
    std::string preview_url; // Spotify preview URL (30s)
    double duration_ms;
    bool is_local;
    bool is_spotify;
};

struct Playlist {
    std::string name;
    std::string id;
    std::vector<Track> tracks;
    bool is_local;
    bool is_custom;
};

// Global state
static pid_t audio_process_pid = 0;
static bool audio_playing = false;
static double playback_start_time = 0.0;
static double pause_position = 0.0;
static std::string spotify_access_token = "";
static std::string spotify_refresh_token = "";
static bool spotify_logged_in = false;
static std::vector<Playlist> playlists;
static int current_playlist = -1;
static int current_track = -1;
static Track current_playing_track;

// Spotify API credentials (you need to register your app at developer.spotify.com)
static const char* SPOTIFY_CLIENT_ID = "YOUR_CLIENT_ID_HERE";
static const char* SPOTIFY_CLIENT_SECRET = "YOUR_CLIENT_SECRET_HERE";
static const char* SPOTIFY_REDIRECT_URI = "http://localhost:8888/callback";

// Supported audio file extensions
static const std::vector<std::string> AUDIO_EXTENSIONS = {
    ".mp3", ".flac", ".wav", ".ogg", ".m4a", ".aac", ".wma"
};

// Custom playlist management
static char new_playlist_name[256] = "";
static bool show_create_playlist_popup = false;

// Spotify desktop app control
static pid_t spotify_app_pid = 0;
static bool spotify_app_running = false;

// HTTP response structure for curl
struct HTTPResponse {
    char* data;
    size_t size;
};

static size_t WriteCallback(void* contents, size_t size, size_t nmemb, struct HTTPResponse* response) {
    size_t realsize = size * nmemb;
    char* ptr = (char*)realloc(response->data, response->size + realsize + 1);
    if (!ptr) {
        printf("Not enough memory (realloc returned NULL)\n");
        return 0;
    }

    response->data = ptr;
    memcpy(&(response->data[response->size]), contents, realsize);
    response->size += realsize;
    response->data[response->size] = 0;

    return realsize;
}

static std::string make_spotify_request(const std::string& url, const std::string& headers = "", const std::string& post_data = "") {
    printf("SPOTIFY API: Making request to %s\n", url.c_str());
    if (!headers.empty()) printf("SPOTIFY API: Headers: %s\n", headers.c_str());
    if (!post_data.empty()) printf("SPOTIFY API: POST data: %s\n", post_data.c_str());

    CURL* curl;
    CURLcode res;
    struct HTTPResponse response;

    response.data = (char*)malloc(1);
    response.size = 0;

    curl = curl_easy_init();
    if (!curl) {
        free(response.data);
        return "";
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "musicfy/1.0");

    struct curl_slist* header_list = NULL;
    if (!headers.empty()) {
        header_list = curl_slist_append(header_list, headers.c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
    }

    if (!post_data.empty()) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_data.c_str());
    }

    res = curl_easy_perform(curl);

    if (header_list) {
        curl_slist_free_all(header_list);
    }
    curl_easy_cleanup(curl);

    std::string result = "";
    if (res == CURLE_OK && response.data) {
        result = std::string(response.data);
    }

    free(response.data);
    return result;
}

static void spotify_get_user_playlists() {
    printf("SPOTIFY: Getting user playlists...\n");
    if (!spotify_logged_in || spotify_access_token.empty()) {
        printf("SPOTIFY ERROR: Not logged in or no access token\n");
        return;
    }

    // Clear existing Spotify playlists but keep local ones
    auto it = playlists.begin();
    while (it != playlists.end()) {
        if (!it->is_local && !it->is_custom) {
            it = playlists.erase(it);
        } else {
            ++it;
        }
    }

    std::string auth_header = "Authorization: Bearer " + spotify_access_token;
    std::string url = "https://api.spotify.com/v1/me/playlists?limit=50";

    std::string response = make_spotify_request(url, auth_header);
    if (response.empty()) {
        printf("SPOTIFY ERROR: Empty response from playlists API\n");
        return;
    }

    printf("SPOTIFY: Raw response: %s\n", response.c_str());

    json_object* root = json_tokener_parse(response.c_str());
    if (!root) {
        printf("SPOTIFY ERROR: Failed to parse JSON response\n");
        return;
    }

    json_object* items_array;
    if (json_object_object_get_ex(root, "items", &items_array)) {
        int n_playlists = json_object_array_length(items_array);

        for (int i = 0; i < n_playlists; i++) {
            json_object* playlist_obj = json_object_array_get_idx(items_array, i);

            json_object* name_obj, *id_obj, *tracks_obj;
            if (json_object_object_get_ex(playlist_obj, "name", &name_obj) &&
                json_object_object_get_ex(playlist_obj, "id", &id_obj)) {

                Playlist playlist;
                playlist.name = json_object_get_string(name_obj);
                playlist.id = json_object_get_string(id_obj);
                playlist.is_local = false;
                playlist.is_custom = false;

                // Get track count
                if (json_object_object_get_ex(playlist_obj, "tracks", &tracks_obj)) {
                    json_object* total_obj;
                    if (json_object_object_get_ex(tracks_obj, "total", &total_obj)) {
                        int track_count = json_object_get_int(total_obj);
                        printf("SPOTIFY: Playlist '%s' has %d tracks\n", playlist.name.c_str(), track_count);
                    }
                }

                playlists.push_back(playlist);
            }
        }
        printf("SPOTIFY: Loaded %d Spotify playlists\n", n_playlists);
    } else {
        // Check for error in response
        json_object* error_obj;
        if (json_object_object_get_ex(root, "error", &error_obj)) {
            json_object* message_obj;
            if (json_object_object_get_ex(error_obj, "message", &message_obj)) {
                printf("SPOTIFY ERROR: %s\n", json_object_get_string(message_obj));
            }
        }
    }

    json_object_put(root);
}

static void spotify_get_playlist_tracks(const std::string& playlist_id, Playlist& playlist) {
    if (!spotify_logged_in || spotify_access_token.empty()) return;

    std::string auth_header = "Authorization: Bearer " + spotify_access_token;
    std::string url = "https://api.spotify.com/v1/playlists/" + playlist_id + "/tracks?limit=50";

    std::string response = make_spotify_request(url, auth_header);
    if (response.empty()) return;

    json_object* root = json_tokener_parse(response.c_str());
    if (!root) return;

    json_object* items_array;
    if (json_object_object_get_ex(root, "items", &items_array)) {
        int n_tracks = json_object_array_length(items_array);

        for (int i = 0; i < n_tracks; i++) {
            json_object* item_obj = json_object_array_get_idx(items_array, i);
            json_object* track_obj;

            if (json_object_object_get_ex(item_obj, "track", &track_obj)) {
                json_object* name_obj, *uri_obj, *duration_obj, *preview_obj;

                if (json_object_object_get_ex(track_obj, "name", &name_obj) &&
                    json_object_object_get_ex(track_obj, "uri", &uri_obj) &&
                    json_object_object_get_ex(track_obj, "duration_ms", &duration_obj)) {

                    Track track;
                    track.name = json_object_get_string(name_obj);
                    track.uri = json_object_get_string(uri_obj);
                    track.duration_ms = json_object_get_double(duration_obj);
                    track.is_local = false;
                    track.is_spotify = true;

                    // Get artist info
                    json_object* artists_array;
                    if (json_object_object_get_ex(track_obj, "artists", &artists_array) &&
                        json_object_array_length(artists_array) > 0) {
                        json_object* first_artist = json_object_array_get_idx(artists_array, 0);
                        json_object* artist_name;
                        if (json_object_object_get_ex(first_artist, "name", &artist_name)) {
                            track.artist = json_object_get_string(artist_name);
                        }
                    }

                    // Get album info
                    json_object* album_obj;
                    if (json_object_object_get_ex(track_obj, "album", &album_obj)) {
                        json_object* album_name;
                        if (json_object_object_get_ex(album_obj, "name", &album_name)) {
                            track.album = json_object_get_string(album_name);
                        }
                    }

                    // Get preview URL if available
                    if (json_object_object_get_ex(track_obj, "preview_url", &preview_obj) &&
                        !json_object_is_type(preview_obj, json_type_null)) {
                        track.preview_url = json_object_get_string(preview_obj);
                        printf("DEBUG: Found preview URL for %s: %s\n", track.name.c_str(), track.preview_url.c_str());
                    } else {
                        printf("DEBUG: No preview URL for %s by %s\n", track.name.c_str(), track.artist.c_str());
                    }

                    playlist.tracks.push_back(track);
                }
            }
        }
    }

    json_object_put(root);
}

static bool spotify_authenticate() {
    printf("SPOTIFY AUTH: Attempting to authenticate...\n");
    
    FILE* token_file = fopen("../data/spotify_token.txt", "r");
    if (token_file) {
        printf("SPOTIFY AUTH: Found token file\n");
        char token[512];
        if (fgets(token, sizeof(token), token_file)) {
            // Remove newline
            token[strcspn(token, "\n")] = 0;
            spotify_access_token = token;
            
            // Test the token by making a simple API call
            std::string auth_header = "Authorization: Bearer " + spotify_access_token;
            std::string response = make_spotify_request("https://api.spotify.com/v1/me", auth_header);
            
            if (!response.empty()) {
                json_object* root = json_tokener_parse(response.c_str());
                if (root) {
                    json_object* error_obj;
                    if (!json_object_object_get_ex(root, "error", &error_obj)) {
                        // No error, token is valid
                        spotify_logged_in = true;
                        printf("SPOTIFY AUTH: Token validated successfully\n");
                        json_object_put(root);
                        fclose(token_file);
                        return true;
                    }
                    json_object_put(root);
                }
            }
            printf("SPOTIFY AUTH: Token invalid or expired\n");
        }
        fclose(token_file);
    }

    printf("SPOTIFY AUTH: No valid token found\n");
    return false;
}

// Forward declaration for recursive folder scanning
static void scan_folder_recursive(const std::string& folder_path, int playlist_idx, int& files_added);

static void spotify_save_token(const std::string& token) {
    FILE* token_file = fopen("../data/spotify_token.txt", "w");
    if (token_file) {
        fprintf(token_file, "%s\n", token.c_str());
        fclose(token_file);
        printf("SPOTIFY: Token saved to file\n");
    }
}

// Test if current token is still valid
static bool test_spotify_token() {
    if (!spotify_logged_in || spotify_access_token.empty()) return false;

    printf("SPOTIFY AUTH: Testing token validity...\n");
    std::string auth_header = "Authorization: Bearer " + spotify_access_token;
    std::string url = "https://api.spotify.com/v1/me";

    std::string response = make_spotify_request(url, auth_header);
    if (response.empty()) {
        printf("SPOTIFY AUTH: Token test failed\n");
        spotify_logged_in = false;
        return false;
    }

    printf("SPOTIFY AUTH: Token is valid\n");
    return true;
}

// Keep Spotify hidden if window appears
static void keep_spotify_hidden() {
    if (!spotify_app_running) return;

    // Hide Spotify windows using various methods
    system("wmctrl -c 'Spotify' 2>/dev/null || true");
    system("wmctrl -c 'spotify' 2>/dev/null || true");
    system("xdotool search --name 'Spotify' windowminimize 2>/dev/null || true");
    system("xdotool search --class 'spotify' windowminimize 2>/dev/null || true");

    // Alternative: move windows to workspace 10 (usually unused)
    system("wmctrl -r 'Spotify' -t 10 2>/dev/null || true");
    system("wmctrl -r 'spotify' -t 10 2>/dev/null || true");
}

// Check Spotify audio status and fix common issues
static void check_spotify_audio_status() {
    if (!spotify_app_running) return;

    printf("AUDIO CHECK: Checking Spotify audio status...\n");

    // Check if Spotify is actually playing
    int result = system("playerctl -p spotify status 2>/dev/null | grep -q Playing");
    if (result != 0) {
        printf("AUDIO CHECK: Spotify not playing, trying to resume...\n");
        // Will call spotify_control_playback_via_app after it's defined
        system("playerctl -p spotify play 2>/dev/null || true");
        sleep(1);
    }

    // Check and set volume
    system("playerctl -p spotify volume 0.8 2>/dev/null || true");

    // Check system volume isn't muted
    result = system("pactl get-sink-mute @DEFAULT_SINK@ | grep -q 'Mute: yes'");
    if (result == 0) {
        printf("AUDIO CHECK: System audio is muted, unmuting...\n");
        system("pactl set-sink-mute @DEFAULT_SINK@ 0");
    }

    // Ensure Spotify audio isn't muted
    system("pactl list sink-inputs | grep -A 10 -i spotify | grep -q 'Mute: yes' && pactl set-sink-input-mute $(pactl list short sink-inputs | grep -i spotify | cut -f1) 0 2>/dev/null || true");

    printf("AUDIO CHECK: Audio status check complete\n");
}

// Launch Spotify desktop app if not running
static bool launch_spotify_app() {
    printf("SPOTIFY APP: Checking if Spotify is running...\n");

    // Check if Spotify is already running
    int result = system("pgrep spotify > /dev/null 2>&1");
    if (result == 0) {
        printf("SPOTIFY APP: Spotify is already running\n");
        spotify_app_running = true;
        return true;
    }

    printf("SPOTIFY APP: Launching Spotify desktop app invisibly...\n");

    // First, try to launch Spotify headlessly
    pid_t pid = fork();
    if (pid == 0) {
        // Child process - launch Spotify completely headless
        freopen("/dev/null", "r", stdin);
        freopen("/dev/null", "w", stdout);
        freopen("/dev/null", "w", stderr);

        // Try flatpak with no GUI
        execl("/bin/sh", "sh", "-c",
              "DISPLAY= flatpak run com.spotify.Client --no-zygote &", (char*)NULL);

        // Try snap without GUI
        execl("/bin/sh", "sh", "-c",
              "DISPLAY= snap run spotify &", (char*)NULL);

        // Try system package without GUI
        execl("/bin/sh", "sh", "-c",
              "DISPLAY= spotify --no-zygote &", (char*)NULL);

        exit(1);
    } else if (pid > 0) {
        spotify_app_pid = pid;
        printf("SPOTIFY APP: Launched headless Spotify process PID %d\n", (int)pid);

        // Wait longer for headless startup
        sleep(5);

        // Check if Spotify daemon is running
        result = system("pgrep -f spotify > /dev/null 2>&1");
        if (result == 0) {
            spotify_app_running = true;
            printf("SPOTIFY APP: Spotify daemon successfully started\n");

            // Hide any windows that might have appeared
            keep_spotify_hidden();

            return true;
        } else {
            printf("SPOTIFY APP: Trying normal launch with window hiding...\n");

            // Fallback: launch normally but immediately hide
            pid_t pid2 = fork();
            if (pid2 == 0) {
                freopen("/dev/null", "r", stdin);
                freopen("/dev/null", "w", stdout);
                freopen("/dev/null", "w", stderr);

                // Normal launch
                execlp("spotify", "spotify", (char*)NULL);
                execl("/usr/bin/flatpak", "flatpak", "run", "com.spotify.Client", (char*)NULL);
                execl("/usr/bin/snap", "snap", "run", "spotify", (char*)NULL);
                exit(1);
            }

            if (pid2 > 0) {
                // Wait a moment then hide the window
                sleep(2);
                keep_spotify_hidden();

                result = system("pgrep -f spotify > /dev/null 2>&1");
                if (result == 0) {
                    spotify_app_running = true;
                    printf("SPOTIFY APP: Spotify started and hidden\n");
                    return true;
                }
            }

            printf("SPOTIFY APP: All launch methods failed\n");
            return false;
        }
    } else {
        printf("SPOTIFY APP: Failed to fork process\n");
        return false;
    }
}

// Control Spotify desktop app using playerctl/dbus
static bool spotify_play_track_via_app(const Track& track) {
    printf("SPOTIFY APP: Playing track via desktop app: %s - %s\n", track.artist.c_str(), track.name.c_str());

    if (!spotify_app_running && !launch_spotify_app()) {
        printf("SPOTIFY APP: Cannot play - Spotify app not available\n");
        return false;
    }

    // Create a search command to find and play the track
    std::string search_query = track.artist + " " + track.name;

    // Escape quotes and special characters
    std::string escaped_query;
    for (char c : search_query) {
        if (c == '"' || c == '\'' || c == '\\') {
            escaped_query += "\\";
        }
        escaped_query += c;
    }

    printf("SPOTIFY APP: Searching for: %s\n", escaped_query.c_str());

    // Use spotify:search: URI to search and play
    std::string spotify_uri = "spotify:search:" + escaped_query;

    // Hide any windows before playing
    keep_spotify_hidden();

    // Try different methods to control Spotify
    char command[1024];

    // Method 1: Try playerctl (most reliable)
    snprintf(command, sizeof(command), "playerctl -p spotify open \"%s\" 2>/dev/null", spotify_uri.c_str());
    int result = system(command);
    if (result == 0) {
        printf("SPOTIFY APP: Successfully opened track via playerctl\n");
        keep_spotify_hidden(); // Hide window after starting playback
        return true;
    }

    // Method 2: Try dbus directly
    snprintf(command, sizeof(command),
             "dbus-send --session --type=method_call --dest=org.mpris.MediaPlayer2.spotify "
             "/org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player.OpenUri string:\"%s\" 2>/dev/null",
             spotify_uri.c_str());
    result = system(command);
    if (result == 0) {
        printf("SPOTIFY APP: Successfully opened track via dbus\n");
        keep_spotify_hidden(); // Hide window after starting playback
        return true;
    }

    // Method 3: Try xdg-open with spotify: URI
    snprintf(command, sizeof(command), "xdg-open \"%s\" 2>/dev/null", spotify_uri.c_str());
    result = system(command);
    if (result == 0) {
        printf("SPOTIFY APP: Successfully opened track via xdg-open\n");
        keep_spotify_hidden(); // Hide window after starting playback

        // Check audio status and ensure it's playing
        sleep(2);
        check_spotify_audio_status();
        return true;
    }

    printf("SPOTIFY APP: All control methods failed\n");
    return false;
}

// Control Spotify playback
static bool spotify_control_playback_via_app(const char* action) {
    if (!spotify_app_running) {
        printf("SPOTIFY APP: Cannot control - app not running\n");
        return false;
    }

    char command[256];

    // Try playerctl first
    snprintf(command, sizeof(command), "playerctl -p spotify %s 2>/dev/null", action);
    int result = system(command);
    if (result == 0) {
        printf("SPOTIFY APP: Successfully executed %s via playerctl\n", action);
        return true;
    }

    // Try dbus as fallback
    const char* dbus_method;
    if (strcmp(action, "play") == 0) {
        dbus_method = "Play";
    } else if (strcmp(action, "pause") == 0) {
        dbus_method = "Pause";
    } else if (strcmp(action, "stop") == 0) {
        dbus_method = "Stop";
    } else if (strcmp(action, "next") == 0) {
        dbus_method = "Next";
    } else if (strcmp(action, "previous") == 0) {
        dbus_method = "Previous";
    } else {
        return false;
    }

    snprintf(command, sizeof(command),
             "dbus-send --session --type=method_call --dest=org.mpris.MediaPlayer2.spotify "
             "/org/mpris/MediaPlayer2 org.mpris.MediaPlayer2.Player.%s 2>/dev/null",
             dbus_method);
    result = system(command);
    if (result == 0) {
        printf("SPOTIFY APP: Successfully executed %s via dbus\n", action);
        return true;
    }

    printf("SPOTIFY APP: Failed to execute %s\n", action);
    return false;
}

// Forward declarations
static void save_all_playlists();

// Audio playback functions (same as before but adapted for Track objects)
static double get_audio_duration_ffprobe(const char* path) {
    if (!path) return 0.0;

    char cmd[2048];
    snprintf(cmd, sizeof(cmd),
             "ffprobe -v quiet -show_entries format=duration -of csv=p=0 \"%s\" 2>/dev/null",
             path);

    FILE* pipe = popen(cmd, "r");
    if (!pipe) return 0.0;

    char buffer[64];
    double duration = 0.0;
    if (fgets(buffer, sizeof(buffer), pipe)) {
        duration = atof(buffer);
    }

    pclose(pipe);
    return duration;
}

static double get_wav_duration_seconds(const char* path) {
    if (!path) return 0.0;
    FILE* f = fopen(path, "rb");
    if (!f) return 0.0;

    char riff[4];
    if (fread(riff, 1, 4, f) != 4) { fclose(f); return 0.0; }
    if (memcmp(riff, "RIFF", 4) != 0) { fclose(f); return 0.0; }

    if (fseek(f, 4, SEEK_CUR) != 0) { fclose(f); return 0.0; }

    char wave[4];
    if (fread(wave, 1, 4, f) != 4) { fclose(f); return 0.0; }
    if (memcmp(wave, "WAVE", 4) != 0) { fclose(f); return 0.0; }

    uint16_t audio_format = 0;
    uint16_t num_channels = 0;
    uint32_t sample_rate = 0;
    uint16_t bits_per_sample = 0;
    uint32_t data_bytes = 0;

    while (!feof(f)) {
        char chunk_id[4];
        uint32_t chunk_size = 0;
        if (fread(chunk_id, 1, 4, f) != 4) break;
        if (fread(&chunk_size, 4, 1, f) != 1) break;

        if (memcmp(chunk_id, "fmt ", 4) == 0) {
            if (fread(&audio_format, 2, 1, f) != 1) break;
            if (fread(&num_channels, 2, 1, f) != 1) break;
            if (fread(&sample_rate, 4, 1, f) != 1) break;
            if (fseek(f, 6, SEEK_CUR) != 0) break;
            if (fread(&bits_per_sample, 2, 1, f) != 1) break;
            long remain = (long)chunk_size - 16;
            if (remain > 0) fseek(f, remain, SEEK_CUR);
        } else if (memcmp(chunk_id, "data", 4) == 0) {
            data_bytes = chunk_size;
            break;
        } else {
            if (fseek(f, chunk_size, SEEK_CUR) != 0) break;
        }
    }

    fclose(f);

    if (sample_rate == 0 || bits_per_sample == 0 || num_channels == 0 || data_bytes == 0) return 0.0;

    double bytes_per_sample = (bits_per_sample / 8.0) * num_channels;
    double duration = (double)data_bytes / (sample_rate * bytes_per_sample);
    return duration;
}

static double get_audio_duration(const char* path) {
    if (!path) return 0.0;

    const char* ext = strrchr(path, '.');
    if (ext && strcasecmp(ext, ".wav") == 0) {
        double wav_duration = get_wav_duration_seconds(path);
        if (wav_duration > 0.0) return wav_duration;
    }

    return get_audio_duration_ffprobe(path);
}

static void stop_audio() {
    printf("PLAYBACK: Stopping audio\n");

    // Stop Spotify app if current track is Spotify
    if (current_playing_track.is_spotify && spotify_app_running) {
        printf("PLAYBACK: Stopping Spotify via app control\n");
        // Try stop first, fall back to pause
        if (!spotify_control_playback_via_app("stop")) {
            spotify_control_playback_via_app("pause");
        }
    }

    // Stop any audio processes
    if (audio_process_pid > 0) {
        printf("PLAYBACK: Killing audio process PID %d\n", (int)audio_process_pid);
        kill(audio_process_pid, SIGTERM);
        usleep(100000);

        if (waitpid(audio_process_pid, NULL, WNOHANG) == 0) {
            kill(audio_process_pid, SIGKILL);
            waitpid(audio_process_pid, NULL, 0);
        }

        audio_process_pid = 0;
    }

    audio_playing = false;
    pause_position = 0.0;

    // Clear current playing track
    current_playing_track = Track{};
}

static void start_audio(const Track& track) {
    stop_audio();

    printf("PLAYBACK: Starting track: %s - %s\n", track.artist.c_str(), track.name.c_str());

    // For Spotify tracks, try to use desktop app first
    if (track.is_spotify) {
        printf("PLAYBACK: Spotify track detected\n");

        // Try to play via Spotify desktop app
        if (spotify_play_track_via_app(track)) {
            printf("PLAYBACK: Successfully started via Spotify desktop app\n");
            current_playing_track = track;
            audio_playing = true;
            playback_start_time = glfwGetTime();
            pause_position = 0.0;

            // Ensure audio is actually playing
            sleep(2);
            check_spotify_audio_status();
            return;
        }

        // Fall back to preview URL if desktop app fails
        if (!track.preview_url.empty()) {
            printf("PLAYBACK: Falling back to preview URL: %s\n", track.preview_url.c_str());
        } else {
            printf("PLAYBACK ERROR: No desktop app control and no preview URL available\n");
            return;
        }
    }

    const char* filepath;
    if (track.is_spotify && !track.preview_url.empty()) {
        filepath = track.preview_url.c_str();
        printf("PLAYBACK: Using Spotify preview URL: %s\n", filepath);
    } else if (track.is_local) {
        filepath = track.uri.c_str();

        struct stat st;
        if (stat(filepath, &st) != 0) {
            printf("PLAYBACK ERROR: Local file not found: %s\n", filepath);
            return; // File doesn't exist
        }
        printf("PLAYBACK: Using local file: %s\n", filepath);
    } else {
        if (track.is_spotify) {
            printf("PLAYBACK ERROR: Spotify track has no preview URL: %s - %s\n", track.artist.c_str(), track.name.c_str());
        }
        printf("PLAYBACK ERROR: No playable source found\n");
        return; // No playable URL
    }

    printf("PLAYBACK: Forking process to play: %s\n", filepath);

    pid_t pid = fork();
    if (pid == 0) {
        freopen("/dev/null", "r", stdin);
        freopen("/dev/null", "w", stdout);
        freopen("/dev/null", "w", stderr);

        // For Fedora, try audio players in order of preference

        // Try mpv first (most likely to work with URLs)
        printf("PLAYBACK CHILD: Trying mpv with: %s\n", filepath);
        execlp("mpv", "mpv",
               "--no-video",
               "--no-terminal",
               "--really-quiet",
               "--audio-display=no",
               "--vo=null",
               filepath, (char*)NULL);

        printf("PLAYBACK CHILD: mpv failed, trying ffplay\n");
        printf("PLAYBACK CHILD: Trying ffplay\n");
        execlp("ffplay", "ffplay",
               "-nodisp",
               "-autoexit",
               "-loglevel", "quiet",
               filepath, (char*)NULL);

        printf("PLAYBACK CHILD: Trying vlc\n");
        execlp("vlc", "vlc", "--intf", "dummy", "--play-and-exit", filepath, (char*)NULL);

        if (track.is_local) {
            const char* ext = strrchr(filepath, '.');
            if (ext && strcasecmp(ext, ".wav") == 0) {
                printf("PLAYBACK CHILD: Trying aplay for WAV\n");
                execlp("aplay", "aplay", "-q", filepath, (char*)NULL);
            }
        }

        printf("PLAYBACK CHILD: All players failed - check if mpv/ffplay installed\n");
        exit(1);
    } else if (pid > 0) {
        printf("PLAYBACK: Successfully forked process PID %d\n", (int)pid);
        audio_process_pid = pid;
        audio_playing = true;
        playback_start_time = glfwGetTime();
        pause_position = 0.0;
        current_playing_track = track;
    } else {
        printf("PLAYBACK ERROR: Failed to fork process\n");
    }
}

static void pause_audio() {
    printf("PLAYBACK: Pausing audio\n");

    // If current track is Spotify and app is running, use app control
    if (current_playing_track.is_spotify && spotify_app_running) {
        spotify_control_playback_via_app("pause");
    } else if (audio_process_pid > 0 && audio_playing) {
        printf("PLAYBACK: Sending SIGSTOP to process PID %d\n", (int)audio_process_pid);
        kill(audio_process_pid, SIGSTOP);
        pause_position = glfwGetTime() - playback_start_time;
    }
    audio_playing = false;
}

static void resume_audio() {
    printf("PLAYBACK: Resuming audio\n");

    // If current track is Spotify and app is running, use app control
    if (current_playing_track.is_spotify && spotify_app_running) {
        spotify_control_playback_via_app("play");
    } else if (audio_process_pid > 0 && !audio_playing) {
        printf("PLAYBACK: Sending SIGCONT to process PID %d\n", (int)audio_process_pid);
        kill(audio_process_pid, SIGCONT);
        playback_start_time = glfwGetTime() - pause_position;
    }
    audio_playing = true;
}

static double get_current_position(double track_duration) {
    if (!audio_playing) {
        return pause_position;
    }

    double elapsed = glfwGetTime() - playback_start_time;
    if (elapsed > track_duration && track_duration > 0) {
        stop_audio();
        return track_duration;
    }
    return elapsed;
}

static void create_local_playlist() {
    Playlist local_playlist;
    local_playlist.name = "Local Files";
    local_playlist.id = "local";
    local_playlist.is_local = true;
    local_playlist.is_custom = false;
    playlists.push_back(local_playlist);
}

static void create_custom_playlist(const std::string& name) {
    printf("PLAYLIST: Creating custom playlist: %s\n", name.c_str());
    Playlist custom_playlist;
    custom_playlist.name = name;
    custom_playlist.id = "custom_" + std::to_string(playlists.size());
    custom_playlist.is_local = false;
    custom_playlist.is_custom = true;
    playlists.push_back(custom_playlist);
    save_all_playlists();
}

static void add_local_file_to_playlist(const std::string& filepath) {
    if (playlists.empty()) {
        create_local_playlist();
    }

    // Find local playlist
    int local_idx = -1;
    for (size_t i = 0; i < playlists.size(); i++) {
        if (playlists[i].is_local) {
            local_idx = i;
            break;
        }
    }

    if (local_idx == -1) {
        create_local_playlist();
        local_idx = 0;
    }

    Track track;
    track.uri = filepath;
    track.is_local = true;
    track.is_spotify = false;

    // Extract filename for display
    const char* filename = strrchr(filepath.c_str(), '/');
    if (filename) filename++; else filename = filepath.c_str();
    track.name = std::string(filename);

    // Remove extension
    size_t dot_pos = track.name.find_last_of('.');
    if (dot_pos != std::string::npos) {
        track.name = track.name.substr(0, dot_pos);
    }

    track.artist = "Unknown Artist";
    track.album = "Local File";
    track.duration_ms = get_audio_duration(filepath.c_str()) * 1000;

    playlists[local_idx].tracks.push_back(track);
    save_all_playlists();
}

// Check if file is a supported audio format
static bool is_audio_file(const std::string& filepath) {
    size_t dot_pos = filepath.find_last_of('.');
    if (dot_pos == std::string::npos) {
        return false;
    }
    
    std::string extension = filepath.substr(dot_pos);
    // Convert to lowercase
    std::transform(extension.begin(), extension.end(), extension.begin(), ::tolower);
    
    for (const auto& ext : AUDIO_EXTENSIONS) {
        if (extension == ext) {
            return true;
        }
    }
    return false;
}

// Recursively scan folder for audio files and add to playlist
static void add_local_folder_to_playlist(const std::string& folder_path) {
    printf("FOLDER SCAN: Scanning %s for audio files...\n", folder_path.c_str());
    
    if (playlists.empty()) {
        create_local_playlist();
    }

    // Find local playlist
    int local_idx = -1;
    for (size_t i = 0; i < playlists.size(); i++) {
        if (playlists[i].is_local) {
            local_idx = i;
            break;
        }
    }

    if (local_idx == -1) {
        create_local_playlist();
        local_idx = 0;
    }

    int files_added = 0;
    scan_folder_recursive(folder_path, local_idx, files_added);
    
    printf("FOLDER SCAN: Added %d audio files to local playlist\n", files_added);
    save_all_playlists();
}

// Recursive helper function to scan folders
static void scan_folder_recursive(const std::string& folder_path, int playlist_idx, int& files_added) {
    DIR* dir = opendir(folder_path.c_str());
    if (!dir) {
        printf("FOLDER SCAN ERROR: Cannot open directory %s\n", folder_path.c_str());
        return;
    }

    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr) {
        std::string name = entry->d_name;
        
        // Skip . and ..
        if (name == "." || name == "..") {
            continue;
        }
        
        std::string full_path = folder_path + "/" + name;
        
        struct stat st;
        if (stat(full_path.c_str(), &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                // Recursively scan subdirectories
                scan_folder_recursive(full_path, playlist_idx, files_added);
            } else if (S_ISREG(st.st_mode) && is_audio_file(full_path)) {
                // Check if file is already in playlist to avoid duplicates
                bool already_exists = false;
                for (const auto& track : playlists[playlist_idx].tracks) {
                    if (track.uri == full_path) {
                        already_exists = true;
                        break;
                    }
                }
                
                if (!already_exists) {
                    // Add audio file to playlist
                    Track track;
                    
                    // Extract filename without extension for track name
                    size_t last_slash = full_path.find_last_of('/');
                    size_t last_dot = full_path.find_last_of('.');
                    std::string filename = full_path.substr(last_slash + 1, last_dot - last_slash - 1);
                    
                    track.name = filename;
                    track.artist = "Unknown Artist";
                    track.album = "Unknown Album";
                    track.uri = full_path;
                    track.is_local = true;
                    track.is_spotify = false;
                    track.duration_ms = get_audio_duration(full_path.c_str()) * 1000;
                    
                    playlists[playlist_idx].tracks.push_back(track);
                    files_added++;
                    
                    printf("FOLDER SCAN: Added %s\n", full_path.c_str());
                }
            }
        }
    }
    
    closedir(dir);
}

// Save all playlists to file
static void save_all_playlists() {
    printf("PLAYLIST: Saving all playlists...\n");
    FILE* file = fopen("../data/playlists.json", "w");
    if (!file) {
        printf("PLAYLIST ERROR: Could not open playlists.json for writing\n");
        return;
    }

    fprintf(file, "{\n  \"playlists\": [\n");

    bool first_playlist = true;
    for (size_t p = 0; p < playlists.size(); p++) {
        if (playlists[p].is_local || playlists[p].is_custom) {
            if (!first_playlist) {
                fprintf(file, ",\n");
            }
            first_playlist = false;

            fprintf(file, "    {\n");
            fprintf(file, "      \"name\": \"%s\",\n", playlists[p].name.c_str());
            fprintf(file, "      \"id\": \"%s\",\n", playlists[p].id.c_str());
            fprintf(file, "      \"is_local\": %s,\n", playlists[p].is_local ? "true" : "false");
            fprintf(file, "      \"is_custom\": %s,\n", playlists[p].is_custom ? "true" : "false");
            fprintf(file, "      \"tracks\": [\n");

            for (size_t i = 0; i < playlists[p].tracks.size(); i++) {
                const Track& track = playlists[p].tracks[i];
                fprintf(file, "        {\n");
                fprintf(file, "          \"name\": \"%s\",\n", track.name.c_str());
                fprintf(file, "          \"artist\": \"%s\",\n", track.artist.c_str());
                fprintf(file, "          \"album\": \"%s\",\n", track.album.c_str());
                fprintf(file, "          \"uri\": \"%s\",\n", track.uri.c_str());
                fprintf(file, "          \"duration_ms\": %.0f,\n", track.duration_ms);
                fprintf(file, "          \"is_local\": %s,\n", track.is_local ? "true" : "false");
                fprintf(file, "          \"is_spotify\": %s\n", track.is_spotify ? "true" : "false");
                if (i < playlists[p].tracks.size() - 1) {
                    fprintf(file, "        },\n");
                } else {
                    fprintf(file, "        }\n");
                }
            }

            fprintf(file, "      ]\n");
            fprintf(file, "    }");
        }
    }

    fprintf(file, "\n  ]\n}\n");
    fclose(file);
    printf("PLAYLIST: Saved playlists to playlists.json\n");
}

// Load all playlists from file
static void load_all_playlists() {
    printf("PLAYLIST: Loading playlists...\n");
    FILE* file = fopen("../data/playlists.json", "r");
    if (!file) {
        printf("PLAYLIST: No playlists.json found, starting fresh\n");
        return;
    }

    // Read entire file
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);

    char* buffer = (char*)malloc(file_size + 1);
    if (!buffer) {
        fclose(file);
        return;
    }

    fread(buffer, 1, file_size, file);
    buffer[file_size] = 0;
    fclose(file);

    json_object* root = json_tokener_parse(buffer);
    free(buffer);

    if (!root) {
        printf("PLAYLIST ERROR: Failed to parse playlists.json\n");
        return;
    }

    json_object* playlists_array;
    if (json_object_object_get_ex(root, "playlists", &playlists_array)) {
        int n_playlists = json_object_array_length(playlists_array);
        printf("PLAYLIST: Found %d saved playlists\n", n_playlists);

        for (int p = 0; p < n_playlists; p++) {
            json_object* playlist_obj = json_object_array_get_idx(playlists_array, p);
            json_object* name_obj, *id_obj, *is_local_obj, *is_custom_obj, *tracks_array;

            if (json_object_object_get_ex(playlist_obj, "name", &name_obj) &&
                json_object_object_get_ex(playlist_obj, "id", &id_obj) &&
                json_object_object_get_ex(playlist_obj, "tracks", &tracks_array)) {

                Playlist playlist;
                playlist.name = json_object_get_string(name_obj);
                playlist.id = json_object_get_string(id_obj);

                if (json_object_object_get_ex(playlist_obj, "is_local", &is_local_obj)) {
                    playlist.is_local = json_object_get_boolean(is_local_obj);
                }

                if (json_object_object_get_ex(playlist_obj, "is_custom", &is_custom_obj)) {
                    playlist.is_custom = json_object_get_boolean(is_custom_obj);
                }

                int n_tracks = json_object_array_length(tracks_array);
                for (int i = 0; i < n_tracks; i++) {
                    json_object* track_obj = json_object_array_get_idx(tracks_array, i);
                    json_object* track_name_obj, *artist_obj, *album_obj, *uri_obj, *duration_obj;
                    json_object* track_is_local_obj, *track_is_spotify_obj;

                    if (json_object_object_get_ex(track_obj, "name", &track_name_obj) &&
                        json_object_object_get_ex(track_obj, "artist", &artist_obj) &&
                        json_object_object_get_ex(track_obj, "album", &album_obj) &&
                        json_object_object_get_ex(track_obj, "uri", &uri_obj) &&
                        json_object_object_get_ex(track_obj, "duration_ms", &duration_obj)) {

                        Track track;
                        track.name = json_object_get_string(track_name_obj);
                        track.artist = json_object_get_string(artist_obj);
                        track.album = json_object_get_string(album_obj);
                        track.uri = json_object_get_string(uri_obj);
                        track.duration_ms = json_object_get_double(duration_obj);

                        if (json_object_object_get_ex(track_obj, "is_local", &track_is_local_obj)) {
                            track.is_local = json_object_get_boolean(track_is_local_obj);
                        }

                        if (json_object_object_get_ex(track_obj, "is_spotify", &track_is_spotify_obj)) {
                            track.is_spotify = json_object_get_boolean(track_is_spotify_obj);
                        }

                        // For local files, check if they still exist
                        if (track.is_local) {
                            struct stat st;
                            if (stat(track.uri.c_str(), &st) == 0) {
                                playlist.tracks.push_back(track);
                            } else {
                                printf("PLAYLIST WARNING: Local file no longer exists: %s\n", track.uri.c_str());
                            }
                        } else {
                            playlist.tracks.push_back(track);
                        }
                    }
                }

                playlists.push_back(playlist);
                printf("PLAYLIST: Loaded playlist '%s' with %zu tracks\n", playlist.name.c_str(), playlist.tracks.size());
            }
        }
    }

    json_object_put(root);
}

int main() {
    printf("MAIN: Starting musicfy...\n");

    // Initialize curl for Spotify API
    printf("MAIN: Initializing CURL...\n");
    curl_global_init(CURL_GLOBAL_DEFAULT);

    printf("MAIN: Initializing GLFW...\n");
    if (!glfwInit()) {
        printf("MAIN ERROR: Failed to initialize GLFW\n");
        curl_global_cleanup();
        return 1;
    }

    printf("MAIN: Creating window...\n");
    GLFWwindow* window = glfwCreateWindow(900, 600, "musicfy - Spotify + Local Player", NULL, NULL);
    if (!window) {
        printf("MAIN ERROR: Failed to create window\n");
        glfwTerminate();
        curl_global_cleanup();
        return 1;
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init();

    // UI State
    static char local_file_input[1024] = "";
    static char local_folder_input[1024] = "";
    static char status_msg[512] = "Welcome to musicfy! Login to Spotify or add local files.";
    static bool show_add_file_popup = false;
    static bool show_add_folder_popup = false;
    static bool show_spotify_login_popup = false;
    static char spotify_token_input[512] = "";
    static int playlist_context_menu = -1;
    static int track_context_menu = -1;

    printf("MAIN: Starting Spotify authentication...\n");
    // Try to authenticate with Spotify on startup
    if (spotify_authenticate()) {
        printf("MAIN: Spotify authentication successful, getting playlists...\n");
        spotify_get_user_playlists();
        printf("MAIN: Found %zu playlists total\n", playlists.size());

        printf("MAIN: Spotify logged in successfully\n");

        // Check if we can launch/control Spotify app
        if (launch_spotify_app()) {
            snprintf(status_msg, sizeof(status_msg),
                     "Logged into Spotify! Found %zu playlists. Desktop app available",
                     playlists.size());
        } else {
            snprintf(status_msg, sizeof(status_msg),
                     "Logged into Spotify! Found %zu playlists. Preview mode only",
                     playlists.size());
        }

        // Count tracks with preview URLs
        int preview_count = 0;
        int total_spotify_tracks = 0;
        for (const auto& playlist : playlists) {
            for (const auto& track : playlist.tracks) {
                if (track.is_spotify) {
                    total_spotify_tracks++;
                    if (!track.preview_url.empty()) {
                        preview_count++;
                    }
                }
            }
        }
        printf("MAIN: %d/%d Spotify tracks have preview URLs\n", preview_count, total_spotify_tracks);
        printf("MAIN: Spotify desktop app available: %s\n", spotify_app_running ? "Yes" : "No");
    } else {
        printf("MAIN: Spotify authentication failed\n");
    }

    // Create initial local playlist
    create_local_playlist();

    // Load saved playlists
    load_all_playlists();

    atexit(stop_audio);

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();

        // Check if audio process is still alive
        if (audio_process_pid > 0) {
            int status;
            pid_t result = waitpid(audio_process_pid, &status, WNOHANG);
            if (result > 0) {
                audio_process_pid = 0;
                audio_playing = false;

                printf("MAIN: Audio process finished, auto-advancing...\n");
                // Auto-advance to next track in playlist
                if (current_playlist >= 0 && current_track >= 0) {
                    current_track++;
                    if (current_track < (int)playlists[current_playlist].tracks.size()) {
                        printf("MAIN: Playing next track: %d\n", current_track);
                        start_audio(playlists[current_playlist].tracks[current_track]);
                    } else {
                        printf("MAIN: Reached end of playlist\n");
                        current_track = -1;
                    }
                }
            }
        }

        // Periodically keep Spotify hidden (every few frames)
        static int frame_count = 0;
        frame_count++;
        if (spotify_app_running && frame_count % 60 == 0) {
            keep_spotify_hidden();
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        // Main window
        ImGui::Begin("musicfy - Music Player");

        // Version display in top-left corner
        ImGui::Text("musicfy " MUSICFY_VERSION);
        ImGui::SameLine();
        ImGui::TextDisabled("(build ok)");

        // Token status
        if (!spotify_logged_in) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1, 0, 0, 1), "TOKEN EXPIRED!");
        }

        // Spotify section
        ImGui::Text("Spotify Integration");
        if (!spotify_logged_in) {
            if (ImGui::Button("Login to Spotify")) {
                show_spotify_login_popup = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear Spotify Token")) {
                spotify_access_token = "";
                spotify_logged_in = false;
                // Remove token file
                remove("../data/spotify_token.txt");
                snprintf(status_msg, sizeof(status_msg), "Spotify token cleared");
            }
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1, 0, 0, 1), "Not logged in - Token expired/invalid");
            ImGui::Text("Get new token from: https://developer.spotify.com/console/get-playlists/");
            if (ImGui::Button("Test Token")) {
                if (test_spotify_token()) {
                    snprintf(status_msg, sizeof(status_msg), "Token is valid!");
                } else {
                    snprintf(status_msg, sizeof(status_msg), "Token is expired - get new one from console");
                }
            }
        } else {
            ImGui::TextColored(ImVec4(0, 1, 0, 1), "Logged in to Spotify");
            ImGui::SameLine();
            if (ImGui::Button("Refresh Playlists")) {
                load_all_playlists();
                spotify_get_user_playlists();
                snprintf(status_msg, sizeof(status_msg), "Refreshed playlists!");
            }

            // Spotify app status
            if (spotify_app_running) {
                ImGui::TextColored(ImVec4(0, 1, 0, 1), "Spotify Desktop App: Connected");
                ImGui::Text("Full track playback available!");
                ImGui::SameLine();
                if (ImGui::Button("Check Audio")) {
                    check_spotify_audio_status();
                    snprintf(status_msg, sizeof(status_msg), "Checked Spotify audio status");
                }
            } else {
                ImGui::TextColored(ImVec4(1, 1, 0, 1), "Spotify Desktop App: Not detected");
                ImGui::Text("Preview mode only (30-second clips)");
                ImGui::SameLine();
                if (ImGui::Button("Launch Spotify")) {
                    if (launch_spotify_app()) {
                        snprintf(status_msg, sizeof(status_msg), "Spotify desktop app launched!");
                    } else {
                        snprintf(status_msg, sizeof(status_msg), "Failed to launch Spotify app");
                    }
                }
            }
            ImGui::Text("Install: sudo dnf install spotify-client playerctl wmctrl xdotool");
        }

        ImGui::Separator();

        // Playlists section
        ImGui::Text("Playlists (%zu)", playlists.size());

        if (ImGui::BeginChild("PlaylistList", ImVec2(300, 200), true)) {
            for (size_t i = 0; i < playlists.size(); i++) {
                bool selected = (current_playlist == (int)i);

                std::string label = playlists[i].name;
                if (playlists[i].is_local) {
                    label += " (Local)";
                } else if (playlists[i].is_custom) {
                    label += " (Custom)";
                }
                label += " (" + std::to_string(playlists[i].tracks.size()) + " tracks)";

                if (ImGui::Selectable(label.c_str(), selected)) {
                    current_playlist = i;
                    current_track = -1;

                    // Load Spotify playlist tracks if needed
                    if (!playlists[i].is_local && !playlists[i].is_custom && playlists[i].tracks.empty()) {
                        spotify_get_playlist_tracks(playlists[i].id, playlists[i]);
                        snprintf(status_msg, sizeof(status_msg), "Loaded %zu tracks from %s",
                                playlists[i].tracks.size(), playlists[i].name.c_str());
                    }
                }

                // Right-click context menu for playlists
                if (ImGui::BeginPopupContextItem()) {
                    if (playlists[i].is_custom) {
                        if (ImGui::MenuItem("Delete Playlist")) {
                            playlists.erase(playlists.begin() + i);
                            save_all_playlists();
                            if (current_playlist == (int)i) current_playlist = -1;
                            snprintf(status_msg, sizeof(status_msg), "Deleted playlist");
                        }
                    }
                    ImGui::EndPopup();
                }
            }
        }
        ImGui::EndChild();

        ImGui::SameLine();

        // Current playlist tracks
        if (ImGui::BeginChild("TrackList", ImVec2(0, 200), true)) {
            if (current_playlist >= 0 && current_playlist < (int)playlists.size()) {
                ImGui::Text("Tracks in: %s", playlists[current_playlist].name.c_str());
                ImGui::Separator();

                for (size_t i = 0; i < playlists[current_playlist].tracks.size(); i++) {
                    const Track& track = playlists[current_playlist].tracks[i];
                    bool selected = (current_track == (int)i);

                    std::string display = track.name + " - " + track.artist;
                    if (track.is_spotify && track.preview_url.empty()) {
                        display += " (No preview)";
                    } else if (track.is_spotify) {
                        display += " (30s preview)";
                    }

                    if (ImGui::Selectable(display.c_str(), selected)) {
                        current_track = i;
                        start_audio(track);
                        snprintf(status_msg, sizeof(status_msg), "Playing: %s", track.name.c_str());
                    }
                }
            } else {
                ImGui::Text("Select a playlist to view tracks");
            }
        }
        ImGui::EndChild();

        ImGui::Separator();

        // Now playing section
        ImGui::Text("Now Playing");
        if (current_track >= 0 && current_playlist >= 0 &&
            current_playlist < (int)playlists.size() &&
            current_track < (int)playlists[current_playlist].tracks.size()) {

            const Track& track = playlists[current_playlist].tracks[current_track];
            ImGui::Text("Track: %s", track.name.c_str());
            ImGui::Text("Artist: %s", track.artist.c_str());
            ImGui::Text("Album: %s", track.album.c_str());

            if (track.duration_ms > 0) {
                double track_duration = track.duration_ms / 1000.0;
                double current_pos = get_current_position(track_duration);
                float frac = (float)(current_pos / track_duration);
                if (frac > 1.0f) frac = 1.0f;

                ImGui::ProgressBar(frac, ImVec2(-1, 0), "");

                int pos_m = (int)current_pos / 60;
                int pos_s = (int)current_pos % 60;
                int dur_m = (int)track_duration / 60;
                int dur_sec = (int)track_duration % 60;

                ImGui::Text("%02d:%02d / %02d:%02d", pos_m, pos_s, dur_m, dur_sec);
            }

            // Controls
            if (!audio_playing && audio_process_pid == 0) {
                if (ImGui::Button("Play")) {
                    start_audio(track);
                }
            } else if (audio_playing) {
                if (ImGui::Button("Pause")) {
                    pause_audio();
                }
            } else {
                if (ImGui::Button("Resume")) {
                    resume_audio();
                }
            }

            ImGui::SameLine();
            if (ImGui::Button("Stop")) {
                stop_audio();
            }

            ImGui::SameLine();
            if (ImGui::Button("Previous")) {
                if (current_playing_track.is_spotify && spotify_app_running) {
                    spotify_control_playback_via_app("previous");
                } else if (current_track > 0) {
                    current_track--;
                    start_audio(playlists[current_playlist].tracks[current_track]);
                }
            }

            ImGui::SameLine();
            if (ImGui::Button("Next")) {
                if (current_playing_track.is_spotify && spotify_app_running) {
                    spotify_control_playback_via_app("next");
                } else if (current_playlist >= 0 && current_track >= 0 &&
                    current_track < (int)playlists[current_playlist].tracks.size() - 1) {
                    current_track++;
                    start_audio(playlists[current_playlist].tracks[current_track]);
                }
            }

        } else {
            ImGui::Text("No track selected");
        }

        ImGui::Separator();

        // Controls
        if (ImGui::Button("Add Local File")) {
            show_add_file_popup = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Add Local Folder")) {
            show_add_folder_popup = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Create Playlist")) {
            show_create_playlist_popup = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear Local Playlist")) {
            // Find local playlist and clear it
            for (size_t i = 0; i < playlists.size(); i++) {
                if (playlists[i].is_local) {
                    playlists[i].tracks.clear();
                    save_all_playlists();
                    snprintf(status_msg, sizeof(status_msg), "Cleared local playlist");
                    break;
                }
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Save Playlists")) {
            save_all_playlists();
            snprintf(status_msg, sizeof(status_msg), "Playlists saved!");
        }

        // Audio process status
        if (audio_process_pid > 0) {
            ImGui::TextColored(ImVec4(0, 1, 0, 1), "Audio: %s (PID %d)",
                              audio_playing ? "Playing" : "Paused", audio_process_pid);
        } else {
            ImGui::TextColored(ImVec4(0.5, 0.5, 0.5, 1), "Audio: Stopped");
        }

        // Status
        if (status_msg[0] != '\0') {
            ImGui::Separator();
            ImGui::TextWrapped("%s", status_msg);
        }

        ImGui::End();

        // Spotify login popup
        if (show_spotify_login_popup) {
            ImGui::OpenPopup("Spotify Login");
            show_spotify_login_popup = false;
        }

        if (ImGui::BeginPopupModal("Spotify Login", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("To use Spotify integration:");
            ImGui::Text("1. Go to: https://developer.spotify.com/console/get-playlists/");
            ImGui::Text("2. Click 'Get Token' and authorize your app");
            ImGui::Text("3. Copy the generated access token below");
            ImGui::Spacing();
            
            ImGui::Text("Access Token (starts with 'BQA...'):");
            ImGui::InputText("##token", spotify_token_input, sizeof(spotify_token_input));

            if (ImGui::Button("Test & Login")) {
                if (strlen(spotify_token_input) > 0) {
                    // Test the token first
                    spotify_access_token = std::string(spotify_token_input);
                    std::string auth_header = "Authorization: Bearer " + spotify_access_token;
                    std::string response = make_spotify_request("https://api.spotify.com/v1/me", auth_header);
                    
                    if (!response.empty()) {
                        json_object* root = json_tokener_parse(response.c_str());
                        if (root) {
                            json_object* error_obj;
                            if (!json_object_object_get_ex(root, "error", &error_obj)) {
                                // No error, token is valid
                                spotify_logged_in = true;
                                spotify_save_token(spotify_access_token);
                                spotify_get_user_playlists();
                                snprintf(status_msg, sizeof(status_msg), "Spotify login successful!");
                                spotify_token_input[0] = 0;
                                json_object_put(root);
                                ImGui::CloseCurrentPopup();
                            } else {
                                json_object* msg_obj;
                                if (json_object_object_get_ex(error_obj, "message", &msg_obj)) {
                                    snprintf(status_msg, sizeof(status_msg), "Spotify Error: %s", json_object_get_string(msg_obj));
                                } else {
                                    snprintf(status_msg, sizeof(status_msg), "Spotify authentication failed!");
                                }
                                spotify_logged_in = false;
                                json_object_put(root);
                            }
                        } else {
                            snprintf(status_msg, sizeof(status_msg), "Invalid response from Spotify API");
                            spotify_logged_in = false;
                        }
                    } else {
                        snprintf(status_msg, sizeof(status_msg), "Failed to connect to Spotify API");
                        spotify_logged_in = false;
                    }
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                spotify_token_input[0] = 0;
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }

        // Add local file popup
        if (show_add_file_popup) {
            ImGui::OpenPopup("Add Local File");
            show_add_file_popup = false;
        }

        if (ImGui::BeginPopupModal("Add Local File", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Enter path to audio file:");
            ImGui::InputText("##filepath", local_file_input, sizeof(local_file_input));
            
            if (ImGui::Button("Add")) {
                if (strlen(local_file_input) > 0) {
                    if (is_audio_file(std::string(local_file_input))) {
                        add_local_file_to_playlist(std::string(local_file_input));
                        snprintf(status_msg, sizeof(status_msg), "Added %s to local playlist", local_file_input);
                    } else {
                        snprintf(status_msg, sizeof(status_msg), "File is not a supported audio format!");
                    }
                    local_file_input[0] = 0;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                ImGui::CloseCurrentPopup();
            }
            
            ImGui::EndPopup();
        }

        // Add local folder popup
        if (show_add_folder_popup) {
            ImGui::OpenPopup("Add Local Folder");
            show_add_folder_popup = false;
        }

        if (ImGui::BeginPopupModal("Add Local Folder", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Enter path to folder containing music:");
            ImGui::Text("(All audio files in folder and subfolders will be added)");
            ImGui::InputText("##folderpath", local_folder_input, sizeof(local_folder_input));
            
            if (ImGui::Button("Add Folder")) {
                if (strlen(local_folder_input) > 0) {
                    struct stat st;
                    if (stat(local_folder_input, &st) == 0 && S_ISDIR(st.st_mode)) {
                        add_local_folder_to_playlist(std::string(local_folder_input));
                        snprintf(status_msg, sizeof(status_msg), "Added all audio files from folder to local playlist");
                    } else {
                        snprintf(status_msg, sizeof(status_msg), "Invalid folder path!");
                    }
                    local_folder_input[0] = 0;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                ImGui::CloseCurrentPopup();
            }
            
            ImGui::EndPopup();
        }

        // Create playlist popup
        if (show_create_playlist_popup) {
            ImGui::OpenPopup("Create Playlist");
            show_create_playlist_popup = false;
        }

        if (ImGui::BeginPopupModal("Create Playlist", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Enter playlist name:");
            ImGui::InputText("##playlistname", new_playlist_name, sizeof(new_playlist_name));

            if (ImGui::Button("Create")) {
                if (strlen(new_playlist_name) > 0) {
                    create_custom_playlist(std::string(new_playlist_name));
                    snprintf(status_msg, sizeof(status_msg), "Created playlist: %s", new_playlist_name);
                    new_playlist_name[0] = 0;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }

        ImGui::Render();
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    stop_audio();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    curl_global_cleanup();
    return 0;
}

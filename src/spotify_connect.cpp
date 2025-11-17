#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <curl/curl.h>
#include <json-c/json.h>
#include <unistd.h>

// Spotify Connect API integration for controlling Spotify playback
// This allows controlling the official Spotify app instead of just playing previews

struct SpotifyDevice {
    char id[256];
    char name[256];
    char type[64];
    bool is_active;
    bool is_private_session;
    bool is_restricted;
    int volume_percent;
};

struct SpotifyPlaybackState {
    bool is_playing;
    int progress_ms;
    int duration_ms;
    char track_name[256];
    char artist_name[256];
    char album_name[256];
    char track_uri[256];
    bool shuffle_state;
    int repeat_state; // 0 = off, 1 = context, 2 = track
};

// HTTP response structure for curl
struct HTTPResponse {
    char* data;
    size_t size;
};

static size_t write_callback(void* contents, size_t size, size_t nmemb, struct HTTPResponse* response) {
    size_t total_size = size * nmemb;
    char* ptr = (char*)realloc(response->data, response->size + total_size + 1);
    if (!ptr) return 0;
    
    response->data = ptr;
    memcpy(&(response->data[response->size]), contents, total_size);
    response->size += total_size;
    response->data[response->size] = 0;
    
    return total_size;
}

// Make authenticated request to Spotify Web API
static char* spotify_api_request(const char* url, const char* access_token, 
                                const char* method, const char* post_data) {
    CURL* curl;
    CURLcode res;
    struct HTTPResponse response;
    
    response.data = (char*)malloc(1);
    response.size = 0;
    
    curl = curl_easy_init();
    if (!curl) {
        free(response.data);
        return NULL;
    }
    
    char auth_header[512];
    snprintf(auth_header, sizeof(auth_header), "Authorization: Bearer %s", access_token);
    
    struct curl_slist* headers = NULL;
    headers = curl_slist_append(headers, auth_header);
    headers = curl_slist_append(headers, "Content-Type: application/json");
    
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "MusicFy/1.0");
    
    if (method && strcmp(method, "PUT") == 0) {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
    } else if (method && strcmp(method, "POST") == 0) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
    }
    
    if (post_data) {
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_data);
    }
    
    res = curl_easy_perform(curl);
    
    long response_code;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response_code);
    
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    
    if (res != CURLE_OK || (response_code >= 400 && response_code != 404)) {
        printf("Spotify API request failed: %s (HTTP %ld)\n", 
               curl_easy_strerror(res), response_code);
        free(response.data);
        return NULL;
    }
    
    return response.data;
}

// Get available Spotify devices
int spotify_get_devices(const char* access_token, SpotifyDevice devices[], int max_devices) {
    char* response = spotify_api_request("https://api.spotify.com/v1/me/player/devices", 
                                        access_token, "GET", NULL);
    if (!response) return 0;
    
    json_object* root = json_tokener_parse(response);
    free(response);
    if (!root) return 0;
    
    json_object* devices_array;
    if (!json_object_object_get_ex(root, "devices", &devices_array)) {
        json_object_put(root);
        return 0;
    }
    
    int device_count = 0;
    int n_devices = json_object_array_length(devices_array);
    
    for (int i = 0; i < n_devices && device_count < max_devices; i++) {
        json_object* device_obj = json_object_array_get_idx(devices_array, i);
        json_object* id_obj, *name_obj, *type_obj, *active_obj, *private_obj, *restricted_obj, *volume_obj;
        
        if (json_object_object_get_ex(device_obj, "id", &id_obj) &&
            json_object_object_get_ex(device_obj, "name", &name_obj) &&
            json_object_object_get_ex(device_obj, "type", &type_obj) &&
            json_object_object_get_ex(device_obj, "is_active", &active_obj)) {
            
            strncpy(devices[device_count].id, json_object_get_string(id_obj), sizeof(devices[device_count].id) - 1);
            strncpy(devices[device_count].name, json_object_get_string(name_obj), sizeof(devices[device_count].name) - 1);
            strncpy(devices[device_count].type, json_object_get_string(type_obj), sizeof(devices[device_count].type) - 1);
            devices[device_count].is_active = json_object_get_boolean(active_obj);
            
            if (json_object_object_get_ex(device_obj, "is_private_session", &private_obj)) {
                devices[device_count].is_private_session = json_object_get_boolean(private_obj);
            }
            
            if (json_object_object_get_ex(device_obj, "is_restricted", &restricted_obj)) {
                devices[device_count].is_restricted = json_object_get_boolean(restricted_obj);
            }
            
            if (json_object_object_get_ex(device_obj, "volume_percent", &volume_obj)) {
                devices[device_count].volume_percent = json_object_get_int(volume_obj);
            }
            
            device_count++;
        }
    }
    
    json_object_put(root);
    return device_count;
}

// Transfer playback to a specific device
bool spotify_transfer_playback(const char* access_token, const char* device_id) {
    char post_data[512];
    snprintf(post_data, sizeof(post_data), 
             "{\"device_ids\":[\"%s\"],\"play\":false}", device_id);
    
    char* response = spotify_api_request("https://api.spotify.com/v1/me/player", 
                                        access_token, "PUT", post_data);
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Play a specific track or context (playlist/album)
bool spotify_play(const char* access_token, const char* device_id, 
                 const char* context_uri, const char* track_uri, int position_ms) {
    char url[512];
    char post_data[1024] = "{";
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/play?device_id=%s", device_id);
    } else {
        strcpy(url, "https://api.spotify.com/v1/me/player/play");
    }
    
    bool has_content = false;
    
    if (context_uri && strlen(context_uri) > 0) {
        strncat(post_data, "\"context_uri\":\"", sizeof(post_data) - strlen(post_data) - 1);
        strncat(post_data, context_uri, sizeof(post_data) - strlen(post_data) - 1);
        strncat(post_data, "\"", sizeof(post_data) - strlen(post_data) - 1);
        has_content = true;
    }
    
    if (track_uri && strlen(track_uri) > 0) {
        if (has_content) strncat(post_data, ",", sizeof(post_data) - strlen(post_data) - 1);
        strncat(post_data, "\"uris\":[\"", sizeof(post_data) - strlen(post_data) - 1);
        strncat(post_data, track_uri, sizeof(post_data) - strlen(post_data) - 1);
        strncat(post_data, "\"]", sizeof(post_data) - strlen(post_data) - 1);
        has_content = true;
    }
    
    if (position_ms > 0) {
        if (has_content) strncat(post_data, ",", sizeof(post_data) - strlen(post_data) - 1);
        char pos_str[64];
        snprintf(pos_str, sizeof(pos_str), "\"position_ms\":%d", position_ms);
        strncat(post_data, pos_str, sizeof(post_data) - strlen(post_data) - 1);
    }
    
    strncat(post_data, "}", sizeof(post_data) - strlen(post_data) - 1);
    
    char* response = spotify_api_request(url, access_token, "PUT", post_data);
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Pause playback
bool spotify_pause(const char* access_token, const char* device_id) {
    char url[512];
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/pause?device_id=%s", device_id);
    } else {
        strcpy(url, "https://api.spotify.com/v1/me/player/pause");
    }
    
    char* response = spotify_api_request(url, access_token, "PUT", "");
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Resume playback
bool spotify_resume(const char* access_token, const char* device_id) {
    char url[512];
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/play?device_id=%s", device_id);
    } else {
        strcpy(url, "https://api.spotify.com/v1/me/player/play");
    }
    
    char* response = spotify_api_request(url, access_token, "PUT", "");
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Skip to next track
bool spotify_next(const char* access_token, const char* device_id) {
    char url[512];
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/next?device_id=%s", device_id);
    } else {
        strcpy(url, "https://api.spotify.com/v1/me/player/next");
    }
    
    char* response = spotify_api_request(url, access_token, "POST", "");
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Skip to previous track
bool spotify_previous(const char* access_token, const char* device_id) {
    char url[512];
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/previous?device_id=%s", device_id);
    } else {
        strcpy(url, "https://api.spotify.com/v1/me/player/previous");
    }
    
    char* response = spotify_api_request(url, access_token, "POST", "");
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Set playback volume (0-100)
bool spotify_set_volume(const char* access_token, const char* device_id, int volume) {
    char url[512];
    
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/volume?volume_percent=%d&device_id=%s", 
                 volume, device_id);
    } else {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/volume?volume_percent=%d", volume);
    }
    
    char* response = spotify_api_request(url, access_token, "PUT", "");
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Get current playback state
bool spotify_get_playback_state(const char* access_token, SpotifyPlaybackState* state) {
    char* response = spotify_api_request("https://api.spotify.com/v1/me/player", 
                                        access_token, "GET", NULL);
    if (!response) return false;
    
    json_object* root = json_tokener_parse(response);
    free(response);
    if (!root) return false;
    
    memset(state, 0, sizeof(SpotifyPlaybackState));
    
    json_object* is_playing_obj, *progress_obj, *shuffle_obj, *repeat_obj;
    
    if (json_object_object_get_ex(root, "is_playing", &is_playing_obj)) {
        state->is_playing = json_object_get_boolean(is_playing_obj);
    }
    
    if (json_object_object_get_ex(root, "progress_ms", &progress_obj)) {
        state->progress_ms = json_object_get_int(progress_obj);
    }
    
    if (json_object_object_get_ex(root, "shuffle_state", &shuffle_obj)) {
        state->shuffle_state = json_object_get_boolean(shuffle_obj);
    }
    
    if (json_object_object_get_ex(root, "repeat_state", &repeat_obj)) {
        const char* repeat_str = json_object_get_string(repeat_obj);
        if (strcmp(repeat_str, "off") == 0) state->repeat_state = 0;
        else if (strcmp(repeat_str, "context") == 0) state->repeat_state = 1;
        else if (strcmp(repeat_str, "track") == 0) state->repeat_state = 2;
    }
    
    json_object* item_obj;
    if (json_object_object_get_ex(root, "item", &item_obj)) {
        json_object* name_obj, *duration_obj, *uri_obj;
        
        if (json_object_object_get_ex(item_obj, "name", &name_obj)) {
            strncpy(state->track_name, json_object_get_string(name_obj), sizeof(state->track_name) - 1);
        }
        
        if (json_object_object_get_ex(item_obj, "duration_ms", &duration_obj)) {
            state->duration_ms = json_object_get_int(duration_obj);
        }
        
        if (json_object_object_get_ex(item_obj, "uri", &uri_obj)) {
            strncpy(state->track_uri, json_object_get_string(uri_obj), sizeof(state->track_uri) - 1);
        }
        
        // Get artist name
        json_object* artists_array;
        if (json_object_object_get_ex(item_obj, "artists", &artists_array) &&
            json_object_array_length(artists_array) > 0) {
            json_object* first_artist = json_object_array_get_idx(artists_array, 0);
            json_object* artist_name;
            if (json_object_object_get_ex(first_artist, "name", &artist_name)) {
                strncpy(state->artist_name, json_object_get_string(artist_name), sizeof(state->artist_name) - 1);
            }
        }
        
        // Get album name
        json_object* album_obj;
        if (json_object_object_get_ex(item_obj, "album", &album_obj)) {
            json_object* album_name;
            if (json_object_object_get_ex(album_obj, "name", &album_name)) {
                strncpy(state->album_name, json_object_get_string(album_name), sizeof(state->album_name) - 1);
            }
        }
    }
    
    json_object_put(root);
    return true;
}

// Seek to position in current track (position in milliseconds)
bool spotify_seek(const char* access_token, const char* device_id, int position_ms) {
    char url[512];
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/seek?position_ms=%d&device_id=%s", 
                 position_ms, device_id);
    } else {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/seek?position_ms=%d", position_ms);
    }
    
    char* response = spotify_api_request(url, access_token, "PUT", "");
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Set shuffle mode
bool spotify_set_shuffle(const char* access_token, const char* device_id, bool shuffle) {
    char url[512];
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/shuffle?state=%s&device_id=%s", 
                 shuffle ? "true" : "false", device_id);
    } else {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/shuffle?state=%s", 
                 shuffle ? "true" : "false");
    }
    
    char* response = spotify_api_request(url, access_token, "PUT", "");
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}

// Set repeat mode (0 = off, 1 = context, 2 = track)
bool spotify_set_repeat(const char* access_token, const char* device_id, int repeat_mode) {
    char url[512];
    const char* state_str;
    
    switch (repeat_mode) {
        case 0: state_str = "off"; break;
        case 1: state_str = "context"; break;
        case 2: state_str = "track"; break;
        default: state_str = "off"; break;
    }
    
    if (device_id && strlen(device_id) > 0) {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/repeat?state=%s&device_id=%s", 
                 state_str, device_id);
    } else {
        snprintf(url, sizeof(url), "https://api.spotify.com/v1/me/player/repeat?state=%s", state_str);
    }
    
    char* response = spotify_api_request(url, access_token, "PUT", "");
    
    bool success = (response != NULL);
    if (response) free(response);
    return success;
}
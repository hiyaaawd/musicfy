#include "imgui.h"
#include "imgui_impl_glfw.h" 
#include "imgui_impl_opengl3.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

// Pure headless audio player simulation - NO external app calls whatsoever
// Only parses WAV headers internally and simulates playback with progress bar

static double parse_wav_duration(const char* path) {
    if (!path) return -1.0;
    
    FILE* f = fopen(path, "rb");
    if (!f) return -1.0;

    // Read RIFF header
    char riff[4];
    if (fread(riff, 1, 4, f) != 4 || memcmp(riff, "RIFF", 4) != 0) {
        fclose(f);
        return -1.0;
    }

    // Skip chunk size
    fseek(f, 4, SEEK_CUR);

    // Read WAVE
    char wave[4];
    if (fread(wave, 1, 4, f) != 4 || memcmp(wave, "WAVE", 4) != 0) {
        fclose(f);
        return -1.0;
    }

    // Find fmt and data chunks
    unsigned int sample_rate = 0;
    unsigned short channels = 0;
    unsigned short bits_per_sample = 0;
    unsigned int data_size = 0;

    while (!feof(f)) {
        char chunk_id[4];
        unsigned int chunk_size;
        if (fread(chunk_id, 1, 4, f) != 4) break;
        if (fread(&chunk_size, 4, 1, f) != 1) break;

        if (memcmp(chunk_id, "fmt ", 4) == 0) {
            fseek(f, 2, SEEK_CUR); // skip format
            fread(&channels, 2, 1, f);
            fread(&sample_rate, 4, 1, f);
            fseek(f, 6, SEEK_CUR); // skip byte rate + block align
            fread(&bits_per_sample, 2, 1, f);
            fseek(f, chunk_size - 16, SEEK_CUR); // skip rest
        } else if (memcmp(chunk_id, "data", 4) == 0) {
            data_size = chunk_size;
            break;
        } else {
            fseek(f, chunk_size, SEEK_CUR);
        }
    }

    fclose(f);

    if (sample_rate == 0 || channels == 0 || bits_per_sample == 0 || data_size == 0) {
        return -1.0;
    }

    double bytes_per_sample = (bits_per_sample / 8.0) * channels;
    return (double)data_size / (sample_rate * bytes_per_sample);
}

static bool file_exists(const char* path) {
    if (!path || path[0] == '\0') return false;
    struct stat st;
    return (stat(path, &st) == 0);
}

static void format_time(double seconds, char* out, size_t size) {
    if (seconds < 0) {
        snprintf(out, size, "--:--");
        return;
    }
    int mins = (int)seconds / 60;
    int secs = (int)seconds % 60;
    snprintf(out, size, "%02d:%02d", mins, secs);
}

extern "C" {
    void glfwInit();
    void* glfwCreateWindow(int w, int h, const char* title, void* m1, void* m2);
    void glfwMakeContextCurrent(void* window);
    void glfwSwapInterval(int interval);
    void glfwTerminate();
    void glfwDestroyWindow(void* window);
    int glfwWindowShouldClose(void* window);
    void glfwPollEvents();
    void glfwSwapBuffers(void* window);
    void glfwGetFramebufferSize(void* window, int* w, int* h);
    double glfwGetTime();
}

// Minimal OpenGL stubs
extern "C" {
    void glViewport(int x, int y, int w, int h);
    void glClearColor(float r, float g, float b, float a);
    void glClear(unsigned int mask);
}

#define GL_COLOR_BUFFER_BIT 0x00004000

int main() {
    // Try to init - if it fails, we'll work without window
    if (!glfwInit()) {
        printf("GLFW init failed, running without window\n");
        return 1;
    }
    
    void* window = glfwCreateWindow(600, 300, "Headless Music Player", 0, 0);
    if (!window) {
        printf("Window creation failed\n");
        glfwTerminate();
        return 1;
    }
    
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    // ImGui setup
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init();

    // State
    static char input_path[1024] = "";
    static char current_file[1024] = "";
    static char status_msg[256] = "No file loaded";
    static double duration = -1.0;
    static double position = 0.0;
    static bool playing = false;
    static bool show_file_dialog = false;
    static double last_time = 0.0;

    while (!glfwWindowShouldClose(window)) {
        double current_time = glfwGetTime();
        double delta = current_time - last_time;
        last_time = current_time;

        // Update playback position
        if (playing && duration > 0) {
            position += delta;
            if (position >= duration) {
                position = duration;
                playing = false;
            }
        }

        glfwPollEvents();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        ImGui::Begin("Headless Music Player");

        // File info
        if (current_file[0] != '\0') {
            ImGui::Text("File: %s", current_file);
            if (duration > 0) {
                char dur_str[32], pos_str[32];
                format_time(duration, dur_str, sizeof(dur_str));
                format_time(position, pos_str, sizeof(pos_str));
                ImGui::Text("Duration: %s", dur_str);
                ImGui::Text("Position: %s", pos_str);
                
                // Progress bar
                float progress = duration > 0 ? (float)(position / duration) : 0.0f;
                ImGui::ProgressBar(progress, ImVec2(-1, 0));
                
                // Seek slider
                float seek_pos = (float)position;
                if (ImGui::SliderFloat("##seek", &seek_pos, 0.0f, (float)duration, "%.1fs")) {
                    position = (double)seek_pos;
                    if (position >= duration) {
                        position = duration;
                        playing = false;
                    }
                }
            }
        } else {
            ImGui::Text("No file selected");
        }

        ImGui::Separator();

        // Controls
        if (ImGui::Button("Load File")) {
            show_file_dialog = true;
        }
        ImGui::SameLine();

        if (duration > 0) {
            if (ImGui::Button(playing ? "Pause" : "Play")) {
                playing = !playing;
            }
            ImGui::SameLine();
            if (ImGui::Button("Stop")) {
                playing = false;
                position = 0.0;
            }
        }

        if (ImGui::Button("Clear")) {
            current_file[0] = '\0';
            duration = -1.0;
            position = 0.0;
            playing = false;
            strcpy(status_msg, "Cleared");
        }

        ImGui::Text("Status: %s", status_msg);
        ImGui::End();

        // File dialog popup
        if (show_file_dialog) {
            ImGui::OpenPopup("Select File");
            show_file_dialog = false;
        }

        if (ImGui::BeginPopupModal("Select File", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::Text("Enter WAV file path:");
            ImGui::InputText("##path", input_path, sizeof(input_path));
            
            if (ImGui::Button("Load")) {
                if (!file_exists(input_path)) {
                    strcpy(status_msg, "File not found");
                } else {
                    const char* ext = strrchr(input_path, '.');
                    if (!ext || strcasecmp(ext, ".wav") != 0) {
                        strcpy(status_msg, "Only WAV files supported");
                    } else {
                        double dur = parse_wav_duration(input_path);
                        if (dur <= 0) {
                            strcpy(status_msg, "Failed to parse WAV file");
                        } else {
                            strcpy(current_file, input_path);
                            duration = dur;
                            position = 0.0;
                            playing = false;
                            snprintf(status_msg, sizeof(status_msg), "Loaded WAV (%.1fs)", duration);
                            ImGui::CloseCurrentPopup();
                        }
                    }
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) {
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        // Render
        ImGui::Render();
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    // Cleanup
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
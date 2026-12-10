// SPDX-License-Identifier: MIT
// SMO-Downgrader NS2 — ImGui (EGL/GLES3) Odyssey-style front-end over the proven
// on-cart build pipeline. The build runs on a worker thread so progress stays live.
extern "C" {
#include "common.h"
}
#include <cstdio>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "mariofont_bin.h" // bundled 3D World font (data/SuperMario256.ttf)

static ImFont *s_title_font = nullptr;

static EGLDisplay s_display;
static EGLContext s_context;
static EGLSurface s_surface;

static bool egl_init() {
    s_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(s_display, nullptr, nullptr)) return false;
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint cfg_attr[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE,
    };
    EGLConfig cfg; EGLint n = 0;
    if (!eglChooseConfig(s_display, cfg_attr, &cfg, 1, &n) || n < 1) return false;
    s_surface = eglCreateWindowSurface(s_display, cfg, (EGLNativeWindowType)nwindowGetDefault(), nullptr);
    if (!s_surface) return false;
    const EGLint ctx_attr[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 0, EGL_NONE };
    s_context = eglCreateContext(s_display, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (!s_context) return false;
    return eglMakeCurrent(s_display, s_surface, s_surface, s_context);
}

// ---- build state (shared with the worker thread) ----
enum State { ST_NOKEYS, ST_NOCART, ST_READY, ST_BUILDING, ST_DONE, ST_FAILED };
static volatile int s_state = ST_READY;
static SmoKeys s_keys;
static SmoContent s_content;
static Thread s_thread;
static bool s_thread_live;
static Result s_build_rc;
static char s_status[256];

static void build_worker(void *) {
    s_build_rc = mod_build(&s_keys, &s_content);
    s_state = R_SUCCEEDED(s_build_rc) ? ST_DONE : ST_FAILED;
}

// Kick off the build on a worker thread (guarded so it can't double-start).
static void start_build() {
    if (s_state != ST_READY) return;
    s_state = ST_BUILDING;
    if (R_SUCCEEDED(threadCreate(&s_thread, build_worker, nullptr, nullptr, 0x20000, 0x2C, -2)) &&
        R_SUCCEEDED(threadStart(&s_thread)))
        s_thread_live = true;
    else { s_state = ST_FAILED; log_msg("could not start build thread\n"); }
}

// ---- theme ----
static ImVec4 col(int r, int g, int b, int a = 255) { return ImVec4(r / 255.f, g / 255.f, b / 255.f, a / 255.f); }
static void odyssey_theme() {
    ImGui::StyleColorsDark();
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowRounding = 0; s.FrameRounding = 10; s.GrabRounding = 10; s.ChildRounding = 12;
    s.FramePadding = ImVec2(16, 12); s.ItemSpacing = ImVec2(12, 12); s.WindowPadding = ImVec2(28, 24);
    ImVec4 *c = s.Colors;
    c[ImGuiCol_WindowBg]      = col(18, 22, 40);
    c[ImGuiCol_ChildBg]       = col(28, 34, 58);
    c[ImGuiCol_Text]          = col(240, 242, 250);
    c[ImGuiCol_Button]        = col(214, 40, 57);    // Mario red
    c[ImGuiCol_ButtonHovered] = col(240, 70, 86);
    c[ImGuiCol_ButtonActive]  = col(180, 24, 40);
    c[ImGuiCol_NavHighlight]  = col(255, 203, 71);   // moon gold
    c[ImGuiCol_Border]        = col(255, 203, 71, 90);
    c[ImGuiCol_ScrollbarGrab] = col(255, 203, 71, 140);
}

static void feed_pad(PadState *pad) {
    ImGuiIO &io = ImGui::GetIO();
    u64 d = padGetButtons(pad);
    io.AddKeyEvent(ImGuiKey_GamepadFaceDown,  d & HidNpadButton_A);
    io.AddKeyEvent(ImGuiKey_GamepadFaceRight, d & HidNpadButton_B);
    io.AddKeyEvent(ImGuiKey_GamepadDpadUp,    d & (HidNpadButton_Up | HidNpadButton_StickLUp));
    io.AddKeyEvent(ImGuiKey_GamepadDpadDown,  d & (HidNpadButton_Down | HidNpadButton_StickLDown));
    io.AddKeyEvent(ImGuiKey_GamepadDpadLeft,  d & (HidNpadButton_Left | HidNpadButton_StickLLeft));
    io.AddKeyEvent(ImGuiKey_GamepadDpadRight, d & (HidNpadButton_Right | HidNpadButton_StickLRight));
}

static void centered(const char *text) {
    float w = ImGui::GetContentRegionAvail().x, tw = ImGui::CalcTextSize(text).x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (w - tw) * 0.5f);
    ImGui::TextUnformatted(text);
}

static void log_panel(float h) {
    ImGui::BeginChild("log", ImVec2(0, h), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PushStyleColor(ImGuiCol_Text, col(170, 230, 180));
    ImGui::TextUnformatted(app_log_text(nullptr));
    ImGui::PopStyleColor();
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
}

static void draw_ui() {
    ImGuiIO &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("root", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);

    ImGui::PushStyleColor(ImGuiCol_Text, col(255, 203, 71));
    if (s_title_font) ImGui::PushFont(s_title_font, 58.0f);
    centered("SMO-DOWNGRADER  NS2");
    if (s_title_font) ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::TextDisabled("Installs Super Mario Odyssey 1.0.0 for kaiHEN from your own cartridge.");
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, 8));

    switch (s_state) {
    case ST_NOKEYS:
        ImGui::TextWrapped("Keys not found. Put your console's prod.keys at:");
        ImGui::TextColored(col(255, 203, 71), "   sdmc:/switch/prod.keys");
        break;
    case ST_NOCART:
        ImGui::TextWrapped("Insert your Super Mario Odyssey cartridge.");
        ImGui::TextDisabled("%s", s_status);
        break;
    case ST_READY: {
        ImGui::TextWrapped(s_keys.have ? "Super Mario Odyssey cartridge detected (prod.keys found, kept as a fallback)."
                                       : "Super Mario Odyssey cartridge detected.");
        ImGui::Dummy(ImVec2(0, 20));
        float bw = 460, bh = 90;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (ImGui::GetContentRegionAvail().x - bw) * 0.5f);
        if (ImGui::Button("Install 1.0.0", ImVec2(bw, bh))) start_build();
        ImGui::SetItemDefaultFocus();
        ImGui::Dummy(ImVec2(0, 8));
        ImGui::TextDisabled("Writes exefs.nsp, romfs.bin (about 5.5 GB) and romfs.replace to");
        ImGui::TextDisabled("   sdmc:/kaihen/contents/0100000000010000/   (needs an exFAT SD card)");
        ImGui::Dummy(ImVec2(0, 10));
        ImGui::TextDisabled("Works with any kaiHEN. With kaiHEN's compat-ips build and its memory patch (they come with the");
        ImGui::TextDisabled("randomizer) 1.0.0 gets its full memory and video capture; with any other, the game picks a");
        ImGui::TextDisabled("smaller memory setup at boot and video capture is off.");
        break;
    }
    case ST_BUILDING:
        ImGui::TextColored(col(255, 203, 71), "Installing 1.0.0... do not close (a few minutes).");
        ImGui::Dummy(ImVec2(0, 6));
        {
            s64 done = 0, total = 0;
            double mbps = 0;
            if (build_progress(&done, &total, &mbps)) {  // romfs.bin: a live bar, every frame
                const float frac = (float)((double)done / (double)total);
                char text[128];
                const double left = mbps > 0 ? (total - done) / 1e6 / mbps : 0;
                snprintf(text, sizeof text, "%.1f%%   %.2f / %.2f GB   %.0f MB/s   %d:%02d left", 100.0 * frac,
                         done / 1e9, total / 1e9, mbps, (int)left / 60, (int)left % 60);
                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, col(255, 203, 71));
                ImGui::PushStyleColor(ImGuiCol_FrameBg, col(28, 34, 58));
                ImGui::ProgressBar(frac, ImVec2(-1, 56), text);
                ImGui::PopStyleColor(2);
                ImGui::Dummy(ImVec2(0, 6));
            }
        }
        log_panel(ImGui::GetContentRegionAvail().y - 10);
        break;
    case ST_DONE:
        if (s_thread_live) { threadWaitForExit(&s_thread); threadClose(&s_thread); s_thread_live = false; }
        ImGui::TextColored(col(120, 230, 140), "Done!");
        ImGui::TextWrapped("SMO 1.0.0 is installed for kaiHEN:");
        ImGui::TextColored(col(255, 203, 71), "   sdmc:/kaihen/contents/0100000000010000/");
        ImGui::TextWrapped("Start Super Mario Odyssey with the cartridge in: it boots 1.0.0. It needs kaiHEN's "
                           "compat-ips build and its memory patch (they come with the randomizer).");
        ImGui::Dummy(ImVec2(0, 8));
        log_panel(ImGui::GetContentRegionAvail().y - 10);
        break;
    case ST_FAILED:
        if (s_thread_live) { threadWaitForExit(&s_thread); threadClose(&s_thread); s_thread_live = false; }
        ImGui::TextColored(col(240, 90, 90), "Build failed. See the log:");
        ImGui::Dummy(ImVec2(0, 6));
        log_panel(ImGui::GetContentRegionAvail().y - 10);
        break;
    }

    ImGui::SetCursorPosY(io.DisplaySize.y - 48);
    ImGui::Separator();
    ImGui::TextDisabled(s_state == ST_BUILDING ? "Please wait..." : s_state == ST_READY ? "A: install      +: exit" : "+: exit");
    ImGui::End();
}

int main(int, char **) {
    app_log_init();
    app_fix_hosversion();
    bool ns = R_SUCCEEDED(nsInitialize());
    bool ncm = R_SUCCEEDED(ncmInitialize());
    (void)ns; (void)ncm;

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    if (!egl_init()) { app_log_close(); return 1; }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad; // required, else gamepad nav is ignored
    odyssey_theme();
    // 3D World font (scalable): default size 30px for body; pushed larger for the title.
    ImFontConfig fcfg;
    fcfg.FontDataOwnedByAtlas = false; // the data is a const bundled array
    s_title_font = io.Fonts->AddFontFromMemoryTTF((void *)mariofont_bin, mariofont_bin_size, 30.0f, &fcfg);
    ImGui_ImplOpenGL3_Init("#version 300 es");

    char err[256] = {0};
    // prod.keys is only a fallback: the code is first read through the system, without keys
    if (!keys_load(&s_keys, "sdmc:/switch/prod.keys", err, sizeof err)) {
        s_keys.have = false;
        log_msg("Keys: %s (not needed unless the keyless read fails)\n", err);
    }
    if (!content_resolve(&s_content, err, sizeof err)) {
        s_state = ST_NOCART; snprintf(s_status, sizeof s_status, "%s", err); log_msg("Cart: %s\n", err);
    } else {
        s_state = ST_READY; fs_hen_open();
        log_msg("Ready: SMO cart %s\n", s_content.base_cid_hex);
    }

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad);
        if ((down & HidNpadButton_Plus) && s_state != ST_BUILDING) break;
        if ((down & HidNpadButton_A) && s_state == ST_READY) start_build(); // direct, reliable
        feed_pad(&pad);

        io.DisplaySize = ImVec2(1280, 720);
        io.DeltaTime = 1.0f / 60.0f;
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        draw_ui();
        ImGui::Render();
        glViewport(0, 0, 1280, 720);
        glClearColor(0.06f, 0.07f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        eglSwapBuffers(s_display, s_surface);
    }

    if (s_thread_live) { threadWaitForExit(&s_thread); threadClose(&s_thread); }
    ImGui_ImplOpenGL3_Shutdown();
    ImGui::DestroyContext();
    eglMakeCurrent(s_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(s_display, s_context);
    eglDestroySurface(s_display, s_surface);
    eglTerminate(s_display);
    if (ncm) ncmExit();
    if (ns) nsExit();
    app_log_close();
    return 0;
}

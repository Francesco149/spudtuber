// ui.cpp - the settings panel (Dear ImGui). Plain words first; details live in the folded sections.
#include "app.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "sokol/sokol_app.h"
#include "sokol/sokol_gfx.h"
#include "sokol/sokol_glue.h"
#include "sokol/sokol_log.h"
#include "sokol/sokol_imgui.h"

extern "C" const unsigned char asset_font[];
extern "C" const size_t asset_font_size;

static sg_image g_prev_img;
static sg_view g_prev_view;
static int g_prev_w, g_prev_h;
static uint32_t g_prev_serial;
static float g_scale = 1, g_panel_x, g_last_move;
static bool g_show_log;
static double g_now;

static const ImVec4 ACCENT(0.98f, 0.76f, 0.35f, 1), GOOD(0.47f, 0.83f, 0.52f, 1), WARN(0.98f, 0.70f, 0.30f, 1), BAD(0.95f, 0.45f, 0.42f, 1), DIM(1, 1, 1, 0.55f);

static void style(float scale) {
    ImGuiStyle s;
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 12; s.ChildRounding = 8; s.FrameRounding = 7; s.PopupRounding = 8; s.GrabRounding = 7; s.TabRounding = 7; s.ScrollbarRounding = 8;
    s.WindowPadding = ImVec2(14, 12); s.FramePadding = ImVec2(9, 5); s.ItemSpacing = ImVec2(8, 7); s.ItemInnerSpacing = ImVec2(7, 5);
    s.WindowBorderSize = 0; s.PopupBorderSize = 1; s.FrameBorderSize = 0; s.ScrollbarSize = 11; s.GrabMinSize = 12;
    s.SeparatorTextBorderSize = 1; s.SeparatorTextPadding = ImVec2(0, 6);
    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.13f, 0.12f, 0.15f, 0.94f);
    c[ImGuiCol_PopupBg] = ImVec4(0.16f, 0.15f, 0.18f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(1, 1, 1, 0.08f);
    c[ImGuiCol_FrameBg] = ImVec4(1, 1, 1, 0.07f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(1, 1, 1, 0.12f);
    c[ImGuiCol_FrameBgActive] = ImVec4(1, 1, 1, 0.16f);
    c[ImGuiCol_Button] = ImVec4(1, 1, 1, 0.10f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.98f, 0.76f, 0.35f, 0.35f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.98f, 0.76f, 0.35f, 0.55f);
    c[ImGuiCol_Header] = ImVec4(1, 1, 1, 0.07f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.98f, 0.76f, 0.35f, 0.25f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.98f, 0.76f, 0.35f, 0.35f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.98f, 0.76f, 0.35f, 0.5f); // see-through: the number is drawn over it
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.98f, 0.76f, 0.35f, 0.75f);
    c[ImGuiCol_CheckMark] = ACCENT;
    c[ImGuiCol_Tab] = ImVec4(1, 1, 1, 0.05f);
    c[ImGuiCol_TabHovered] = ImVec4(0.98f, 0.76f, 0.35f, 0.35f);
    c[ImGuiCol_TabSelected] = ImVec4(0.98f, 0.76f, 0.35f, 0.28f);
    c[ImGuiCol_TabSelectedOverline] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Separator] = ImVec4(1, 1, 1, 0.10f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PlotHistogram] = ACCENT;
    s.ScaleAllSizes(scale);
    ImGui::GetStyle() = s;
}

void ui_init(void) {
    simgui_desc_t d = {};
    d.no_default_font = true;
    d.logger.func = slog_func;
    simgui_setup(&d);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImFontConfig fc;
    fc.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryTTF((void*)asset_font, (int)asset_font_size, 16, &fc);
    if (const char* cjk = platform_system_font()) { // avatar names are often Japanese; glyphs load only when used
        ImFontConfig m;
        m.MergeMode = true;
        io.Fonts->AddFontFromFileTTF(cjk, 17, &m);
    }
    style(1);
}
void ui_shutdown(void) { simgui_shutdown(); }
bool ui_event(const void* e) {
    const sapp_event* ev = (const sapp_event*)e;
    if (ev->type == SAPP_EVENTTYPE_MOUSE_MOVE || ev->type == SAPP_EVENTTYPE_MOUSE_DOWN) g_last_move = (float)g_now;
    if (ev->type == SAPP_EVENTTYPE_KEY_DOWN && ev->key_code == SAPP_KEYCODE_TAB && !ImGui::GetIO().WantTextInput) return false; // Tab shows and hides the panel
    simgui_handle_event(ev);
    ImGuiIO& io = ImGui::GetIO();
    switch (ev->type) {
    case SAPP_EVENTTYPE_MOUSE_DOWN: case SAPP_EVENTTYPE_MOUSE_UP: case SAPP_EVENTTYPE_MOUSE_MOVE: case SAPP_EVENTTYPE_MOUSE_SCROLL: return io.WantCaptureMouse;
    case SAPP_EVENTTYPE_KEY_DOWN: case SAPP_EVENTTYPE_KEY_UP: case SAPP_EVENTTYPE_CHAR: return io.WantTextInput;
    default: return false;
    }
}

// ---- small pieces -------------------------------------------------------------------------------------
static bool g_changed;
static bool touched(bool c) { g_changed |= c; return c; }
static void tip(const char* text) {
    if (!text || !ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_NoSharedDelay)) return;
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 22);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
static float label_w() { return ImGui::GetContentRegionAvail().x * 0.42f; }
static void label(const char* text) {
    float x = ImGui::GetCursorPosX(), w = label_w();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    ImGui::SameLine(x + w);
    ImGui::SetNextItemWidth(-1);
}
static bool slider(const char* name, float* v, float lo, float hi, const char* fmt, const char* help = nullptr, float def = NAN) {
    ImGui::PushID(name);
    label(name);
    tip(help);
    bool c = ImGui::SliderFloat("##v", v, lo, hi, fmt, ImGuiSliderFlags_NoRoundToFormat);
    if (!isnan(def) && ImGui::IsItemClicked(ImGuiMouseButton_Right)) { *v = def; c = true; }
    tip(help);
    ImGui::PopID();
    return touched(c);
}
static bool percent(const char* name, float* v, float hi, const char* help = nullptr, float def = NAN) {
    float p = *v * 100;
    bool c = slider(name, &p, 0, hi * 100, "%.0f%%", help, def * 100);
    if (c) *v = p / 100;
    return c;
}
static bool check(const char* name, bool* v, const char* help = nullptr) {
    bool c = ImGui::Checkbox(name, v);
    tip(help);
    return touched(c);
}
static bool color(const char* name, vec3* v) {
    ImGui::PushID(name);
    label(name);
    bool c = ImGui::ColorEdit3("##c", &v->x, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel);
    ImGui::PopID();
    return touched(c);
}
static void note(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, DIM);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}
static bool section(const char* name, bool open = false) {
    ImGui::Spacing();
    return ImGui::CollapsingHeader(name, open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
}
static bool choice(const char* name, int* v, const char* const* items, int n, const char* help = nullptr) {
    ImGui::PushID(name);
    label(name);
    bool c = false;
    if (ImGui::BeginCombo("##c", *v >= 0 && *v < n ? items[*v] : "")) {
        for (int i = 0; i < n; i++) if (ImGui::Selectable(items[i], i == *v)) { *v = i; c = true; }
        ImGui::EndCombo();
    }
    tip(help);
    ImGui::PopID();
    return touched(c);
}
static void dot(ImVec4 col) {
    float r = ImGui::GetFontSize() * 0.28f, h = ImGui::GetTextLineHeight();
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + r, p.y + h * 0.55f), r, ImGui::GetColorU32(col));
    ImGui::Dummy(ImVec2(r * 2, h));
    ImGui::SameLine();
}
static void meter(float v, ImVec4 col) {
    ImVec2 p = ImGui::GetCursorScreenPos(), s(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 0.4f);
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, ImVec2(p.x + s.x, p.y + s.y), ImGui::GetColorU32(ImVec4(1, 1, 1, 0.08f)), s.y);
    if (v > 0.02f) d->AddRectFilled(p, ImVec2(p.x + s.x * clamp01(v), p.y + s.y), ImGui::GetColorU32(col), s.y);
    ImGui::Dummy(s);
}

// ---- sections -----------------------------------------------------------------------------------------
static void nice_name(char* out, size_t cap, const char* file) {
    str_copy(out, cap, path_base(file));
    char* d = strrchr(out, '.');
    if (d && d != out) *d = 0;
}
static void pose_section(PoseSettings& p) {
    note("How the avatar stands when nothing moves it. Each avatar keeps its own.");
    float gap = ImGui::GetStyle().ItemInnerSpacing.x, w = (ImGui::GetContentRegionAvail().x - gap * (POSE_PRESETS - 1)) / POSE_PRESETS;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(2, ImGui::GetStyle().FramePadding.y));
    for (int i = 0; i < POSE_PRESETS; i++) {
        if (i) ImGui::SameLine(0, gap);
        if (ImGui::Button(pose_preset_names[i], ImVec2(w, 0))) { pose_preset(&p, i); touched(true); }
        tip("A starting point: sets everything below");
    }
    ImGui::PopStyleVar();
    PoseSettings d = {};
    pose_preset(&d, 0);
    slider("Arms down", &p.arm_angle, 0, 90, "%.0f deg", "0 is a T-pose", d.arm_angle);
    check("Arms stop at the body", &p.arm_clear, "Measures this avatar's hips, skirt and shirt, and keeps the arms just outside of them");
    if (p.arm_clear && app.rig && rig_arm_angle(app.rig) < p.arm_angle - 0.5f) {
        char t[80];
        str_format(t, sizeof t, "They stop at %.0f degrees on this avatar.", rig_arm_angle(app.rig));
        note(t);
    }
    slider("Arms forward", &p.arm_forward, -40, 60, "%.0f deg", nullptr, d.arm_forward);
    slider("Elbows", &p.elbow_bend, 0, 120, "%.0f deg", "How far they bend", d.elbow_bend);
    slider("Elbows inwards", &p.elbow_in, -30, 90, "%.0f deg", "0 bends them to the front, 90 across the belly", d.elbow_in);
    slider("Turn hands", &p.hand_turn, -90, 90, "%.0f deg", "Palms to the front, to the body, or to the back", d.hand_turn);
    slider("Lift hands", &p.hand_lift, -40, 80, "%.0f deg", "Bends the wrists away from the body", d.hand_lift);
    percent("Curl fingers", &p.fingers, 3, nullptr, d.fingers);
    slider("Shoulders", &p.shoulders, -20, 20, "%.0f deg", "Down or up", d.shoulders);
    percent("Uneven", &p.uneven, 1, "Left and right differ a little, so it looks less like a doll", d.uneven);
    if (ImGui::TreeNode("Legs and back")) {
        slider("Lean on one leg", &p.weight, -1, 1, "%.2f", "Left or right; the hips and shoulders tip with it", d.weight);
        slider("Legs apart", &p.stance, -5, 30, "%.0f deg", nullptr, d.stance);
        slider("Toes out", &p.toes, -40, 50, "%.0f deg", "Less than 0 points them inwards", d.toes);
        slider("Back", &p.back, -20, 20, "%.0f deg", "Bent backwards or forwards", d.back);
        ImGui::TreePop();
    }
    if (ImGui::TreeNode("Any other bone")) {
        static int bone = HB_L_UPPER_ARM;
        choice("Bone", &bone, human_bone_names, HB_COUNT);
        vec3& o = p.bone_offset[bone];
        slider("Around X", &o.x, -90, 90, "%.0f deg", "Added to everything else. Right click sets a slider back.", 0);
        slider("Around Y", &o.y, -90, 90, "%.0f deg", nullptr, 0);
        slider("Around Z", &o.z, -90, 90, "%.0f deg", nullptr, 0);
        bool any = false;
        for (int i = 0; i < HB_COUNT; i++) any |= v3_len2(p.bone_offset[i]) > 0;
        if (any && ImGui::Button("Set all bones back")) { memset(p.bone_offset, 0, sizeof p.bone_offset); touched(true); }
        ImGui::TreePop();
    }
}
static void tab_avatar() {
    Config& c = app.cfg;
    char cur[256];
    nice_name(cur, sizeof cur, *c.avatar ? c.avatar : "Spud (built in)");
    ImGui::BeginDisabled(app.load == LOAD_RUNNING);
    label("Avatar");
    if (ImGui::BeginCombo("##avatar", cur, ImGuiComboFlags_HeightLarge)) {
        if (ImGui::Selectable("Spud (built in)", !*c.avatar)) app_load_avatar("");
        for (int i = 0; i < app.library_count; i++) {
            char n[256], rel[300];
            nice_name(n, sizeof n, app.library[i]);
            str_format(rel, sizeof rel, "avatars/%s", app.library[i]);
            ImGui::PushID(i);
            if (ImGui::Selectable(n, !strcmp(rel, c.avatar))) app_load_avatar(rel);
            ImGui::PopID();
        }
        if (app.warudo.present && app.warudo.character_count) {
            ImGui::SeparatorText("In Warudo");
            for (int i = 0; i < app.warudo.character_count; i++) {
                char n[256], full[1200];
                nice_name(n, sizeof n, app.warudo.characters[i]);
                str_format(full, sizeof full, "%s/Characters/%s", app.warudo.root, app.warudo.characters[i]);
                ImGui::PushID(1000 + i);
                if (ImGui::Selectable(n)) app_add_avatar(full);
                ImGui::PopID();
            }
        }
        ImGui::EndCombo();
    }
    if (ImGui::IsItemClicked()) app_scan_library();
    float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
    if (ImGui::Button("Open a file...", ImVec2(w, 0))) {
        static const char* const exts[] = {"vrm", "glb", "warudo", nullptr};
        char path[1024];
        if (platform_open_file(path, sizeof path, "Choose an avatar", "Avatars (.vrm, .glb, .warudo)", exts)) app_add_avatar(path);
    }
    tip("Or drop the file on the window. It is copied into the avatars folder, so the app's folder can be moved to another PC with everything in it.");
    ImGui::SameLine();
    if (ImGui::Button("Avatars folder", ImVec2(w, 0))) { platform_make_dir(app.avatars_dir); platform_open_folder(app.avatars_dir); }
    ImGui::EndDisabled();
    if (app.load == LOAD_RUNNING) { note("Opening..."); return; }
    if (app.avatar && (*app.avatar->author || *app.avatar->license)) {
        char t[300];
        str_format(t, sizeof t, "%s%s%s%s", *app.avatar->author ? "by " : "", app.avatar->author, *app.avatar->author && *app.avatar->license ? ", " : "", app.avatar->license);
        note(t);
    }
    if (app.rig && !rig_has_vowels(app.rig)) note("This avatar has no mouth shapes the app knows, so its mouth will not move.");
    if (app.warudo.present && app.warudo.scene_count && section("Bring a Warudo scene over")) {
        note("Copies the avatar, tracking curves, pendulum physics, arm pose, camera and light of a scene. Warudo's own files are not changed.");
        for (int i = 0; i < app.warudo.scene_count; i++) {
            char n[256];
            nice_name(n, sizeof n, app.warudo.scenes[i]);
            ImGui::PushID(i);
            if (ImGui::Button(n, ImVec2(-1, 0))) app_import_warudo(app.warudo.scenes[i]);
            ImGui::PopID();
        }
    }
    if (app.rig && section("Pose")) pose_section(c.rig.pose);
    if (app.avatar && app.avatar->expression_count && section("Expressions", true)) {
        int key = 1;
        float avail = ImGui::GetContentRegionAvail().x, x = 0;
        for (int i = 0; i < app.avatar->expression_count; i++) {
            static const char* const driven[] = {"aa", "ih", "ou", "ee", "oh", "a", "i", "u", "e", "o", "blink", "blinkLeft", "blinkRight", "blink_l", "blink_r", "lookUp", "lookDown", "lookLeft", "lookRight", "neutral"};
            bool skip = false;
            for (const char* d : driven) skip |= str_ieq(d, app.avatar->expressions[i].name);
            if (skip) continue;
            char t[96];
            if (key <= 9) str_format(t, sizeof t, "%d  %s", key, app.avatar->expressions[i].name); else str_copy(t, sizeof t, app.avatar->expressions[i].name);
            float bw = ImGui::CalcTextSize(t).x + ImGui::GetStyle().FramePadding.x * 2;
            if (x > 0 && x + bw < avail) ImGui::SameLine(); else x = 0;
            x += bw + ImGui::GetStyle().ItemSpacing.x;
            bool on = rig_expression(app.rig, i) > 0;
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(ACCENT.x, ACCENT.y, ACCENT.z, 0.45f));
            ImGui::PushID(i);
            if (ImGui::Button(t)) rig_set_expression(app.rig, i, on ? 0.0f : 1.0f);
            ImGui::PopID();
            if (on) ImGui::PopStyleColor();
            key++;
        }
        note("Number keys switch them on and off.");
    }
    if (section("Place and size")) {
        RigSettings& r = c.rig;
        slider("Turn", &r.turn, -180, 180, "%.0f deg", "Turns the avatar; the view turns with it", 0);
        slider("Size", &r.scale, 0.2f, 3, "%.2f", nullptr, 1);
    }
}
static void tab_face() {
    Config& c = app.cfg;
    RigSettings& r = c.rig;
    TrackerStatus s;
    tracker_status(&s);
    static CamDevice cams[16];
    int n = tracker_cameras(cams, 16);
    label("Camera");
    if (ImGui::BeginCombo("##cam", !strcmp(c.camera, "off") ? "Off" : *c.camera ? c.camera : "First one found")) {
        if (ImGui::IsWindowAppearing()) tracker_rescan();
        if (ImGui::Selectable("First one found", !*c.camera)) { c.camera[0] = 0; touched(true); }
        for (int i = 0; i < n; i++) {
            ImGui::PushID(i);
            if (ImGui::Selectable(cams[i].name, str_ieq(cams[i].name, c.camera))) { str_copy(c.camera, sizeof c.camera, cams[i].name); touched(true); }
            ImGui::PopID();
        }
        if (ImGui::Selectable("Off", !strcmp(c.camera, "off"))) { str_copy(c.camera, sizeof c.camera, "off"); touched(true); }
        ImGui::EndCombo();
    }
    if (s.state >= TS_BLACK && app.preview.w) {
        float w = ImGui::GetContentRegionAvail().x, h = w * (float)app.preview.h / (float)app.preview.w;
        if (h > w * 0.75f) { w = w * 0.75f * w / h; h = ImGui::GetContentRegionAvail().x * 0.75f; }
        ImVec2 uv0(r.mirror ? 1.0f : 0.0f, 0), uv1(r.mirror ? 0.0f : 1.0f, 1);
        ImVec2 at = ImGui::GetCursorScreenPos();
        if (g_prev_view.id) ImGui::Image(simgui_imtextureid(g_prev_view), ImVec2(w, h), uv0, uv1);
        if (!c.preview && s.state != TS_TRACKING) { // an empty box would look broken
            const char* t = s.state == TS_BLACK ? "The picture is black" : "No face in view";
            ImVec2 ts = ImGui::CalcTextSize(t);
            ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + (w - ts.x) / 2, at.y + (h - ts.y) / 2), ImGui::GetColorU32(DIM), t);
        }
    }
    check("Show the camera picture here", &c.preview, "Off: only the points found on your face. On: your camera picture behind them, in this panel alone. It never leaves this computer and is never saved.");
    if (ImGui::Button("This is me looking straight ahead  (C)", ImVec2(-1, 0)) && app.rig) { rig_calibrate(app.rig); app_notice(false, "Look straight ahead for a second"); }
    tip("Sets your neutral position. Done by itself when the camera first sees you.");
    check("Mirror", &r.mirror, "On: like a mirror, the avatar moves to the side you see yourself move to. Off: your left is the avatar's left.");
    if (section("Eyes and face", true)) {
        slider("Blink", &r.blink_gain, 0.5f, 4, "x %.2f", "How easily the eyes close fully", 1.2f);
        ShapeCurve* k = &r.curve[FS_BLINK_L];
        if (slider("Eyes shut at", &k->in1, 0.2f, 1, "%.2f", "Lower this if your avatar never closes its eyes. The live values are below.")) r.curve[FS_BLINK_R].in1 = k->in1;
        if (slider("Eyes open at", &k->in0, 0, 0.6f, "%.2f", "Raise this if the eyes look sleepy while yours are open")) r.curve[FS_BLINK_R].in0 = k->in0;
        meter(app.track.shape[FS_BLINK_L], ACCENT);
        meter(app.track.shape[FS_BLINK_R], ACCENT);
        check("Blink with both eyes", &r.blink_together, "Off lets you wink");
        slider("Blink smoothing", &r.smooth_blink, 0, 0.2f, "%.2f s", "Raise this if the eyelids tremble. More is calmer but later, and very quick blinks no longer close fully.", 0.03f);
        slider("Expression", &r.shape_gain, 0.2f, 3, "x %.2f", "How strongly brows, cheeks and mouth follow yours", 1.2f);
        if (slider("Eye movement", &r.eye_move.x, 0, 2.5f, "x %.2f", "How far the eyes go when yours look around", 1)) r.eye_move.y = r.eye_move.x;
        slider("Eye smoothing", &r.smooth_eyes, 0, 0.3f, "%.2f s", "More is calmer but later. Small trembling is always held back; quick glances go through.", 0.06f);
    }
    if (section("Tracking speed")) {
        int fps = c.track_fps;
        label("Pictures a second");
        if (touched(ImGui::SliderInt("##tfps", &fps, 10, 60))) c.track_fps = fps;
        label("CPU threads");
        touched(ImGui::SliderInt("##tth", &c.track_threads, 1, 4));
        slider("Smoothing", &r.smooth_shape, 0, 0.15f, "%.3f s", "More is calmer but later", 0.02f);
        char t[200];
        str_format(t, sizeof t, "%s\n%.1f ms for each face, %.0f faces and %.0f pictures a second", s.message, s.ms, s.track_fps, s.camera_fps);
        note(t);
    }
}
static void tab_motion() {
    RigSettings& r = app.cfg.rig;
    ImGui::SeparatorText("Head");
    float turn = r.head_turn.y;
    if (slider("Turning", &turn, 0, 2, "x %.2f", "How far the avatar's head turns when yours does", 1)) r.head_turn = v3(turn, turn, turn);
    slider("Tilt up or down", &r.head_offset.x, -25, 25, "%.0f deg", "Corrects for a camera above or below your face", 0);
    float mv = r.head_move.x;
    if (slider("Moving", &mv, 0, 5, "x %.2f", "How far it moves when you move", 1.5f)) r.head_move = v3(mv, mv, mv);
    percent("Face the camera", &r.look_head, 1, "Keeps the head turned towards the view, also when you look at it from the side", 0.5f);
    percent("Look at the camera", &r.look_eyes, 1, "The same for the eyes", 0.3f);
    ImGui::SeparatorText("Body");
    percent("Move along", &r.body_move, 1, "The body moves and leans with your head", 0.5f);
    percent("Turn along", &r.body_turn, 1, "Chest and waist follow the head", 0.5f);
    percent("Slide along", &r.slide, 2, "The whole avatar moves with you, without leaning", 0.25f);
    check("Feet stay on the ground", &r.plant_feet, "Off: the avatar floats along and its legs trail behind. On: it bends and leans over feet that stand still.");
    ImGui::BeginDisabled(r.plant_feet);
    percent("Loose legs", &r.leg_trail, 2, "How far the legs trail behind when you move. 0% keeps them straight under the body.", 1);
    ImGui::EndDisabled();
    percent("Breathing and sway", &r.idle, 2, nullptr, 0.6f);
    note("How arms and legs rest: Avatar page, Pose.");
    if (section("Smoothing")) {
        slider("Turning##s", &r.smooth_turn, 0, 0.5f, "%.2f s", nullptr, 0.06f);
        slider("Moving##s", &r.smooth_move, 0, 0.5f, "%.2f s", nullptr, 0.07f);
        percent("When turned away", &r.steady, 2, "Extra calm for head and eyelids while your face points away from the camera, where the tracking is least sure", 1);
    }
}
static void pendulum_editor(PendDef& d, int index) {
    ImGui::PushID(index);
    touched(ImGui::Checkbox("##on", &d.enabled));
    ImGui::SameLine();
    if (ImGui::TreeNodeEx("##t", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", d.name)) {
        percent("Strength", &d.weight, 2, nullptr, 1);
        slider("Input smoothing", &d.smoothing, 0, 0.2f, "%.3f s");
        if (d.arm_count) {
            PendArm a = d.arms[0];
            bool c = false;
            c |= slider("Length", &a.length, 0.5f, 20, "%.1f", "Longer swings slower", 10);
            c |= slider("Weight", &a.mass, 0.01f, 5, "%.2f", nullptr, 0.25f);
            c |= slider("Springiness", &a.spring, 0, 20, "%.2f", "Pulls it straight", 0.5f);
            c |= slider("Damping", &a.damping, 0, 5, "%.2f", "Less keeps it bouncing for longer", 0.5f);
            c |= slider("Air drag", &a.drag, 0, 5, "%.2f", nullptr, 0.25f);
            c |= slider("Gravity", &a.gravity, 0, 2, "%.2f", nullptr, 1);
            label("Links");
            int n = d.arm_count;
            if (touched(ImGui::SliderInt("##arms", &n, 1, PEND_MAX_ARMS))) { for (int i = d.arm_count; i < n; i++) d.arms[i] = d.arms[0]; d.arm_count = n; }
            if (c) for (int i = 0; i < d.arm_count; i++) d.arms[i] = a;
        }
        if (d.shape_count) {
            ImGui::SeparatorText("Moves these shapes");
            for (int i = 0; i < d.shape_count; i++) { ImGui::PushID(i); slider(d.shapes[i].name, &d.shapes[i].gain, -1, 1, "%.2f"); ImGui::PopID(); }
        }
        if (d.output_count) {
            ImGui::SeparatorText("Moves these bones");
            for (int i = 0; i < d.output_count; i++) {
                PendOutput& o = d.outputs[i];
                char t[96];
                if (o.node[0]) str_copy(t, sizeof t, path_base(o.node));
                else str_format(t, sizeof t, "%s%s", o.bone_count ? human_bone_names[o.bones[0]] : "nothing", o.bone_count > 1 ? " ..." : "");
                ImGui::PushID(i);
                label(t);
                touched(ImGui::DragFloat3("##g", &o.gain.x, 0.1f, -250, 250, "%.1f"));
                ImGui::PopID();
            }
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
}
static void tab_jiggle() {
    ClothSettings& k = app.cfg.cloth;
    RigSettings& r = app.cfg.rig;
    ImGui::SeparatorText("Hair, clothes and soft parts");
    check("Let them swing", &k.enabled);
    ImGui::BeginDisabled(!k.enabled);
    percent("Amount", &k.amount, 1, nullptr, 1);
    percent("Stiffness", &k.stiffness, 3, "100% is what the avatar's maker set", 1);
    percent("Damping", &k.damping, 3, "Less keeps things bouncing for longer", 1);
    percent("Gravity", &k.gravity, 3, nullptr, 1);
    percent("Wind", &k.wind, 1, nullptr, 0);
    ImGui::EndDisabled();
    if (app.cloth) {
        char t[96];
        str_format(t, sizeof t, "%d parts, %d moving points, %.2f ms", app.avatar ? app.avatar->cloth_count : 0, cloth_particles(app.cloth), cloth_ms(app.cloth));
        note(app.avatar && app.avatar->cloth_count ? t : "This avatar brings no moving parts.");
    }
    ImGui::SeparatorText("Pendulums");
    note("Springs that turn your movement into loose arms, a leaning body or bouncy eyes.");
    percent("Strength", &r.pendulum_amount, 1, "For the bones. Face shapes have their own strength.", 0.5f);
    for (int i = 0; i < r.pendulum_count; i++) pendulum_editor(r.pendulums[i], i);
    if (ImGui::Button("Reset pendulums")) { rig_default_pendulums(&r); touched(true); }
}
static void tab_voice() {
    Config& c = app.cfg;
    static const char* const src[] = {"Camera only", "Microphone only", "Both"};
    if (choice("Mouth follows", &c.rig.mouth_source, src, 3, "Both: the camera moves the mouth and your voice fills in what it misses")) app_restart_mic();
    if (c.rig.mouth_source == MOUTH_CAMERA) { note("The microphone is not used."); return; }
    label("Microphone");
    if (ImGui::BeginCombo("##mic", *c.mic ? c.mic : "System default")) {
        if (ImGui::IsWindowAppearing()) app.mic_count = mic_list(app.mics, ARRAY_LEN(app.mics));
        if (ImGui::Selectable("System default", !*c.mic)) { c.mic[0] = 0; app_restart_mic(); touched(true); }
        for (int i = 0; i < app.mic_count; i++) {
            ImGui::PushID(i);
            if (ImGui::Selectable(app.mics[i].name, str_ieq(app.mics[i].name, c.mic))) { str_copy(c.mic, sizeof c.mic, app.mics[i].name); app_restart_mic(); touched(true); }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (!app.mic_on) { ImGui::PushStyleColor(ImGuiCol_Text, WARN); ImGui::TextWrapped("%s", *app.mic_message ? app.mic_message : "Opening..."); ImGui::PopStyleColor(); }
    slider("Mouth size", &c.rig.mic_gain, 0.2f, 3, "x %.2f", nullptr, 1);
    ImGui::Spacing();
    meter(app.voice, GOOD);
    static const char* const names[5] = {"A", "I", "U", "E", "O"};
    float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * 4) / 5;
    for (int i = 0; i < 5; i++) {
        if (i) ImGui::SameLine();
        ImGui::BeginGroup();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float h = ImGui::GetFontSize() * 2.2f, v = clamp01(app.vowel[i]);
        ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(ImVec4(1, 1, 1, 0.07f)), 5);
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x, p.y + h * (1 - v)), ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(ImVec4(ACCENT.x, ACCENT.y, ACCENT.z, 0.8f)), 5);
        ImVec2 ts = ImGui::CalcTextSize(names[i]);
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x + (w - ts.x) / 2, p.y + (h - ts.y) / 2), IM_COL32_WHITE, names[i]);
        ImGui::Dummy(ImVec2(w, h));
        ImGui::EndGroup();
    }
    note("Sound is only measured on this computer. It is never recorded or sent.");
}
static void tab_look() {
    Config& c = app.cfg;
    RenderSettings& r = c.render;
    ImGui::SeparatorText("Background");
    static const char* const bg[] = {"Transparent", "Colour", "Gradient", "Picture"};
    choice("Background", &r.bg_type, bg, 4, "Transparent works with the OBS plugin, and with Game Capture when \"Allow transparency\" is ticked");
    if (r.bg_type == BG_COLOR || r.bg_type == BG_GRADIENT) color(r.bg_type == BG_COLOR ? "Colour" : "Top", &r.bg_color);
    if (r.bg_type == BG_GRADIENT) color("Bottom", &r.bg_color2);
    if (r.bg_type == BG_COLOR) {
        if (ImGui::SmallButton("Green screen")) { r.bg_color = v3(0, 1, 0); touched(true); }
        ImGui::SameLine();
        if (ImGui::SmallButton("Blue")) { r.bg_color = v3(0, 0, 1); touched(true); }
        ImGui::SameLine();
        if (ImGui::SmallButton("Magenta")) { r.bg_color = v3(1, 0, 1); touched(true); }
    }
    if (r.bg_type == BG_IMAGE) {
        if (ImGui::Button(*c.background ? path_base(c.background) : "Choose a picture...", ImVec2(-1, 0))) {
            static const char* const exts[] = {"png", "jpg", "jpeg", "bmp", "tga", nullptr};
            char path[1024];
            if (platform_open_file(path, sizeof path, "Choose a background", "Pictures", exts)) { str_copy(c.background, sizeof c.background, path); touched(true); }
        }
        percent("Brightness##bg", &r.bg_brightness, 2, nullptr, 1);
    }
    ImGui::SeparatorText("Light");
    percent("Light", &r.light_intensity, 2, nullptr, 0.8f);
    color("Light colour", &r.light_color);
    percent("Surroundings", &r.ambient_intensity, 2, "Light from everywhere. Raise it for a flatter look.", 0.2f);
    color("Their colour", &r.ambient_color);
    slider("From the side", &r.light_yaw, -180, 180, "%.0f deg", nullptr, -25);
    slider("From above", &r.light_pitch, -80, 80, "%.0f deg", nullptr, 35);
    percent("Shadow", &r.shade_strength, 1.5f, nullptr, 1);
    ImGui::SeparatorText("Picture");
    percent("Brightness", &r.brightness, 2, nullptr, 1);
    percent("Contrast", &r.contrast, 2, nullptr, 1);
    percent("Saturation", &r.saturation, 2, nullptr, 1);
    check("Glow", &r.bloom, "Bright parts shine a little");
    if (r.bloom) { percent("Glow strength", &r.bloom_strength, 2, nullptr, 0.35f); percent("Glow from", &r.bloom_threshold, 1, nullptr, 0.8f); }
    if (r.outlines) slider("Outline", &r.outline_scale, 0, 3, "x %.2f", nullptr, 1);
    if (section("View", true)) {
        note("Drag turns the view, right drag moves it, the wheel zooms, F resets it.");
        slider("Field of view", &c.view.fov, 10, 90, "%.0f deg", "Small looks flat like a telephoto lens, large looks close up", 30);
    }
}
static void tab_stream() {
    Config& c = app.cfg;
    ImGui::SeparatorText("OBS");
#ifdef _WIN32
    check("Share with OBS (Spout)", &c.spout, "Sends the picture straight from graphics card memory. In OBS: add a \"Spout2 Capture\" source (free plugin obs-spout2) and pick Spudtuber.");
    if (*app.share_message) { ImGui::PushStyleColor(ImGuiCol_Text, WARN); ImGui::TextWrapped("%s", app.share_message); ImGui::PopStyleColor(); }
    else if (app.sharing) { dot(GOOD); ImGui::TextUnformatted("Sharing as \"Spudtuber\""); }
    note("Without a plugin: add a Game Capture in OBS and choose this window. For a see-through background set Look > Background to Transparent and tick \"Allow transparency\" in OBS. Press Tab here first: the panel is part of the window.");
#else
    note("Add a window capture in OBS and choose this window. Press Tab here first: the panel is part of the window.");
#endif
    ImGui::SeparatorText("Window");
    if (check("Stay on top", &c.on_top)) platform_set_on_top(c.on_top);
    if (ImGui::Button("Save a picture  (F12)", ImVec2(-1, 0))) app_screenshot();
}
static void tab_speed() {
    Config& c = app.cfg;
    RenderSettings& r = c.render;
    static const char* const q[] = {"Potato", "Low", "Medium", "High", "My own"};
    static const char* const about[] = {"For very old or weak PCs: simpler shading, smaller picture, 30 frames a second", "Simpler shading, 60 frames a second", "The normal look", "Sharper edges and textures, for PCs with power to spare", ""};
    for (int i = 0; i < 4; i++) {
        if (i) ImGui::SameLine();
        bool on = c.quality == i;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(ACCENT.x, ACCENT.y, ACCENT.z, 0.45f));
        if (ImGui::Button(q[i], ImVec2((ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x * (float)(3 - i)) / (float)(4 - i), 0))) app_quality(i);
        if (on) ImGui::PopStyleColor();
        tip(about[i]);
    }
    if (c.quality >= 0 && c.quality < 4) note(about[c.quality]);
    if (c.quality_auto) note("Chosen for you. It steps down by itself if this PC cannot keep up.");
    char t[300];
    const RenderStats* s = render_stats();
    str_format(t, sizeof t, "%.0f frames a second, longest pause %.0f ms\n%.1f ms of work for each\nCPU: %.0f%% of one core, memory: %.0f MB\nPicture: %d x %d, %d triangles\n%s", app.fps, app.pause_ms, app.frame_ms, app.cpu, (double)app.memory / 1048576.0, s->width, s->height, s->triangles, platform_gpu_name());
    ImGui::Spacing();
    note(t);
#ifdef _WIN32
    ImGui::Spacing();
    static const char* const ranks[] = {"Normal", "Above normal", "High"};
    choice("Priority", &c.priority, ranks, 3, "Who goes first when the processor or the graphics card is busy. High keeps the avatar smooth while a game or another program is in front; the app needs little, so the others hardly notice. With Normal it can freeze then.");
#endif
    if (section("Details", c.quality == 4)) {
        bool ch = false;
        label("Frames a second");
        ch |= ImGui::SliderInt("##fps", &c.fps, 15, 144);
        float sc = r.scale * 100;
        label("Render size");
        if (ImGui::SliderFloat("##scale", &sc, 25, 200, "%.0f%%")) { r.scale = sc / 100; ch = true; }
        static const char* const aa[] = {"Off", "Cheap (FXAA)", "2x", "4x", "8x"};
        int m = r.msaa >= 8 ? 4 : r.msaa >= 4 ? 3 : r.msaa >= 2 ? 2 : r.fxaa ? 1 : 0;
        if (choice("Smooth edges", &m, aa, 5)) { r.msaa = m < 2 ? 1 : 1 << (m - 1); r.fxaa = m == 1; ch = true; }
        ch |= check("Simple shading", &r.lite, "One texture and two tones for each material");
        ch |= check("Outlines", &r.outlines);
        static const int sizes[] = {256, 512, 1024, 2048, 4096};
        static const char* const names[] = {"256", "512", "1024", "2048", "4096"};
        int ti = 4;
        for (int i = 4; i >= 0; i--) if (r.max_texture <= sizes[i]) ti = i;
        if (choice("Largest texture", &ti, names, 5)) { r.max_texture = sizes[ti]; ch = true; app_load_avatar(c.avatar); }
        label("Jiggle steps");
        ch |= ImGui::SliderInt("##hz", &c.cloth.hz, 30, 120, "%d a second");
        if (ch) { c.quality = 4; c.quality_auto = false; touched(true); }
    }
    ImGui::Spacing();
    if (ImGui::Button(g_show_log ? "Hide messages" : "Show messages")) g_show_log = !g_show_log;
    ImGui::SameLine();
    if (ImGui::Button("App folder")) platform_open_folder(app.data_dir);
    if (g_show_log) {
        ImGui::BeginChild("log", ImVec2(0, ImGui::GetFontSize() * 12), ImGuiChildFlags_Borders);
        for (int i = 0; i < log_count(); i++) ImGui::TextWrapped("%s", log_get(i));
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1);
        ImGui::EndChild();
    }
}

static void status_line() {
    TrackerStatus s;
    tracker_status(&s);
    if (app.test_motion) { dot(GOOD); ImGui::TextUnformatted("Demo motion"); return; }
    switch (s.state) {
    case TS_OFF: dot(DIM); ImGui::TextUnformatted("Camera off"); break;
    case TS_OPENING: dot(WARN); ImGui::TextUnformatted("Opening the camera..."); break;
    case TS_NO_CAMERA: dot(BAD); if (s.message[0] >= 'a' && s.message[0] <= 'z') s.message[0] -= 32; ImGui::TextUnformatted(s.message[0] ? s.message : "No camera"); break;
    case TS_NO_PICTURE: dot(BAD); ImGui::Text("No picture: %s", s.message); break;
    case TS_BLACK: dot(WARN); ImGui::TextUnformatted("The picture is black. Is the camera covered or unplugged?"); break;
    case TS_NO_FACE: dot(WARN); ImGui::TextUnformatted("No face in view"); break;
    case TS_TRACKING: dot(GOOD); ImGui::TextUnformatted(app.rig && !rig_is_calibrated(app.rig) ? "Got you! Look straight ahead..." : "Following your face"); break;
    }
}
static void update_preview() {
    if (!tracker_preview(&app.preview)) return;
    Preview& p = app.preview;
    if (p.w != g_prev_w || p.h != g_prev_h || !g_prev_img.id) {
        if (g_prev_img.id) { sg_destroy_view(g_prev_view); sg_destroy_image(g_prev_img); }
        sg_image_desc d = {};
        d.usage.write_transient = true;
        d.width = p.w;
        d.height = p.h;
        d.pixel_format = SG_PIXELFORMAT_RGBA8;
        g_prev_img = sg_make_image(&d);
        sg_view_desc v = {};
        v.texture.image = g_prev_img;
        g_prev_view = sg_make_view(&v);
        g_prev_w = p.w;
        g_prev_h = p.h;
    }
    g_prev_serial = p.serial;
}

void ui_frame(int w, int h, double dt) {
    g_now += dt;
    float dpi = sapp_dpi_scale();
    float want = clampf((float)h / dpi / 620.0f, 0.8f, 1.15f); // a little smaller on small windows
    if (fabsf(want - g_scale) > 0.02f) { g_scale = want; style(g_scale); ImGui::GetStyle().FontScaleMain = g_scale; }
    simgui_frame_desc_t fd = {};
    fd.width = w;
    fd.height = h;
    fd.delta_time = dt;
    fd.dpi_scale = dpi;
    simgui_new_frame(&fd);
    g_changed = false;
    update_preview();
    if (g_prev_img.id && app.preview.w == g_prev_w && app.panel) { // transient images are rewritten every frame they are used
        sg_write_image_desc wd = {};
        wd.src.data.ptr = app.preview.rgba;
        wd.src.data.size = (size_t)(g_prev_w * g_prev_h * 4);
        wd.dst.image = g_prev_img;
        sg_write_image_transient(&wd);
    }
    ImVec2 view = ImGui::GetIO().DisplaySize;
    float pw = minf(372 * g_scale, view.x - 16), target = app.panel ? 8.0f : -pw - 24;
    g_panel_x += (target - g_panel_x) * minf(1, (float)dt * 18);
    if (fabsf(g_panel_x - target) < 0.5f) g_panel_x = target;
    if (g_panel_x > -pw) {
        ImGui::SetNextWindowPos(ImVec2(g_panel_x, 8));
        ImGui::SetNextWindowSize(ImVec2(pw, view.y - 16));
        ImGui::Begin("panel", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar);
        ImGui::PushTextWrapPos(ImGui::GetWindowWidth() - 74 * g_scale);
        status_line();
        ImGui::PopTextWrapPos();
        ImGui::SameLine(ImGui::GetWindowWidth() - 58 * g_scale);
        if (ImGui::SmallButton("Hide")) app.panel = false;
        tip("Tab shows and hides this panel");
        ImGui::Spacing();
        struct Page { const char* name; void (*fn)(); };
        static const Page pages[] = {{"Avatar", tab_avatar}, {"Face", tab_face}, {"Voice", tab_voice}, {"Motion", tab_motion}, {"Jiggle", tab_jiggle}, {"Look", tab_look}, {"OBS", tab_stream}, {"Speed", tab_speed}};
        if (app.tab >= ARRAY_LEN(pages)) app.tab %= 100;
        float gap = 5 * g_scale, bw = (ImGui::GetContentRegionAvail().x - gap * 3) / 4; // two rows of four
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
        for (int i = 0; i < ARRAY_LEN(pages); i++) {
            if (i % 4) ImGui::SameLine();
            bool on = app.tab == i;
            ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4(ACCENT.x, ACCENT.y, ACCENT.z, 0.42f) : ImVec4(1, 1, 1, 0.06f));
            if (ImGui::Button(pages[i].name, ImVec2(bw, 0))) app.tab = i;
            ImGui::PopStyleColor();
        }
        ImGui::PopStyleVar();
        ImGui::Spacing();
        ImGui::PushID(app.tab); // each page keeps its own scroll position
        ImGui::BeginChild("page", ImVec2(0, 0), ImGuiChildFlags_None);
        ImGui::Spacing();
        pages[app.tab].fn();
        ImGui::Spacing();
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::End();
    }
    const ImGuiWindowFlags card = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    float right = app.panel ? (g_panel_x + pw + view.x) / 2 : view.x / 2;
    if (app.offer_warudo && app.panel) {
        ImGui::SetNextWindowPos(ImVec2(right, view.y - 16), ImGuiCond_Always, ImVec2(0.5f, 1));
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(view.x - g_panel_x - pw - 24, FLT_MAX));
        ImGui::Begin("offer", nullptr, card);
        ImGui::TextUnformatted("You have Warudo on this PC. Bring your setup over?");
        note("Avatar, tracking, physics, pose and camera. Nothing in Warudo changes.");
        for (int i = 0; i < mini(app.warudo.scene_count, 4); i++) {
            char n[160];
            nice_name(n, sizeof n, app.warudo.scenes[i]);
            ImGui::PushID(i);
            if (ImGui::Button(n)) app_import_warudo(app.warudo.scenes[i]);
            ImGui::PopID();
            ImGui::SameLine();
        }
        if (ImGui::Button("Not now")) { app.offer_warudo = false; app.cfg.warudo_asked = true; touched(true); }
        ImGui::End();
    }
    if (app.load == LOAD_RUNNING) {
        ImGui::SetNextWindowPos(ImVec2(right, view.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::Begin("loading", nullptr, card);
        static const char* const dots[] = {".", "..", "..."};
        ImGui::Text("Opening %s%s", app.load_name, dots[(int)(g_now * 3) % 3]);
        ImGui::End();
    }
    double left = app.notice_until - time_now();
    if (left > 0 && !(app.offer_warudo && app.panel)) {
        ImGui::SetNextWindowPos(ImVec2(right, view.y - 16), ImGuiCond_Always, ImVec2(0.5f, 1));
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(maxf(view.x - g_panel_x - pw - 24, 200), FLT_MAX));
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, (float)clamp01((float)left * 2));
        ImGui::Begin("notice", nullptr, card | ImGuiWindowFlags_NoInputs);
        dot(app.notice_bad ? BAD : GOOD);
        ImGui::PushTextWrapPos(view.x * 0.5f);
        ImGui::TextUnformatted(app.notice);
        ImGui::PopTextWrapPos();
        ImGui::End();
        ImGui::PopStyleVar();
    }
    if (!app.panel && g_now - g_last_move < 2.5) { // only while the mouse moves, so it never shows on a stream
        ImGui::SetNextWindowPos(ImVec2(12, 12));
        ImGui::Begin("show", nullptr, card);
        if (ImGui::SmallButton("Settings  (Tab)")) app.panel = true;
        ImGui::End();
    }
    if (g_changed) app_mark_dirty();
    simgui_flush(); // uploads, so it has to happen outside a pass
}
void ui_draw(void) { simgui_draw(); }
float ui_pan(void) {
    float w = ImGui::GetIO().DisplaySize.x, pw = minf(372 * g_scale, w - 16);
    return w > pw * 1.6f ? clampf((g_panel_x + pw) / w * 0.5f, 0, 0.4f) : 0;
}

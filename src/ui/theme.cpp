#include "ui/theme.h"

#include <cstdlib>
#include <filesystem>
#include <string>

#include <imgui.h>

namespace palantir::ui {

namespace {
ImVec4 rgb(int hex, float a = 1.f) {
  return ImVec4(((hex >> 16) & 0xFF) / 255.f, ((hex >> 8) & 0xFF) / 255.f, (hex & 0xFF) / 255.f, a);
}

std::string fontPath(const char* file) {
  const char* windir = std::getenv("WINDIR");
  const std::filesystem::path p = std::filesystem::path(windir ? windir : "C:\\Windows") / "Fonts" / file;
  std::error_code ec;
  return std::filesystem::exists(p, ec) ? p.string() : std::string();
}
}  // namespace

void applyTheme(float fontPx, float scale) {
  ImGuiStyle& s = ImGui::GetStyle();
  ImGui::StyleColorsDark(&s);

  // Spacing: a little more air than ImGui's defaults, rounded corners.
  s.WindowPadding = ImVec2(10, 8);
  s.FramePadding = ImVec2(8, 4);
  s.ItemSpacing = ImVec2(8, 6);
  s.ItemInnerSpacing = ImVec2(6, 4);
  s.IndentSpacing = 16;
  s.ScrollbarSize = 12;
  s.GrabMinSize = 10;
  s.WindowRounding = 6;
  s.ChildRounding = 6;
  s.FrameRounding = 4;
  s.PopupRounding = 6;
  s.ScrollbarRounding = 6;
  s.GrabRounding = 3;
  s.TabRounding = 4;
  s.WindowBorderSize = 1;
  s.ChildBorderSize = 1;
  s.PopupBorderSize = 1;
  s.FrameBorderSize = 0;
  s.SeparatorTextBorderSize = 1;
  s.SeparatorTextPadding = ImVec2(8, 2);
  s.WindowTitleAlign = ImVec2(0.02f, 0.5f);

  // Colours: blue-grey panels, a clear blue for selection and what is playing
  // (the clip grid uses the same blue); warm orange stays for live and record.
  ImVec4* c = s.Colors;
  const ImVec4 accent = rgb(0x2E8CF0), accentHi = rgb(0x5AA6F5);
  c[ImGuiCol_Text] = rgb(0xE4E7EC);
  c[ImGuiCol_TextDisabled] = rgb(0x808996);
  c[ImGuiCol_WindowBg] = rgb(0x121419);
  c[ImGuiCol_ChildBg] = rgb(0x000000, 0.f);
  c[ImGuiCol_PopupBg] = rgb(0x191C23, 0.98f);
  c[ImGuiCol_Border] = rgb(0x2B303B);
  c[ImGuiCol_BorderShadow] = rgb(0x000000, 0.f);
  c[ImGuiCol_FrameBg] = rgb(0x1E222A);
  c[ImGuiCol_FrameBgHovered] = rgb(0x272D38);
  c[ImGuiCol_FrameBgActive] = rgb(0x2F3644);
  c[ImGuiCol_TitleBg] = rgb(0x15181E);
  c[ImGuiCol_TitleBgActive] = rgb(0x1B2029);
  c[ImGuiCol_TitleBgCollapsed] = rgb(0x15181E);
  c[ImGuiCol_MenuBarBg] = rgb(0x15181E);
  c[ImGuiCol_ScrollbarBg] = rgb(0x121419, 0.f);
  c[ImGuiCol_ScrollbarGrab] = rgb(0x2C323D);
  c[ImGuiCol_ScrollbarGrabHovered] = rgb(0x3A4250);
  c[ImGuiCol_ScrollbarGrabActive] = rgb(0x46505F);
  c[ImGuiCol_CheckMark] = accentHi;
  c[ImGuiCol_SliderGrab] = accent;
  c[ImGuiCol_SliderGrabActive] = accentHi;
  c[ImGuiCol_Button] = rgb(0x252B36);
  c[ImGuiCol_ButtonHovered] = rgb(0x313949);
  c[ImGuiCol_ButtonActive] = rgb(0x2A5E9C);
  c[ImGuiCol_Header] = rgb(0x1F2B3D);
  c[ImGuiCol_HeaderHovered] = rgb(0x28374E);
  c[ImGuiCol_HeaderActive] = rgb(0x2D4F7C);
  c[ImGuiCol_Separator] = rgb(0x2B303B);
  c[ImGuiCol_SeparatorHovered] = accent;
  c[ImGuiCol_SeparatorActive] = accentHi;
  c[ImGuiCol_ResizeGrip] = rgb(0x2B303B, 0.6f);
  c[ImGuiCol_ResizeGripHovered] = accent;
  c[ImGuiCol_ResizeGripActive] = accentHi;
  c[ImGuiCol_Tab] = rgb(0x181B21);
  c[ImGuiCol_TabHovered] = rgb(0x28374E);
  c[ImGuiCol_TabSelected] = rgb(0x1F2B3D);
  c[ImGuiCol_TabSelectedOverline] = accent;
  c[ImGuiCol_TabDimmed] = rgb(0x15181E);
  c[ImGuiCol_TabDimmedSelected] = rgb(0x1B2330);
  c[ImGuiCol_PlotLines] = accentHi;
  c[ImGuiCol_PlotHistogram] = accent;
  c[ImGuiCol_PlotHistogramHovered] = accentHi;
  c[ImGuiCol_TableHeaderBg] = rgb(0x1B1F27);
  c[ImGuiCol_TableBorderStrong] = rgb(0x2B303B);
  c[ImGuiCol_TableBorderLight] = rgb(0x22262F);
  c[ImGuiCol_TextSelectedBg] = rgb(0x2E8CF0, 0.35f);
  c[ImGuiCol_DragDropTarget] = rgb(0xF0A040);
  c[ImGuiCol_NavCursor] = accentHi;
  c[ImGuiCol_ModalWindowDimBg] = rgb(0x000000, 0.55f);

  if (scale > 1.01f) s.ScaleAllSizes(scale);

  // Fonts: Segoe UI for text; Segoe UI Symbol fills in arrows and shapes.
  ImGuiIO& io = ImGui::GetIO();
  const std::string text = fontPath("segoeui.ttf");
  if (text.empty()) {
    io.Fonts->AddFontDefault();
    return;
  }
  ImFontConfig cfg;
  cfg.OversampleH = 2;
  cfg.OversampleV = 1;
  static const ImWchar textRanges[] = {0x0020, 0x00FF, 0x2010, 0x2027, 0x2030, 0x205E, 0x20AC, 0x20AC, 0x2122, 0x2122, 0};
  io.Fonts->AddFontFromFileTTF(text.c_str(), fontPx * scale, &cfg, textRanges);
  if (const std::string sym = fontPath("seguisym.ttf"); !sym.empty()) {
    ImFontConfig merge;
    merge.MergeMode = true;
    merge.OversampleH = 2;
    static const ImWchar symRanges[] = {0x2190, 0x21FF, 0x2300, 0x23FF, 0x25A0, 0x25FF, 0x2600, 0x26FF, 0};
    io.Fonts->AddFontFromFileTTF(sym.c_str(), fontPx * scale, &merge, symRanges);
  }
}

}  // namespace palantir::ui

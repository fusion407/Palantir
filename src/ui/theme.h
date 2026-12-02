// Palantir's look: colours, spacing and fonts for Dear ImGui.
#pragma once

namespace palantir::ui {

// Sets the colours and spacing, and loads Segoe UI (with Segoe UI Symbol for arrows and
// shapes) at `fontPx` pixels, falling back to ImGui's built-in font when it isn't there.
// `scale` is the monitor's content scale (1 at 100 %); sizes and the font follow it.
// Call after ImGui::CreateContext() and before the renderer backend builds its fonts.
void applyTheme(float fontPx, float scale);

}  // namespace palantir::ui

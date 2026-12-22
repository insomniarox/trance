#pragma once

#include "preset.h"

// The GLSL of a preset's two shaders: the templates, the patterns of a change
// of preset, the backgrounds, and a compiled preset's code and settings put in
// their places. transitionStyles() and shaderTemplate(), in preset.h, are
// answered here too.
namespace presets {

// The feedback step's shader, with the pixel code in it, and the one that
// takes the picture to the screen, with the shade code, the post settings
// and the background.
void buildShaders(CompiledPreset &p, const expr::Program &pixel, expr::GlslScope &warpScope,
                  const expr::Program &shade, expr::GlslScope &shadeScope);

} // namespace presets

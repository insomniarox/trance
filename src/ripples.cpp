#include "ripples.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double StepsPerSecond = 120;
// A frame too long to keep up with lets the water fall behind instead of
// making the next frame longer still.
constexpr double MostSteps = 6;
// The bend comes in fast and goes out slowly, so a change can end, or be cut
// short by another, with no jolt.
constexpr double EaseIn = 0.3, EaseOut = 0.6;

// Where the change has come to, r, and how fast it is getting there, g, in
// shares of the whole a 60th of a second. The full picture is read here once
// a frame, and the steps read this.
const char *const FrontFragment = R"(
uniform sampler2D u_picture, u_front;
uniform float u_k;
in vec2 v_uv;
out vec4 o_color;
void main() {
  float now = texture(u_picture, v_uv).a;
  o_color = vec4(now, max(now - texture(u_front, v_uv).r, 0.0) / u_k, 0.0, 1.0);
}
)";

// One step of the water: r is its height, g how fast that is rising, and ba
// its slope, worked out here once for each cell rather than for every pixel
// of the screen. The slope is held: past a steepness the light would be torn
// off thin lines instead of carried along.
const char *const StepFragment = R"(
uniform sampler2D u_water, u_front;
uniform vec2 u_cell;
in vec2 v_uv;
out vec4 o_color;
vec2 at(float x, float y) { return texture(u_water, v_uv + u_cell * vec2(x, y)).rg; }
void main() {
  vec2 here = texture(u_water, v_uv).rg;
  vec2 right = at(1.0, 0.0), left = at(-1.0, 0.0), above = at(0.0, 1.0), below = at(0.0, -1.0);
  vec2 around = (4.0 * (right + left + above + below) +
                 at(1.0, 1.0) + at(-1.0, 1.0) + at(1.0, -1.0) + at(-1.0, -1.0)) / 20.0;
  // Neighbours drag each other, so the finest waves die first. Above 0.6
  // the step overshoots and the water breaks into a checkerboard.
  float speed = mix(here.g, around.g, 0.5);
  // Pulled toward its neighbours (the waves) and, weakly, toward level, and
  // struck where the change arrives.
  speed += 1.3 * (around.r - here.r) - 0.002 * here.r + 1.5 * texture(u_front, v_uv).g;
  // A change lifts the water to its highest, 4, where it stands until the
  // front has gone by: the picture bends at the front and behind it lies flat.
  speed *= 0.98621; // gone in 0.6 s: exp(-1 / (120 * 0.6))
  vec2 slope = vec2(right.r - left.r, above.r - below.r) / (4.0 * u_cell.y);
  o_color = vec4(clamp((here.r + speed) * 0.998, -4.0, 4.0), speed, slope / (1.0 + length(slope) / 2.5));
}
)";

} // namespace

const char *Ripples::frontShader() { return FrontFragment; }
const char *Ripples::stepShader() { return StepFragment; }

void Ripples::create(QOpenGLExtraFunctions *gl, unsigned frontProgram, unsigned stepProgram) {
    m_gl = gl;
    m_follow = frontProgram;
    m_step = stepProgram;
}

void Ripples::destroy() {
    for (Sheet *sheet : {&m_front[0], &m_front[1], &m_water[0], &m_water[1]}) {
        if (sheet->fbo)
            m_gl->glDeleteFramebuffers(1, &sheet->fbo);
        if (sheet->texture)
            m_gl->glDeleteTextures(1, &sheet->texture);
        *sheet = Sheet();
    }
    for (unsigned *program : {&m_follow, &m_step}) {
        if (*program)
            m_gl->glDeleteProgram(*program);
        *program = 0;
    }
    m_width = 0;
}

void Ripples::fit(double aspect) {
    const int width = std::max(2, int(std::lround(Lines * aspect)));
    if (width == m_width)
        return;
    m_width = width;
    for (Sheet *sheet : {&m_front[0], &m_front[1], &m_water[0], &m_water[1]}) {
        if (!sheet->texture) {
            m_gl->glGenTextures(1, &sheet->texture);
            m_gl->glGenFramebuffers(1, &sheet->fbo);
        }
        m_gl->glBindTexture(GL_TEXTURE_2D, sheet->texture);
        m_gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, width, Lines, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        for (const GLenum filter : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER})
            m_gl->glTexParameteri(GL_TEXTURE_2D, filter, GL_LINEAR);
        for (const GLenum wrap : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T})
            m_gl->glTexParameteri(GL_TEXTURE_2D, wrap, GL_CLAMP_TO_EDGE);
        m_gl->glBindFramebuffer(GL_FRAMEBUFFER, sheet->fbo);
        m_gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sheet->texture, 0);
    }
    still();
}

void Ripples::still() {
    // With no change under way the picture has come all the way, 1.
    for (int i = 0; i < 2; ++i) {
        m_gl->glClearColor(1, 0, 0, 1);
        m_gl->glBindFramebuffer(GL_FRAMEBUFFER, m_front[i].fbo);
        m_gl->glClear(GL_COLOR_BUFFER_BIT);
        m_gl->glClearColor(0, 0, 0, 0);
        m_gl->glBindFramebuffer(GL_FRAMEBUFFER, m_water[i].fbo);
        m_gl->glClear(GL_COLOR_BUFFER_BIT);
    }
    m_owed = 0;
}

// Draws the next of a pair of sheets from the one before and another texture.
void Ripples::turn(Sheet (&pair)[2], int &at, unsigned other) {
    m_gl->glActiveTexture(GL_TEXTURE1);
    m_gl->glBindTexture(GL_TEXTURE_2D, other);
    m_gl->glActiveTexture(GL_TEXTURE0);
    m_gl->glBindTexture(GL_TEXTURE_2D, pair[at].texture);
    at = 1 - at;
    m_gl->glBindFramebuffer(GL_FRAMEBUFFER, pair[at].fbo);
    m_gl->glDrawArrays(GL_TRIANGLES, 0, 3);
}

void Ripples::advance(double dt, bool changing, unsigned picture) {
    if (!changing && m_shown <= 0)
        return;
    if (m_shown <= 0)
        still();
    m_shown = std::clamp(m_shown + (changing ? dt / EaseIn : -dt / EaseOut), 0.0, 1.0);

    m_gl->glDisable(GL_BLEND);
    m_gl->glViewport(0, 0, m_width, Lines);
    m_gl->glUseProgram(m_follow);
    m_gl->glUniform1i(m_gl->glGetUniformLocation(m_follow, "u_front"), 0);
    m_gl->glUniform1i(m_gl->glGetUniformLocation(m_follow, "u_picture"), 1);
    m_gl->glUniform1f(m_gl->glGetUniformLocation(m_follow, "u_k"), float(dt * 60));
    turn(m_front, m_frontAt, picture);

    m_gl->glUseProgram(m_step);
    m_gl->glUniform1i(m_gl->glGetUniformLocation(m_step, "u_water"), 0);
    m_gl->glUniform1i(m_gl->glGetUniformLocation(m_step, "u_front"), 1);
    m_gl->glUniform2f(m_gl->glGetUniformLocation(m_step, "u_cell"), 1.f / float(m_width), 1.f / Lines);
    m_owed = std::min(m_owed + dt * StepsPerSecond, MostSteps);
    // The slack takes a frame's two steps whole, whatever the rounding.
    for (; m_owed >= 1 - 1e-6; m_owed -= 1)
        turn(m_water, m_waterAt, m_front[m_frontAt].texture);
}

float Ripples::strength() const { return float(m_shown * m_shown * (3 - 2 * m_shown)); }

void Ripples::bind(unsigned program, int unit) const {
    m_gl->glUniform1f(m_gl->glGetUniformLocation(program, "u_ripple"), strength());
    m_gl->glUniform1i(m_gl->glGetUniformLocation(program, "u_water"), unit);
    if (m_shown <= 0)
        return;
    m_gl->glActiveTexture(GL_TEXTURE0 + unsigned(unit));
    m_gl->glBindTexture(GL_TEXTURE_2D, texture());
    m_gl->glActiveTexture(GL_TEXTURE0);
}

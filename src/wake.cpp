#include "wake.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double StepsPerSecond = 120;
// A frame too long to keep up with lets the water fall behind instead of
// making the next frame longer still.
constexpr double MostSteps = 6;
// The transition's bend comes in fast and goes out slowly, so a change can
// end, or be cut short by another, with no jolt.
constexpr double EaseIn = 0.3, EaseOut = 0.6;
// What the layers draw is taken as its average over about the last Quick
// seconds less that over the last Slow: a thing that moves or flares strikes
// the water, and one standing still soon stops pushing. Averages over time,
// not one frame's light, as a frame's share of a moving thing depends on how
// long the frame is.
constexpr double Quick = 0.03, Slow = 0.2;

// The small sheet the full pictures are read into, once a frame: r where the
// ripples transition has come to and g how fast it is getting there, then
// the light the layers drew, b over the last moment and a over a longer one.
// All of it is per 60th of a second. One place is read for each cell: reading
// spots scattered over a full picture costs by the spot, and four a cell made
// the wake nearly twice as dear for waves a little calmer along thin lines.
const char *const FollowFragment = R"(
uniform sampler2D u_own, u_picture, u_before;
uniform float u_k, u_ring, u_layers, u_quick, u_slow;
in vec2 v_uv;
out vec4 o_color;
float f_light(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }
void main() {
  vec4 was = texture(u_own, v_uv);
  vec4 now = texture(u_picture, v_uv);
  float drawn = 0.0;
  if (u_layers > 0.0) drawn = (f_light(now.rgb) - f_light(texture(u_before, v_uv).rgb)) / u_k;
  // An average never forgets one of these, so it would dent the water for good.
  if (isnan(drawn) || isinf(drawn)) drawn = 0.0;
  o_color = vec4(now.a, u_ring * max(now.a - was.r, 0.0) / u_k, mix(was.b, drawn, u_quick), mix(was.a, drawn, u_slow));
}
)";

// One step of the water: r is its height, g how fast that is rising, and ba
// its slope, worked out here once for each cell rather than for every pixel
// of the screen. The slope is held: past a steepness the light would be torn
// off thin lines instead of carried along.
const char *const StepFragment = R"(
uniform sampler2D u_own, u_drawn;
uniform vec2 u_cell;
in vec2 v_uv;
out vec4 o_color;
vec2 at(float x, float y) { return texture(u_own, v_uv + u_cell * vec2(x, y)).rg; }
void main() {
  vec2 here = texture(u_own, v_uv).rg;
  vec2 right = at(1.0, 0.0), left = at(-1.0, 0.0), above = at(0.0, 1.0), below = at(0.0, -1.0);
  vec2 around = (4.0 * (right + left + above + below) +
                 at(1.0, 1.0) + at(-1.0, 1.0) + at(1.0, -1.0) + at(-1.0, -1.0)) / 20.0;
  vec4 drawn = texture(u_drawn, v_uv);
  // Neighbours drag each other, so the finest waves die first. Above 0.6
  // the step overshoots and the water breaks into a checkerboard.
  float speed = mix(here.g, around.g, 0.5);
  // Pulled toward its neighbours (the waves) and, weakly, toward level, and
  // struck by the transition's ring and by what the layers draw.
  speed += 1.3 * (around.r - here.r) - 0.002 * here.r;
  speed += 1.5 * drawn.g + 0.05 * clamp(drawn.b - drawn.a, -0.3, 0.3);
  // The ring lifts the water to its highest, 4, where it stands until the
  // ring has gone by: the picture bends at the ring and behind it lies flat.
  speed *= 0.98621; // gone in 0.6 s: exp(-1 / (120 * 0.6))
  vec2 slope = vec2(right.r - left.r, above.r - below.r) / (4.0 * u_cell.y);
  o_color = vec4(clamp((here.r + speed) * 0.998, -4.0, 4.0), speed, slope / (1.0 + length(slope) / 2.5));
}
)";

} // namespace

const char *Wake::followShader() { return FollowFragment; }
const char *Wake::stepShader() { return StepFragment; }

void Wake::create(QOpenGLExtraFunctions *gl, const Programs &programs) {
    m_gl = gl;
    m_programs = programs;
}

void Wake::destroy() {
    for (Sheet *sheet : {&m_drawn[0], &m_drawn[1], &m_water[0], &m_water[1], &m_before}) {
        if (sheet->fbo)
            m_gl->glDeleteFramebuffers(1, &sheet->fbo);
        if (sheet->texture)
            m_gl->glDeleteTextures(1, &sheet->texture);
        *sheet = Sheet();
    }
    for (const unsigned program : {m_programs.follow, m_programs.step})
        if (program)
            m_gl->glDeleteProgram(program);
    m_programs = Programs();
    m_width = 0;
}

void Wake::fit(double aspect) {
    const int width = std::max(2, int(std::lround(Lines * aspect)));
    if (width == m_width)
        return;
    m_width = width;
    for (Sheet *sheet : {&m_drawn[0], &m_drawn[1], &m_water[0], &m_water[1], &m_before}) {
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
    // Blank now, so the whole picture would count as drawn.
    m_hasBefore = false;
    still();
}

void Wake::still() {
    for (auto *pair : {&m_drawn, &m_water})
        for (const Sheet &sheet : *pair) {
            // With no change under way the picture has come all the way, 1.
            m_gl->glClearColor(pair == &m_drawn ? 1 : 0, 0, 0, 0);
            m_gl->glBindFramebuffer(GL_FRAMEBUFFER, sheet.fbo);
            m_gl->glClear(GL_COLOR_BUFFER_BIT);
        }
    m_owed = 0;
    m_hearing = false;
}

// Takes up a program that draws a sheet from itself and one other texture.
void Wake::use(unsigned program, const char *own, const char *other) {
    m_gl->glUseProgram(program);
    m_gl->glUniform1i(m_gl->glGetUniformLocation(program, own), 0);
    m_gl->glUniform1i(m_gl->glGetUniformLocation(program, other), 1);
    m_gl->glUniform2f(m_gl->glGetUniformLocation(program, "u_cell"), 1.f / float(m_width), 1.f / Lines);
}

// Draws the next of a pair of sheets from the one before and that texture.
void Wake::turn(Sheet (&pair)[2], int &at, unsigned other) {
    m_gl->glActiveTexture(GL_TEXTURE1);
    m_gl->glBindTexture(GL_TEXTURE_2D, other);
    m_gl->glActiveTexture(GL_TEXTURE0);
    m_gl->glBindTexture(GL_TEXTURE_2D, pair[at].texture);
    at = 1 - at;
    m_gl->glBindFramebuffer(GL_FRAMEBUFFER, pair[at].fbo);
    m_gl->glDrawArrays(GL_TRIANGLES, 0, 3);
}

unsigned Wake::before() {
    m_hasBefore = true;
    return m_before.fbo;
}

void Wake::advance(double dt, unsigned picture, bool rippling) {
    const double pictureDt = m_lastDt;
    m_lastDt = dt;
    const bool layers = m_hasBefore;
    m_hasBefore = false;
    if (!rippling && !layers && m_shown <= 0) {
        m_live = false;
        return;
    }
    if (!m_live)
        still();
    m_live = true;
    m_shown = std::clamp(m_shown + (rippling ? dt / EaseIn : -dt / EaseOut), 0.0, 1.0);

    m_gl->glDisable(GL_BLEND);
    m_gl->glViewport(0, 0, m_width, Lines);
    use(m_programs.follow, "u_own", "u_picture");
    const auto set = [&](const char *name, double value) {
        m_gl->glUniform1f(m_gl->glGetUniformLocation(m_programs.follow, name), float(value));
    };
    set("u_k", pictureDt * 60);
    set("u_ring", rippling);
    set("u_layers", layers);
    // Both averages set out from the first light they hear. From nothing, what
    // only stands there would strike the water as if it had just come.
    set("u_quick", m_hearing ? 1 - std::exp(-pictureDt / Quick) : 1);
    set("u_slow", m_hearing ? 1 - std::exp(-pictureDt / Slow) : 1);
    m_hearing = layers;
    m_gl->glUniform1i(m_gl->glGetUniformLocation(m_programs.follow, "u_before"), 2);
    m_gl->glActiveTexture(GL_TEXTURE2);
    m_gl->glBindTexture(GL_TEXTURE_2D, layers ? m_before.texture : picture);
    turn(m_drawn, m_drawnAt, picture);

    m_owed = std::min(m_owed + dt * StepsPerSecond, MostSteps);
    // The slack takes a frame's two steps whole, whatever the rounding.
    const int steps = int(m_owed + 1e-6);
    m_owed -= steps;
    use(m_programs.step, "u_own", "u_drawn");
    for (int step = 0; step < steps; ++step)
        turn(m_water, m_waterAt, m_drawn[m_drawnAt].texture);
}

float Wake::strength() const { return float(m_shown * m_shown * (3 - 2 * m_shown)); }

void Wake::bind(unsigned program, int unit) const {
    // With no sheets, as on a card that can't draw to half floats, or none in
    // use, a preset's settings for them do nothing.
    m_gl->glUniform1f(m_gl->glGetUniformLocation(program, "u_wake"), m_live ? 1.f : 0.f);
    m_gl->glUniform1f(m_gl->glGetUniformLocation(program, "u_ripple"), strength());
    m_gl->glUniform1i(m_gl->glGetUniformLocation(program, "u_water"), unit);
    if (!m_live)
        return;
    m_gl->glActiveTexture(GL_TEXTURE0 + unsigned(unit));
    m_gl->glBindTexture(GL_TEXTURE_2D, water());
    m_gl->glActiveTexture(GL_TEXTURE0);
}

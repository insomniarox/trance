#pragma once

#include <QOpenGLExtraFunctions>

// The ripples a change of preset sends through the picture. Where the new
// preset arrives it strikes a small sheet of water, and the screen pass bends
// the picture by the slope of the waves that run out from there.
//
// The picture's alpha says how far the change has come at each place (ADR
// 15), so what strikes the water is the rise of that from one frame to the
// next, and every pattern of change makes ripples of its own shape.
//
// It runs during a change and a moment after, and costs nothing otherwise.
// The waves are worked out at a fixed pace and size, so they are the same at
// any frame rate and on any screen.
class Ripples {
public:
    // The fragment shaders create() wants built.
    static const char *frontShader();
    static const char *stepShader();
    // Every call needs the GL context create() was given.
    void create(QOpenGLExtraFunctions *gl, unsigned frontProgram, unsigned stepProgram);
    void destroy();
    // Readies the water for a picture of this shape. Done before it is
    // needed: making textures as a change begins is a pause exactly there.
    void fit(double aspect);
    // One frame's worth, from the last picture finished. The one being drawn
    // would be a frame newer, but reading a picture just drawn makes the card
    // finish it there and then, which cost more than all the rest of this.
    // Leaves its own framebuffer, viewport and program bound, and needs a
    // vertex array bound.
    void advance(double dt, bool changing, unsigned picture);
    // Gives a program drawing the picture the waves to bend it by, on this
    // texture unit, which is free for other use when they are still.
    void bind(unsigned program, int unit) const;

    unsigned texture() const { return m_water[m_waterAt].texture; } // r height, g speed, ba slope
    int width() const { return m_width; }
    static constexpr int Lines = 180;

private:
    struct Sheet {
        unsigned fbo = 0, texture = 0;
    };
    void still();
    void turn(Sheet (&pair)[2], int &at, unsigned other);

    QOpenGLExtraFunctions *m_gl = nullptr;
    unsigned m_follow = 0, m_step = 0;
    Sheet m_front[2], m_water[2];
    int m_width = 0, m_frontAt = 0, m_waterAt = 0;
    double m_owed = 0;   // steps due
    double m_shown = 0;  // how far the bend has eased in, 0 to 1
};

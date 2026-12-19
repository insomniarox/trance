#pragma once

#include <QOpenGLExtraFunctions>

// What drawing leaves behind it: waves, on small sheets that the feedback step
// and the screen pass read.
//
// Two things make waves. What the layers draw does, for a preset that asks
// (rippleFlow, rippleBend), and so does the ring in which the ripples
// transition brings the next preset in.
//
// It costs nothing while no one asks. The waves are worked out at a fixed
// pace and size, so they are the same at any frame rate and on any screen.
class Wake {
public:
    // The fragment shaders create() wants built.
    struct Programs {
        unsigned follow = 0, step = 0;
    };
    static const char *followShader();
    static const char *stepShader();

    // Every call needs the GL context create() was given.
    void create(QOpenGLExtraFunctions *gl, const Programs &programs);
    void destroy();
    // Readies the sheets for a picture of this shape. Done before they are
    // needed: making textures as a change begins is a pause exactly there.
    void fit(double aspect);
    // Moves the water on by a frame, from the last picture finished and
    // whether the ripples transition is under way. The picture being drawn
    // would be a frame newer, but reading a picture just drawn makes the card
    // finish it there and then, which cost more than all the rest of this.
    // Leaves its own framebuffer, viewport and program bound, and needs a
    // vertex array bound.
    void advance(double dt, unsigned picture, bool rippling);
    // The framebuffer, width() by Lines, for the picture as it is before its
    // layers are drawn. What they draw is the finished picture less this, so
    // it is asked for, and then drawn, in every frame whose layers should
    // make waves, and in no other.
    unsigned before();
    // Gives a program drawing the picture the waves on this texture unit.
    void bind(unsigned program, int unit) const;

    float strength() const; // how much of the transition's bend shows, 0 to 1
    unsigned water() const { return m_water[m_waterAt].texture; } // r height, g speed, ba slope
    int width() const { return m_width; }
    bool live() const { return m_live; } // the last advance() had waves to move
    qint64 bytes() const { return 5 * qint64(m_width) * Lines * 8; } // five sheets of half floats
    static constexpr int Lines = 180;

private:
    struct Sheet {
        unsigned fbo = 0, texture = 0;
    };
    void still();
    void use(unsigned program, const char *own, const char *other);
    void turn(Sheet (&pair)[2], int &at, unsigned other);

    QOpenGLExtraFunctions *m_gl = nullptr;
    Programs m_programs;
    Sheet m_drawn[2], m_water[2], m_before;
    int m_width = 0, m_drawnAt = 0, m_waterAt = 0;
    bool m_live = false;       // waves may be about
    bool m_hasBefore = false;  // m_before holds the last picture's
    bool m_hearing = false;    // the averages of what the layers draw are under way
    double m_lastDt = 1.0 / 60; // how long the last picture had, which is the one read
    double m_owed = 0;         // steps due
    double m_shown = 0;        // how far the transition's bend has eased in
};

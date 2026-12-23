#pragma once

#include <QString>
#include <algorithm>
#include <vector>

#include "mesh.h"

// Turns lines, dots, sheets and meshes into triangles, see-through or solid.
// It knows nothing of OpenGL, presets or sound: it is given points and
// makes corners, which the engine hands to the card.
class Brush {
public:
    struct Point {
        float x, y, r, g, b, a;
    };
    // A point of a wireframe's sheet as the camera sees it, before
    // perspective: x right, y up, z away, and its color.
    struct SheetPoint {
        float x, y, z, r, g, b, a;
    };
    // The camera that puts a wireframe's sheet, or a mesh, on the screen.
    struct SheetView {
        float distance, size, x, y, fog, nearest, span;
        static constexpr float lens = 0.05f; // nearer than this is cut off
        bool shows(const SheetPoint &p) const { return distance + p.z >= lens; }
        Point project(const SheetPoint &p) const;
        SheetPoint cut(const SheetPoint &a, const SheetPoint &b) const;
    };
    // How a solid layer's faces are painted: black, or with amount above 0 in
    // that much of their own color, as a light standing at x, y, z falls on
    // them. The place is measured as a SheetPoint's is, from the layer's middle.
    struct Fill {
        float amount, x, y, z;
    };
    // How many floats a corner takes: place, color, how far across the
    // stroke, and where on a texture.
    static constexpr int Floats = 10;
    // The u of a vertex with no texture: far below anything a textured
    // shape reaches, whose rim goes well under 0 at a small texZoom.
    static constexpr float NoTexture = -1e6f;

    // How much of what is drawn shows, 0 to 1, and how many lines the picture
    // has, which the width of a pixel follows. The engine sets both.
    float alpha = 1;
    int height = 1;

    bool isEmpty() const { return m_used == 0; }
    int corners() const { return int(m_used / Floats); }
    const float *data() const { return m_vertices.data(); }
    void clear() { m_used = 0; }

    // Tens of thousands of times a frame, so kept to plain stores, here
    // where every caller can have it inlined. rgba must not point into
    // m_vertices, which may move.
    void vertex(float x, float y, const float *rgba, float ex, float ey, float u = NoTexture, float v = 0) {
        if (m_used + Floats > m_vertices.size())
            m_vertices.resize(std::max<size_t>(2 * m_vertices.size(), size_t(1) << 16));
        float *const into = m_vertices.data() + m_used;
        into[0] = x;
        into[1] = y;
        into[2] = rgba[0];
        into[3] = rgba[1];
        into[4] = rgba[2];
        into[5] = rgba[3] * alpha;
        into[6] = ex;
        into[7] = ey;
        into[8] = u;
        into[9] = v;
        m_used += Floats;
    }
    // A half width of 0 draws nothing. widths, when given, holds each point's
    // own half width in place of halfWidth, and there 0 is as thin as a line gets.
    void polyline(const std::vector<Point> &points, bool closed, float halfWidth,
                  const std::vector<float> *widths = nullptr);
    void dot(const Point &point, float halfSize);

    // A wireframe's sheet: rows + 1 rows of `across` points each, the nearest
    // first; style is mesh, lines, strands or dots.
    void drawSheetLines(const std::vector<SheetPoint> &grid, int rows, int across, const SheetView &view,
                        const QString &style, float halfWidth);
    // Solid, its faces painted as fill says.
    void drawSolidSheet(const std::vector<SheetPoint> &grid, int rows, int across, const SheetView &view,
                        const QString &style, float halfWidth, const Fill &fill);
    // A mesh, its corners as the camera sees them.
    void drawMeshLines(const mesh::Geometry &shape, const std::vector<SheetPoint> &points, const SheetView &view,
                       bool dots, float halfWidth);
    void drawSolidMesh(const mesh::Geometry &shape, const std::vector<SheetPoint> &points, const SheetView &view,
                       bool dots, float halfWidth, const Fill &fill);

private:
    struct SolidSheet;
    float lineHalf(float halfWidth) const;
    static void mitre(const Point &before, const Point &here, const Point &after, float halfWidth, float out[2]);
    void segment(const Point &a, const Point &b, const float aOffset[2], const float bOffset[2]);
    void sheetLine(const std::vector<SheetPoint> &grid, const SheetView &view, int first, int step, int count,
                   float half);
    void drawCellEdges(const SolidSheet &sheet, int n, int r, int c);
    void solidPiece(const SolidSheet &sheet, int a, int step);
    void solidDot(const SolidSheet &sheet, int k);
    static void orderCells(const std::vector<SheetPoint> &grid, const std::vector<char> &shown, int rows, int across,
                           std::vector<int> &order, std::vector<int> &rank);
    static void sheetMitres(const std::vector<Point> &seen, const std::vector<char> &shown, int rows, int across,
                            int step, float half, std::vector<float> &mitres);
    void meshEdge(const SheetPoint &a, const SheetPoint &b, const SheetView &view, float half);
    void meshDot(const SheetPoint &p, const SheetView &view, float halfWidth);
    static void orderFaces(const mesh::Geometry &shape, const std::vector<SheetPoint> &points, const SheetView &view,
                           std::vector<int> &order, std::vector<int> &rank);
    static void nearestFaces(const mesh::Geometry &shape, const std::vector<int> &rank, bool dots,
                             std::vector<int> &after);

    // The triangles waiting to be drawn, Floats a corner: the first m_used
    // of m_vertices, which only grows.
    std::vector<float> m_vertices;
    size_t m_used = 0;
    std::vector<Point> m_points;
};

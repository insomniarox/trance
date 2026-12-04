#include "mesh.h"

#include <QHash>
#include <algorithm>
#include <cmath>

namespace mesh {
namespace {

constexpr double Pi = 3.14159265358979;

enum Shape { Cube, Octahedron, Icosahedron, Sphere, Torus };

struct Builder {
    std::vector<double> points; // three a corner
    std::vector<std::vector<int>> faces;

    int add(double x, double y, double z) {
        points.insert(points.end(), {x, y, z});
        return int(points.size() / 3) - 1;
    }
    double distance(int a, int b) const {
        double sum = 0;
        for (int c = 0; c < 3; ++c)
            sum += (points[size_t(a * 3 + c)] - points[size_t(b * 3 + c)]) *
                   (points[size_t(a * 3 + c)] - points[size_t(b * 3 + c)]);
        return std::sqrt(sum);
    }
    // Every three corners that are each a shortest edge from the other two:
    // the faces of a solid made of equal triangles.
    void triangles() {
        const int n = int(points.size() / 3);
        double shortest = 1e9;
        for (int a = 0; a < n; ++a)
            for (int b = a + 1; b < n; ++b)
                shortest = std::min(shortest, distance(a, b));
        const auto edge = [&](int a, int b) { return distance(a, b) < shortest * 1.01; };
        for (int a = 0; a < n; ++a)
            for (int b = a + 1; b < n; ++b)
                for (int c = b + 1; c < n; ++c)
                    if (edge(a, b) && edge(b, c) && edge(a, c))
                        faces.push_back({a, b, c});
    }
    void toSphere() {
        for (size_t k = 0; k < points.size(); k += 3) {
            const double length = std::sqrt(points[k] * points[k] + points[k + 1] * points[k + 1] +
                                            points[k + 2] * points[k + 2]);
            for (int c = 0; c < 3; ++c)
                points[k + size_t(c)] /= length;
        }
    }
    // Each triangle into four, the new corners put out on the sphere.
    void subdivide() {
        QHash<quint64, int> middles;
        const auto middle = [&](int a, int b) {
            const quint64 key = quint64(std::min(a, b)) << 32 | quint64(std::max(a, b));
            const auto found = middles.constFind(key);
            if (found != middles.constEnd())
                return *found;
            const int made = add((points[size_t(a * 3)] + points[size_t(b * 3)]) / 2,
                                 (points[size_t(a * 3 + 1)] + points[size_t(b * 3 + 1)]) / 2,
                                 (points[size_t(a * 3 + 2)] + points[size_t(b * 3 + 2)]) / 2);
            middles.insert(key, made);
            return made;
        };
        std::vector<std::vector<int>> finer;
        for (const std::vector<int> &f : faces) {
            const int ab = middle(f[0], f[1]), bc = middle(f[1], f[2]), ca = middle(f[2], f[0]);
            finer.insert(finer.end(), {{f[0], ab, ca}, {f[1], bc, ab}, {f[2], ca, bc}, {ab, bc, ca}});
        }
        faces = std::move(finer);
        toSphere();
    }
};

void icosahedron(Builder &b) {
    const double phi = (1 + std::sqrt(5.0)) / 2;
    for (double s : {-1.0, 1.0})
        for (double t : {-phi, phi}) {
            b.add(0, s, t);
            b.add(s, t, 0);
            b.add(t, 0, s);
        }
    b.triangles();
    b.toSphere();
}

void cube(Builder &b) {
    for (int k = 0; k < 8; ++k)
        b.add(k & 1 ? 1 : -1, k & 2 ? 1 : -1, k & 4 ? 1 : -1);
    b.faces = {{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};
    b.toSphere();
}

void octahedron(Builder &b) {
    for (double s : {-1.0, 1.0}) {
        b.add(s, 0, 0);
        b.add(0, s, 0);
        b.add(0, 0, s);
    }
    b.triangles();
}

// Lying flat: `around` corners round the ring, `tube` round the tube.
void torus(Builder &b, std::vector<double> &normals, int around, int tube) {
    const double major = 0.7, minor = 0.3;
    for (int i = 0; i < around; ++i) {
        const double a = 2 * Pi * i / around;
        for (int j = 0; j < tube; ++j) {
            const double t = 2 * Pi * j / tube;
            const double nx = std::cos(t) * std::sin(a), ny = std::sin(t), nz = std::cos(t) * std::cos(a);
            b.add(major * std::sin(a) + minor * nx, minor * ny, major * std::cos(a) + minor * nz);
            normals.insert(normals.end(), {nx, ny, nz});
        }
    }
    for (int i = 0; i < around; ++i)
        for (int j = 0; j < tube; ++j) {
            const int next = (i + 1) % around, up = (j + 1) % tube;
            b.faces.push_back({i * tube + j, next * tube + j, next * tube + up, i * tube + up});
        }
}

} // namespace

QStringList shapeNames() { return {"cube", "octahedron", "icosahedron", "sphere", "torus"}; }

Geometry build(const QString &shape, int detail) {
    detail = std::clamp(detail, 1, 3);
    Builder b;
    std::vector<double> normals;
    switch (std::max(0, int(shapeNames().indexOf(shape)))) {
    case Octahedron:
        octahedron(b);
        break;
    case Icosahedron:
        icosahedron(b);
        break;
    case Sphere:
        icosahedron(b);
        for (int k = 0; k < detail; ++k)
            b.subdivide();
        break;
    case Torus:
        torus(b, normals, 8 * (detail + 1), 4 * (detail + 1));
        break;
    default:
        cube(b);
    }
    if (normals.empty())
        normals = b.points;

    Geometry g;
    const int n = int(b.points.size() / 3);
    double low = 1e9, high = -1e9;
    for (int k = 0; k < n; ++k) {
        low = std::min(low, b.points[size_t(k * 3 + 1)]);
        high = std::max(high, b.points[size_t(k * 3 + 1)]);
    }
    for (int k = 0; k < n; ++k) {
        const double x = b.points[size_t(k * 3)], y = b.points[size_t(k * 3 + 1)], z = b.points[size_t(k * 3 + 2)];
        for (int c = 0; c < 3; ++c) {
            g.place.push_back(float(b.points[size_t(k * 3 + c)]));
            g.normal.push_back(float(normals[size_t(k * 3 + c)]));
        }
        g.height.push_back(float((y - low) / std::max(high - low, 1e-9)));
        // 0 straight behind, 1 straight in front, the same on either side,
        // so the two halves meet without a step. A corner on the upright
        // axis is as far round one way as any other, and has the middle.
        const bool onAxis = x * x + z * z < 1e-12;
        g.around.push_back(onAxis ? 0.5f : float(std::clamp(1 - std::abs(std::atan2(x, z)) / Pi, 0.0, 1.0)));
    }
    QHash<quint64, int> edgeOf;
    g.first.push_back(0);
    for (int f = 0; f < int(b.faces.size()); ++f) {
        const std::vector<int> &face = b.faces[size_t(f)];
        g.corners.insert(g.corners.end(), face.begin(), face.end());
        g.first.push_back(int(g.corners.size()));
        for (size_t k = 0; k < face.size(); ++k) {
            const int a = face[k], c = face[(k + 1) % face.size()];
            const quint64 key = quint64(std::min(a, c)) << 32 | quint64(std::max(a, c));
            const auto found = edgeOf.constFind(key);
            if (found == edgeOf.constEnd()) {
                edgeOf.insert(key, int(g.edges.size() / 2));
                g.edges.insert(g.edges.end(), {a, c});
                g.faceOf.insert(g.faceOf.end(), {f, -1});
            } else {
                g.faceOf[size_t(*found * 2 + 1)] = f;
            }
        }
    }
    return g;
}

} // namespace mesh

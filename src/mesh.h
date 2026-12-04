#pragma once
#include <QString>
#include <QStringList>
#include <vector>

// The objects a mesh layer draws: a few solids and a torus, made once and
// kept, which the engine then pushes out by the sound, turns and draws.
namespace mesh {

// The names a preset picks a shape by, in the order of Shape.
QStringList shapeNames();

struct Geometry {
    // Each corner's place at rest and the way the sound pushes it, three
    // floats each; for the solids the two are the same, a point on the unit
    // sphere. The torus lies flat, its tube's centre a circle of 0.7.
    std::vector<float> place, normal;
    // Each corner's height on the shape, 0 at its lowest and 1 at its
    // highest, and its turn about the upright axis: 0 straight behind, 1
    // straight in front, the same on either side.
    std::vector<float> height, around;
    // The faces, each a list of corners going round it (three, four or
    // five), kept end to end; first[f] is where face f starts, and
    // first.back() is where the last one ends.
    std::vector<int> corners, first;
    // Each edge once, as two corners, and the faces on either side of it
    // (index into first), in faceOf.
    std::vector<int> edges, faceOf;

    int count() const { return int(place.size() / 3); }
    int faces() const { return int(first.size()) - 1; }
};

// The shape by name, at a detail of 1 to 3 (how finely the sphere and the
// torus are cut; the solids have none). An unknown name is the cube.
Geometry build(const QString &shape, int detail);

} // namespace mesh

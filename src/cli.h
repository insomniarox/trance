#pragma once

#include <QJsonObject>
#include <QStringList>
#include <vector>

class QImage;

// The commands that need no window: checking, rendering and listing presets,
// and steering a running Trance. `trance help` lists them.
bool isCliCommand(const QString &word);
int runCli(const QStringList &arguments);
QString cliSummary();
// The words that steer a running Trance (next, preset, quit and the rest).
QStringList steeringWords();

// What `trance info --json` prints: the requirements, the palettes, the
// layer types and the preset format's settings. docs/info.json is a copy,
// which the website reads and a test keeps current.
QJsonObject info();

// How a picture is lit: the share of its pixels with a channel at the top
// (250 of 255 or more), and its mean luminance, both 0 to 1. What
// `render --json` reports, and what the mash-up audit in the tests reads.
struct Exposure {
    double clipped = 0, mean = 0;
};
Exposure measureExposure(const QImage &image);

// What `render --audio` plays: the first `frames` stereo frames of the file,
// as 48 kHz float stereo, through ffmpeg unless it is raw .f32. Only that
// much is decoded. False with *error if it can't be read.
bool decodeAudio(const QString &path, qint64 frames, std::vector<float> *samples, QString *error);

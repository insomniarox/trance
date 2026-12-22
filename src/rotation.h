#pragma once

#include <QList>
#include <QRandomGenerator>
#include <QSet>
#include <QString>
#include <QStringList>

class Library;
struct PresetInfo;

// Which presets the changes come from, and in what order: the browser's
// filters, kept to or not, the user's lists of presets, and the rounds a
// shuffle goes in. It only chooses; showing the preset chosen is the
// Show's.
class Rotation {
public:
    // One of the user's lists: presets by name, in the order they were put
    // in. A name may be of a preset that is gone, and comes back with it.
    struct List {
        QString name;
        QStringList presets;
    };
    // The lists are kept in that file, which need not be there yet.
    explicit Rotation(const Library &library, const QString &listsFile = {});

    // The filters: a family of colors (empty for any), features a preset
    // must all have, and a list it must be in (empty for none). Kept to, the
    // changes move among those that match. Each setter keeps to what there
    // is, and says whether anything changed.
    QString color() const { return m_color; }
    QStringList features() const { return m_features; }
    QString list() const { return m_list; }
    bool keep() const { return m_keep; }
    bool setColor(const QString &family);
    bool setFeatures(const QStringList &features);
    bool setList(const QString &name);
    bool setKeep(bool keep);
    bool filtering() const { return !m_color.isEmpty() || !m_features.isEmpty() || !m_list.isEmpty(); }
    bool matches(const PresetInfo &preset) const;
    int matchCount() const;

    // Where the changes come from: the presets that match when the filters
    // are kept to and any do, otherwise all of them; either way leaving out
    // the skipped, unless that would leave none. In library order.
    QList<int> pool() const;
    // The next or the previous preset in the pool from the one named, which
    // may be outside it; -1 when there is none.
    int step(const QString &current, int direction) const;
    // A preset at random, from those the round has not shown yet, never the
    // one named; -1 when there is none.
    int random(const QString &current);
    // The one random() would give if it were asked now, and how many of the
    // pool the round has yet to show: for the debug overlay. They change
    // nothing.
    int upcoming(const QString &current) const { return draw(current).index; }
    int unshown() const;
    // That a preset of the library came on, by whatever means, so the round
    // counts it as shown.
    void shown(const QString &name);
    // A preset that opened but doesn't compile: the changes that come by
    // themselves leave it out, as they leave out a file that doesn't parse,
    // until the folder is read again (clearLeftOut), which may find it fixed.
    void leaveOut(const QString &name);
    void clearLeftOut() { m_leftOut.clear(); }

    // The lists, Favorites and Skipped first, which are always there.
    // Changes to them are written at once; false with a message when that,
    // or the change, can't be done.
    static QString favorites();
    // The presets in it never come by themselves: not on a change, nor in a
    // mash-up, unless the changes are kept to Skipped itself.
    static QString skipped();
    // A filter beside the features: the user's own presets, a copy of a
    // built-in included. A property of the preset, like a layer type, so a
    // filter, not a list: nothing to keep, make or name.
    static QString custom();
    // How many there are.
    int customCount() const;
    const QList<List> &lists() const { return m_lists; }
    // The lists a preset is in.
    QStringList listsOf(const QString &preset) const;
    bool contains(const QString &list, const QString &preset) const;
    // Puts the preset in the list, or takes it out if it is in already.
    bool toggle(const QString &list, const QString &preset, QString *error);
    bool addList(const QString &name, QString *error);
    bool renameList(const QString &from, const QString &to, QString *error);
    bool removeList(const QString &name, QString *error);
    // A preset saved under a new name keeps its place in every list; one
    // deleted for good leaves them.
    void renamed(const QString &from, const QString &to);
    void removed(const QString &preset);

private:
    // A random change worked out: the preset, and the rounds as it leaves them.
    struct Draw {
        int index = -1;
        QStringList round, lastRound;
    };
    Draw draw(const QString &current) const;
    int indexOfList(const QString &name) const;
    bool skipping(const PresetInfo &preset) const;
    // Written first, and only then the lists: one that can't be kept isn't made.
    bool keep(const QList<List> &lists, QString *error);
    bool write(const QList<List> &lists, QString *error) const;

    const Library &m_library;
    QString m_listsFile;
    QList<List> m_lists;
    QString m_color, m_list;
    QStringList m_features;
    bool m_keep = false;
    bool m_unreadable = false; // the file is there but isn't a list of lists
    QSet<QString> m_leftOut;   // by name, case folded
    // The library's presets shown in this round, in the order they were,
    // and the pool's round before. A random change shows every preset in
    // the pool once before any comes round again.
    QStringList m_round, m_lastRound;
    quint32 m_dice = QRandomGenerator::global()->generate(); // rolled for the next random change
};

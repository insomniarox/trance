#pragma once

#include <QAbstractListModel>
#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include "library.h"
#include "rotation.h"

class Catalog;
class QJSEngine;
class QQmlEngine;
class Theme;

// The presets the browser shows, as it shows them: those that match the
// filters and the search, in the library's order. A change to one preset's
// lists (a star, a skip) changes its row alone, or takes it out or puts it
// in; a new filter, search or library starts the rows over.
class PresetModel : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The catalog's presets")

public:
    enum Role {
        Name = Qt::UserRole + 1,
        Builtin,
        ShadowsBuiltin,
        Duplicate,
        Favorite,
        Skipped,
        Lists,
    };

    explicit PresetModel(const Catalog &catalog, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    // The name of the preset in that row; empty past the end.
    Q_INVOKABLE QString nameAt(int row) const;

    // The rows, worked out again from the start. Around a change to the
    // library, the first half goes before it and the second after, so
    // nothing reads rows that stand for the library as it was.
    void refill();
    void beginRefill();
    void endRefill();
    // That a preset's lists changed, by its place in the library.
    void changed(int preset);

private:
    bool shows(int preset) const;
    int presetAt(int row) const;

    const Catalog &m_catalog;
    // The library's places of the presets shown, in order.
    QList<int> m_rows;
};

// What there is to show, and what of it is picked out: the library of
// presets, the browser's filters and search, and the user's lists. QML
// reaches it as the singleton Catalog. Which preset shows, and when it
// changes, is the Show's; it asks the rotation here for the next one.
//
// Each kind of change has its own signal: the filters, the lists, the
// library, the search.
class Catalog : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(PresetModel *presets READ presets CONSTANT)
    // How many presets there are, whatever is picked out.
    Q_PROPERTY(int count READ count NOTIFY libraryChanged)
    // The browser's search: words a name must have. Not kept.
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)

    // The filters: a family of colors (empty for any), features a preset
    // must all have, and one of the user's lists it must be in. Kept to,
    // the changes move among those that match, so the filters can set a
    // mood for a while.
    Q_PROPERTY(QString filterColor READ filterColor WRITE setFilterColor NOTIFY filtersChanged)
    Q_PROPERTY(QStringList filterFeatures READ filterFeatures WRITE setFilterFeatures NOTIFY filtersChanged)
    Q_PROPERTY(QString filterList READ filterList WRITE setFilterList NOTIFY filtersChanged)
    Q_PROPERTY(bool keepToFilter READ keepToFilter WRITE setKeepToFilter NOTIFY filtersChanged)
    Q_PROPERTY(bool filtering READ filtering NOTIFY filtersChanged)
    // How many match the filters, the search aside: what the changes keep to.
    Q_PROPERTY(int matchCount READ matchCount NOTIFY matchCountChanged)

    // The lists, Favorites and Skipped first: each one's name, how many
    // presets of the library are in it, and its kind (favorites, skipped or
    // list).
    Q_PROPERTY(QVariantList presetLists READ presetLists NOTIFY listsChanged)
    Q_PROPERTY(QString favorites READ favorites CONSTANT)
    Q_PROPERTY(QString skipped READ skipped CONSTANT)

    // What the filters offer: the families of colors, each with a swatch
    // (the theme's in its own colors), and the features.
    Q_PROPERTY(QVariantList colorFamilies READ colorFamilies NOTIFY colorFamiliesChanged)
    Q_PROPERTY(QVariantList featureList READ featureList CONSTANT)
    // How many presets are the user's own: the Custom filter shows while
    // there are any.
    Q_PROPERTY(int customCount READ customCount NOTIFY libraryChanged)

public:
    // The presets in that folder besides the built-in ones, the lists in
    // that file, and the filters kept in the settings.
    Catalog(const QString &presetsFolder, const QString &listsFile, QSettings &settings, QObject *parent = nullptr);

    static void setShared(Catalog *catalog);
    static Catalog *create(QQmlEngine *, QJSEngine *);

    // The desktop theme, whose colors the theme's swatch shows.
    void setTheme(Theme *theme);

    const Library &library() const { return m_library; }
    Library &library() { return m_library; }
    Rotation &rotation() { return m_rotation; }
    const Rotation &rotation() const { return m_rotation; }
    // Writes the preset to the user's folder and returns its path; when it
    // replaces one of theirs under another name (a rename), that file goes
    // and the preset's places in the lists go with the new name. Empty,
    // with a message, when it can't be saved; saved but the old file left,
    // with a message too.
    QString save(const QJsonObject &preset, const QString &replacing, QString *error);
    // Deletes one of the user's presets, which leaves the lists.
    bool remove(const QString &name, QString *error);
    // Reads the folder again, for what changed there while Trance runs: a
    // file gone, broken or fixed, or one added by hand or by `trance new`.
    void reload();

    PresetModel *presets() { return &m_model; }
    int count() const { return int(m_library.presets().size()); }
    QString search() const { return m_search; }
    void setSearch(const QString &search);
    QString filterColor() const { return m_rotation.color(); }
    QStringList filterFeatures() const { return m_rotation.features(); }
    QString filterList() const { return m_rotation.list(); }
    bool keepToFilter() const { return m_rotation.keep(); }
    bool filtering() const { return m_rotation.filtering(); }
    int matchCount() const { return m_matchCount; }
    void setFilterColor(const QString &family);
    void setFilterFeatures(const QStringList &features);
    void setFilterList(const QString &list);
    void setKeepToFilter(bool keep);
    QVariantList presetLists() const;
    static QString favorites() { return Rotation::favorites(); }
    static QString skipped() { return Rotation::skipped(); }
    QVariantList colorFamilies() const;
    QVariantList featureList() const;
    int customCount() const { return m_rotation.customCount(); }

    // The first preset of the library, or none.
    Q_INVOKABLE QString first() const;
    Q_INVOKABLE void toggleFeature(const QString &feature);
    Q_INVOKABLE void clearFilter();
    // The user's lists. A preset goes in by name, and stays there when it
    // is renamed; a mash-up has to be saved first. False, with a notice,
    // when it can't be done.
    Q_INVOKABLE bool toggleInList(const QString &list, const QString &preset);
    Q_INVOKABLE bool toggleFavorite(const QString &preset);
    // A new list, with the preset in it when one is named.
    Q_INVOKABLE bool newList(const QString &name, const QString &preset = {});
    Q_INVOKABLE bool renameList(const QString &from, const QString &to);
    Q_INVOKABLE bool deleteList(const QString &name);

signals:
    void libraryChanged();
    void searchChanged();
    void filtersChanged();
    void matchCountChanged();
    void listsChanged();
    void colorFamiliesChanged();
    // A short message for the window to show and let fade.
    void notice(const QString &message);

private:
    // After the filters changed: kept, and the rows and count worked out again.
    void filtered(const char *key, const QVariant &value);
    void countMatches();
    // After the library changed: the rows, the count and the lists' counts.
    void libraryChanges();

    Library m_library;
    Rotation m_rotation;
    QSettings &m_settings;
    Theme *m_theme = nullptr;
    QString m_search;
    int m_matchCount = 0;
    PresetModel m_model;
};

#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include "preset.h"

class Catalog;
class QJSEngine;
class QQmlEngine;
class Theme;

// The preset showing, as a document: the copy of it being edited, what it
// was when last saved or opened, undo and redo, its problems, and its
// compiled form, which the renderer draws. QML reaches it as the singleton
// Editor.
//
// Which preset to open, and when, is up to whoever opens it (Backend): the
// Editor never asks. It says what became of its document instead, with
// documentChanged: Edited when it is the same preset changed, Replaced when
// it is another. The renderer is told the same through the document number
// of what it is given, so particles and the values formulas built up carry
// over an edit, a rename too, and never into another preset of the same name.
class Editor : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // The name it was opened as, which is the name it is listed under, and
    // whether that is one of your presets, standing in for a built-in.
    Q_PROPERTY(QString name READ name NOTIFY nameChanged)
    Q_PROPERTY(bool yours READ yours NOTIFY nameChanged)
    Q_PROPERTY(bool shadowsBuiltin READ shadowsBuiltin NOTIFY nameChanged)
    // How far the document has come: one more on every change to it, and on
    // anything that changes how it is shown (the desktop theme's colors).
    // Bindings on param() and the rest pass it, so they are asked again.
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY revisionChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY revisionChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY revisionChanged)
    Q_PROPERTY(QString presetText READ presetText NOTIFY revisionChanged)
    Q_PROPERTY(QVariantList layers READ layers NOTIFY layersChanged)
    Q_PROPERTY(QVariantList problems READ problems NOTIFY problemsChanged)
    Q_PROPERTY(QVariantMap schema READ schema CONSTANT)
    // The editor is open on it, so it holds: the changes wait, and its own
    // palette shows rather than the one picked.
    Q_PROPERTY(bool editing READ editing WRITE setEditing NOTIFY editingChanged)

public:
    enum Kind { Edited, Replaced };
    Q_ENUM(Kind)

    explicit Editor(Catalog &catalog, QObject *parent = nullptr);

    static void setShared(Editor *editor);
    static Editor *create(QQmlEngine *, QJSEngine *);
    // The desktop theme, whose colors the color previews show.
    void setTheme(Theme *theme);

    // Opens a preset as the document, under the name it is listed by. One
    // that isn't saved anywhere (a mash-up, a new one) has nothing to be
    // edited against, and the secret one can't be saved at all.
    void open(const QJsonObject &preset, const QString &name, bool saved, bool secret = false);
    // Opens a file that doesn't parse, as its text, for the JSON tab to fix:
    // the picture stays as it was until the text is a preset.
    void openBroken(const QString &path, const QString &name);

    QString name() const { return m_name; }
    bool yours() const;
    bool shadowsBuiltin() const;
    int revision() const { return m_revision; }
    bool dirty() const;
    bool canUndo() const { return !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    QString presetText() const;
    QVariantList layers() const;
    QVariantList problems() const;
    QVariantMap schema() const { return presets::schema(); }
    bool editing() const { return m_editing; }
    void setEditing(bool editing);
    bool secret() const { return m_secret; }
    // Still text that doesn't parse.
    bool broken() const { return !m_raw.isNull(); }

    QJsonObject json() const { return m_json; }
    const QList<Problem> &problemList() const { return m_problems; }
    QString engineError() const { return m_engineError; }
    // What the renderer draws: the last version of the document that
    // compiled, so typing a formula never blanks the picture, and how many
    // there have been.
    const CompiledPreset &compiled() const { return m_compiled; }
    int compiledRevision() const { return m_compiledRevision; }
    void setEngineError(const QString &error);

    // Reading and changing the document. A path is "name", "feedback.zoom",
    // "post.bloom" or "layers.2.color". The second argument is what the
    // answer depends on, for a binding to be asked again when it changes:
    // it isn't read.
    Q_INVOKABLE QVariant param(const QString &path, int revision = 0) const;
    Q_INVOKABLE bool isSet(const QString &path, int revision = 0) const;
    // Whether this differs from the preset as it was last saved or opened:
    // a setting ("post.bloom", "layers.2.color"), a layer ("layers.2"), a
    // whole section ("feedback") or a code block ("pixel").
    Q_INVOKABLE bool isEdited(const QString &path, int revision = 0) const;
    Q_INVOKABLE QString problemAt(const QString &path, const QVariantList &problems = {}) const;
    Q_INVOKABLE QString colorPreview(const QString &color, int revision = 0) const;
    Q_INVOKABLE void setParam(const QString &path, const QVariant &value);
    Q_INVOKABLE void resetParam(const QString &path);
    Q_INVOKABLE void addLayer(const QString &type);
    Q_INVOKABLE void removeLayer(int index);
    Q_INVOKABLE void moveLayer(int index, int delta);
    Q_INVOKABLE void duplicateLayer(int index);
    Q_INVOKABLE bool setPresetText(const QString &text);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    // Keeping it. Saving under a name of its own renames one of your
    // presets; saving as makes a copy and leaves the one it came from as it
    // was. Neither writes over another of your presets.
    Q_INVOKABLE bool save();
    Q_INVOKABLE bool saveAs(const QString &name);
    Q_INVOKABLE void revert();
    Q_INVOKABLE bool newPreset(const QString &name);
    // By name rather than whichever is showing, which may have changed
    // since the question was asked.
    Q_INVOKABLE bool deletePreset(const QString &name);

signals:
    void documentChanged(Editor::Kind kind);
    void nameChanged();
    void revisionChanged();
    void layersChanged();
    void problemsChanged();
    void editingChanged();
    // Written to the user's folder under that name.
    void saved(const QString &name);
    // The preset showing was deleted, and what is now at that place in the
    // library should show instead.
    void showingDeleted(int place);
    // A short message for the window to show and let fade.
    void notice(const QString &message);

private:
    // Snapshots the document before a change. Changes to the same setting
    // in quick succession (dragging a slider, typing) share one undo step.
    void pushUndo(const QString &key);
    // The document changed, and how: compiled again, and said.
    void changed(Kind kind, bool structure);
    void compile();
    bool write(bool rename);
    // Whether a preset of the user's other than the one showing has this name.
    bool takenByAnother(const QString &name) const;
    const Field *fieldAt(const QStringList &parts) const;

    Catalog &m_catalog;
    Theme *m_theme = nullptr;

    QString m_name;
    QJsonObject m_json, m_saved;
    // A file that doesn't parse, as typed so far and as it is on disk; null
    // for a preset.
    QString m_raw, m_rawSaved;
    bool m_secret = false;
    QList<QJsonObject> m_undo, m_redo;
    QString m_lastEditKey;
    QElapsedTimer m_lastEdit;
    int m_revision = 0;
    // Which document this is, for the renderer: a new number for each
    // preset opened, the same through its edits.
    quint64 m_document = 0;
    CompiledPreset m_compiled;
    int m_compiledRevision = 0;
    QList<Problem> m_problems;
    QString m_engineError;
    bool m_editing = false;
};

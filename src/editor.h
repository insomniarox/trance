#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include "preset.h"

class Catalog;
class Editor;
class QJSEngine;
class QQmlEngine;
class Theme;

// One setting of the document, as a row of the editor shows it: what it is
// worth now, whether the preset sets it at all or leaves it to its default,
// whether it differs from the saved preset, and the problem with it, each
// told apart. The Editor keeps one per path a row asked for, and says only
// what changed, so a slider tick changes one row, not every one. A path can
// be a whole layer ("layers.2") or section ("feedback"), for its edited mark.
class EditorField : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Asked of the Editor, with Editor.field(path)")
    Q_PROPERTY(QString path READ path CONSTANT)
    Q_PROPERTY(QVariant value READ value NOTIFY valueChanged)
    Q_PROPERTY(bool set READ isSet NOTIFY setChanged)
    Q_PROPERTY(bool edited READ edited NOTIFY editedChanged)
    Q_PROPERTY(QString problem READ problem NOTIFY problemChanged)
    // Whether that problem stops the preset (red), or only warns (yellow).
    Q_PROPERTY(bool error READ error NOTIFY problemChanged)

public:
    EditorField(const QString &path, Editor *editor);

    QString path() const { return m_path; }
    QVariant value() const { return m_value; }
    bool isSet() const { return m_set; }
    bool edited() const { return m_edited; }
    QString problem() const { return m_problem; }
    bool error() const { return m_error; }
    // Asks the document again, and says whatever differs.
    void refresh();

signals:
    void valueChanged();
    void setChanged();
    void editedChanged();
    void problemChanged();

private:
    const Editor &m_editor;
    QString m_path;
    QVariant m_value;
    bool m_set = false, m_edited = false, m_error = false;
    QString m_problem;
};

// The preset showing, as a document: the copy of it being edited, what it
// was when last saved or opened, undo and redo, its problems, and its
// compiled form, which the renderer draws. QML reaches it as the singleton
// Editor.
//
// Which preset to open, and when, is up to whoever opens it (the Show): the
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
    Q_PROPERTY(bool yours READ yours NOTIFY yoursChanged)
    Q_PROPERTY(bool shadowsBuiltin READ shadowsBuiltin NOTIFY yoursChanged)
    // One more each time the desktop theme's colors change, for the color
    // previews to pass to colorPreview().
    Q_PROPERTY(int themeRevision READ themeRevision NOTIFY themeRevisionChanged)
    // Changed since it was saved, what is typed in a box and not yet applied
    // included: whatever asks before the preset goes asks this.
    Q_PROPERTY(bool dirty READ dirty NOTIFY revisionChanged)
    // Said by the box with the cursor: something is typed in it that isn't
    // in the document yet. Leaving the box applies it.
    Q_PROPERTY(bool typed READ typed WRITE setTyped NOTIFY revisionChanged)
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
    // edited against, and the secret one can't be saved at all. Only one
    // from the library is yours, whatever its name: a mash-up, a file from
    // elsewhere or the secret preset named like one of your presets is not
    // that preset, and saving or deleting it never reaches your file.
    void open(const QJsonObject &preset, const QString &name, bool saved, bool secret = false,
              bool fromLibrary = false);
    // Opens a file that doesn't parse, as its text, for the JSON tab to fix:
    // the picture stays as it was until the text is a preset.
    void openBroken(const QString &path, const QString &name);

    QString name() const { return m_name; }
    // Opened from the library (or saved to it since), and still listed:
    // what H and K, Delete and the lists act on.
    bool inLibrary() const;
    bool yours() const;
    bool shadowsBuiltin() const;
    int themeRevision() const { return m_themeRevision; }
    bool dirty() const;
    bool typed() const { return m_typed; }
    void setTyped(bool typed);
    bool canUndo() const { return refused() || !m_undo.isEmpty(); }
    bool canRedo() const { return !m_redo.isEmpty(); }
    QString presetText() const;
    QVariantList layers() const;
    QVariantList problems() const;
    QVariantMap schema() const { return presets::schema(); }
    bool editing() const { return m_editing; }
    void setEditing(bool editing);
    bool secret() const { return m_secret; }
    // Opened from a file that doesn't parse, and still only that text.
    bool broken() const { return !m_rawSaved.isNull(); }

    QJsonObject json() const { return m_json; }
    const QList<Problem> &problemList() const { return m_problems; }
    QString engineError() const { return m_engineError; }
    // What the renderer draws: the last version of the document that
    // compiled, so typing a formula never blanks the picture, and how many
    // there have been.
    const CompiledPreset &compiled() const { return m_compiled; }
    int compiledRevision() const { return m_compiledRevision; }
    // Whether a version of this document is what is drawn: not when it
    // has never compiled since it was opened, as the picture is then still
    // the one before.
    bool drawn() const { return m_compiled.document == m_document; }
    // The first error in it, if any.
    QString firstError() const;
    void setEngineError(const QString &error);

    // A setting of the document as a row shows it, by its path: "name",
    // "feedback.zoom", "post.bloom", "layers.2.color", or a whole layer or
    // section. The same object each time; it lives as long as the Editor.
    Q_INVOKABLE EditorField *field(const QString &path);

    // Reading the document, as the fields do.
    QVariant param(const QString &path) const;
    bool isSet(const QString &path) const;
    // Whether this differs from the preset as it was last saved or opened:
    // a setting ("post.bloom", "layers.2.color"), a layer ("layers.2"), a
    // whole section ("feedback") or a code block ("pixel").
    bool isEdited(const QString &path) const;
    QString problemAt(const QString &path) const;
    bool problemIsErrorAt(const QString &path) const;
    // What a color in a preset looks like, the theme's named ones in the
    // desktop's colors. The second argument is what that depends on, for a
    // binding to be asked again when it changes: it isn't read.
    Q_INVOKABLE QString colorPreview(const QString &color, int themeRevision = 0) const;
    // Changing it.
    Q_INVOKABLE void setParam(const QString &path, const QVariant &value);
    Q_INVOKABLE void resetParam(const QString &path);
    Q_INVOKABLE void addLayer(const QString &type);
    Q_INVOKABLE void removeLayer(int index);
    Q_INVOKABLE void moveLayer(int index, int delta);
    Q_INVOKABLE void duplicateLayer(int index);
    Q_INVOKABLE bool setPresetText(const QString &text);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();

    // Keeping it. Saving under a name typed in the Name box renames one of
    // your presets; under one that came with the JSON tab's text, as a
    // preset pasted there has, it is a preset beside it, and so is saving
    // as. None writes over another of your presets.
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
    void yoursChanged();
    void revisionChanged();
    void themeRevisionChanged();
    void layersChanged();
    // Before layersChanged on an edit of the same preset: for each layer
    // now, where it was before, or -1 for one that is new. A layer is known
    // by what is in it; one that changed is still the one in its place
    // among those that did. The editor's cards keep their folding by it.
    void layersRearranged(const QVariantList &from);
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
    // The JSON tab holds text that doesn't parse, beside the preset it was
    // typed from, which goes on as it is until the text is put right, undone
    // or reverted.
    bool refused() const { return !m_raw.isNull() && !broken(); }
    // Whether it can't be written as it stands, said if so.
    bool unfinished();
    // Snapshots the document before a change. Changes to the same setting
    // in quick succession (dragging a slider, typing) share one undo step.
    void pushUndo(const QString &key);
    // The document changed, and how: compiled again, and said. One setting
    // changed is that field and the layer and section it is in; anything
    // more is every field.
    void changed(Kind kind, bool structure, const QString &path = {});
    void refreshFields(const QString &path = {});
    // Compiles the document, and says the problems that changed.
    void compile();
    void setProblems(const QList<Problem> &problems);
    bool write(const QJsonObject &preset, bool rename);
    // The file the preset showing came from, as it is now; null if it isn't
    // one of the user's.
    QByteArray fileNow() const;
    // Whether a preset of the user's other than the one showing has this name.
    bool takenByAnother(const QString &name) const;
    const Field *fieldAt(const QStringList &parts) const;

    Catalog &m_catalog;
    Theme *m_theme = nullptr;

    QString m_name;
    QJsonObject m_json, m_saved;
    // The layers as they were at the last change, for layersRearranged.
    QJsonArray m_shownLayers;
    // The JSON tab's text while it doesn't parse, null when it does; and that
    // of a file that doesn't, as it is on disk, null for a preset.
    QString m_raw, m_rawSaved;
    // Its file as it was opened, saved, or last warned about.
    QByteArray m_file;
    bool m_typed = false;
    bool m_secret = false;
    bool m_fromLibrary = false;
    // The JSON tab's text brought a name of its own: it may be another
    // preset altogether, so saving it leaves the file of this one alone.
    bool m_nameFromText = false;
    QList<QJsonObject> m_undo, m_redo;
    QString m_lastEditKey;
    QElapsedTimer m_lastEdit;
    int m_themeRevision = 0;
    QHash<QString, EditorField *> m_fields;
    // Which document this is, for the renderer: a new number for each
    // preset opened, the same through its edits.
    quint64 m_document = 0;
    CompiledPreset m_compiled;
    int m_compiledRevision = 0;
    QList<Problem> m_problems;
    QString m_engineError;
    bool m_editing = false;
};

#pragma once
#include "BuildingAudio.h"
#include "core/StructureModel.h"
#include <QFutureWatcher>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <optional>
class Editor;
class StructureEditor : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString assetId READ assetId NOTIFY changed)
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    Q_PROPERTY(QString tool READ tool WRITE setTool NOTIFY changed)
    Q_PROPERTY(QVariantMap options READ options NOTIFY changed)
    Q_PROPERTY(bool modified READ modified NOTIFY changed)
    Q_PROPERTY(bool anyModified READ anyModified NOTIFY changed)
  public:
    explicit StructureEditor(Editor *owner);
    ~StructureEditor() override;
    QString assetId() const { return m_id; }
    QString tool() const { return m_tool; }
    void setTool(const QString &tool);
    QVariantMap options() const { return m_options; }
    Q_INVOKABLE void setOption(const QString &key, const QVariant &value);
    QVariantMap state() const;
    bool modified() const;
    bool anyModified() const;
    Q_INVOKABLE bool open(const QString &id);
    Q_INVOKABLE QString create(const QString &name, const QString &category);
    Q_INVOKABLE bool command(const QString &action, const QVariantMap &data = QVariantMap());
    Q_INVOKABLE bool save();
    Q_INVOKABLE bool saveAs(const QString &name);
    Q_INVOKABLE bool saveAll();
    Q_INVOKABLE void discard(const QString &id);
    Q_INVOKABLE void discardAll();
    Q_INVOKABLE bool isModified(const QString &id) const;
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void selectFromUi(const QString &id);
    bool gestureActive() const { return bool(m_gesture) || bool(m_boxGesture); }
    uint64_t revision() const { return m_revision; }
    Q_INVOKABLE void select(const QString &id, bool toggle = false);
    Q_INVOKABLE void beginGesture();
    Q_INVOKABLE void endGesture(bool cancel = false);
    void previewTransform(const QVariantMap &delta);
    bool transform(QVector3D &position, QVector3D &rotation, QVector3D &scale) const;
    QVector3D worldOffset() const;
    QVector3D editingPivot() const;
    const wb::StructureAsset *asset() const;
    std::vector<wb::CaveMarker> markers() const;
    QStringList selected() const { return m_selected; }
    void selectAt(QVector3D point, bool toggle);
    void selectCells(const std::vector<QVector3D> &points, bool toggle = false);
    struct SelectionBox {
        QString id;
        QVector3D position, size;
        bool operator==(const SelectionBox &) const = default;
    };
    const std::vector<SelectionBox> &selectionBoxes() const { return m_boxes; }
    Q_INVOKABLE bool selectionBox(const QString &action, const QVariantMap &data = {});
    Q_INVOKABLE void clearSelectionBoxes();
    Q_INVOKABLE void beginBoxGesture();
    Q_INVOKABLE void endBoxGesture(bool cancel = false);
    bool resizePart(const QString &id, QVector3D position, QVector3D size);
    bool editBlock(QVector3D point, bool remove);
    void selectParts(const QStringList &ids, bool append);
    const std::vector<wb::StructureBlock> &selectedCells() const { return m_cells; }
    QVector3D selectionNormal() const { return m_normal; }
    void setSelectionNormal(QVector3D normal) { m_normal = normal; }
    void drawBegin(QVector3D point, bool subtract = false);
    void setDrawOperation(bool subtract);
    void drawMove(QVector3D point);
    void constrainDraw(bool enabled) { m_drawConstrained = enabled; }
    wb::StructurePart drawingPart() const;
    void drawEnd(bool cancel = false);
    bool drawing() const { return m_drawing; }
    bool drawingReplace() const { return m_drawReplace; }
    QVector3D drawStart() const { return m_drawStart; }
    QVector3D drawCurrent() const { return m_drawCurrent; }
    float drawHeight() const { return m_drawHeight; }
    void setDrawHeight(int height);
    Q_INVOKABLE void checkClosure();
  signals:
    void assetOpened(const QString &id);
    void changed();
    void previewChanged();

  private:
    struct Snapshot {
        wb::StructureAsset asset;
        std::vector<wb::CaveMarker> markers;
        bool operator==(const Snapshot &) const = default;
    };
    struct History {
        Snapshot snapshot;
        std::vector<SelectionBox> boxes;
        QString activeBox;
        std::vector<wb::StructureBlock> cells;
        QStringList selected;
    };
    struct Draft {
        Snapshot current, saved;
        std::vector<History> undo, redo;
        QVector3D center;
        QString path;
    };
    Editor *m_owner;
    BuildingAudio m_audio;
    QMap<QString, Draft> m_drafts;
    QString m_id, m_tool = "select";
    QStringList m_selected;
    std::vector<wb::StructureBlock> m_cells;
    std::vector<SelectionBox> m_boxes;
    QString m_activeBox;
    QVector3D m_normal{0, 1, 0};
    QVariantMap m_options{{"shape", "cuboid"},
                          {"blockShape", "block"},
                          {"height", 4},
                          {"sides", 6},
                          {"sound", true},
                          {"boxHeight", 4},
                          {"width", 4},
                          {"depth", 4},
                          {"state", "minecraft:stone"},
                          {"hollow", false},
                          {"frame", false},
                          {"replace", false},
                          {"stepDepth", 2},
                          {"thickness", 1},
                          {"subtract", false},
                          {"selectionMode", "part"},
                          {"through", false},
                          {"pushDistance", 1},
                          {"clipHeight", 384},
                          {"count", 3},
                          {"spacing", 5},
                          {"rotationStep", 15}};
    std::optional<Snapshot> m_gesture;
    bool m_gestureEvaluated = false;
    std::optional<History> m_boxGesture, m_gestureHistory;
    int m_drawHeight = 1;
    bool m_drawing = false, m_drawSubtract = false, m_drawReplace = false;
    bool m_drawConstrained = false;
    QVector3D m_drawStart, m_drawCurrent;
    QString m_selectionPart;
    uint64_t m_revision = 0, m_checkRevision = 0;
    QString m_checkId;
    QFutureWatcher<wb::CaveAnalysis> m_check;
    QTimer m_checkTimer;
    QVariantMap m_analysis{{"status", "pending"}};
    History history() const;
    void pushHistory();
    void restoreHistory(const History &entry);
    bool apply(Snapshot candidate, bool rebuild = true, const QString &preferredPart = {});
    void refresh(bool geometry = true);
    void preview();
    void invalidate();
    Draft *draft();
    const Draft *draft() const;
    bool fail(const QString &error);
    QString extractCells(Snapshot &snapshot, bool remove, bool copy);
};

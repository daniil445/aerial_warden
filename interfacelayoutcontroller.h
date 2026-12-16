#pragma once
#include <QObject>
#include <QMap>
#include <QPointer>
#include <QRect>
#include <QString>

class QWidget;
class LayoutEditorOverlay;

class InterfaceLayoutController : public QObject
{
    Q_OBJECT
public:
    explicit InterfaceLayoutController(QWidget *surface, QObject *parent=nullptr);
    ~InterfaceLayoutController() override;
    void registerBlock(QString key, QWidget *widget, QString title, int hAnchor=0, int vAnchor=0,
                       QSize aspectRatio=QSize());
    void setBlockWidget(const QString &key, QWidget *widget);
    void setEditing(bool editing);
    bool isEditing() const { return m_editing; }
    void selectBlock(const QString &key);
    QString selectedBlock() const { return m_selected; }
    int horizontalAnchor(const QString &key) const;
    int verticalAnchor(const QString &key) const;
    bool scaleWithWindow(const QString &key) const;
    void setAnchors(const QString &key, int horizontal, int vertical);
    void setScaleWithWindow(const QString &key, bool enabled);
    void apply();
    void reset();
signals:
    void selectionChanged(QString key);
    void blockChanged(QString key);
    void editingChanged(bool editing);
    void layoutChanged();
    void resetRequested();
protected:
    bool eventFilter(QObject *object, QEvent *event) override;
private:
    friend class LayoutEditorOverlay;
    struct Block {
        QPointer<QWidget> widget;
        QString title;
        QSize initialSize, initialMinimum, initialMaximum, aspectRatio;
        int horizontal=0, vertical=0, defaultHorizontal=0, defaultVertical=0;
        bool custom=false, scale=false, pendingReset=false;
        double offsetX=0, offsetY=0, relativeWidth=0, relativeHeight=0;
        QSize fixedSize;
    };
    QRect geometry(const Block &block) const;
    QSize minimumSize(const Block &block) const;
    QSize constrainedSize(const Block &block, QSize desired, QSize bounds=QSize()) const;
    QRect resized(const Block &block, QRect initial, QPoint delta, int edges) const;
    void place(Block &block, QRect rectangle, bool sizeConstrained=false);
    void capture(const QString &key);
    void save(const QString &key);
    void refreshOverlay();
    QPointer<QWidget> m_surface;
    QPointer<LayoutEditorOverlay> m_overlay;
    QMap<QString,Block> m_blocks;
    QString m_settingsFile, m_selected;
    bool m_editing=false;
};

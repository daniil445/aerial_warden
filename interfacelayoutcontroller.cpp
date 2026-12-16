#include "interfacelayoutcontroller.h"
#include <QApplication>
#include <QEvent>
#include <QFileInfo>
#include <QGroupBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QWidget>
#include <cmath>

namespace {
double anchor(int value) { return qBound(0,value,2)*0.5; }
QString prefix(const QString &key) { return "interface/layout/"+key+"/"; }
bool collapsed(QWidget *widget) {
    auto *group=qobject_cast<QGroupBox*>(widget);
    return group&&group->isCheckable()&&!group->isChecked()
        &&group->property("collapseBehaviorInstalled").toBool();
}
}

class LayoutEditorOverlay final : public QWidget
{
public:
    LayoutEditorOverlay(QWidget *parent,InterfaceLayoutController *controller)
        : QWidget(parent), owner(controller) {
        setObjectName("interface_layout_overlay");
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        hide();
    }
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(),QColor(10,18,30,35));
        for (auto it=owner->m_blocks.cbegin();it!=owner->m_blocks.cend();++it) {
            if (!it->widget || it->widget->isHidden()) continue;
            const QRect r=owner->geometry(*it);
            const bool selected=it.key()==owner->m_selected;
            const QColor color=selected?QColor("#FFCC55"):QColor("#58A6FF");
            painter.setPen(QPen(color,selected?2:1,Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(r.adjusted(1,1,-1,-1));
            const QRect text(r.topLeft()+QPoint(5,5),QSize(qMax(20,r.width()-10),23));
            painter.fillRect(text,QColor(0,0,0,175));
            painter.drawText(text.adjusted(4,0,-4,0),Qt::AlignVCenter,it->title);
            if (selected) for (QPoint corner : {r.topLeft(),r.topRight(),r.bottomLeft(),r.bottomRight()})
                painter.fillRect(QRect(corner-QPoint(4,4),QSize(8,8)),color);
        }
    }
    bool event(QEvent *event) override {
        if (event->type()==QEvent::Hide || event->type()==QEvent::UngrabMouse
            || event->type()==QEvent::WindowDeactivate) active.clear();
        if (event->type()==QEvent::Wheel || event->type()==QEvent::ContextMenu) {
            event->accept(); return true;
        }
        return QWidget::event(event);
    }
    void mousePressEvent(QMouseEvent *event) override {
        event->accept();
        if (event->button()!=Qt::LeftButton) return;
        const QPoint p=event->position().toPoint();
        QString hit;
        // The selected frame wins where panels overlap.
        if (owner->m_blocks.contains(owner->m_selected)) {
            const auto &selected=owner->m_blocks[owner->m_selected];
            if (selected.widget && !selected.widget->isHidden()
                && owner->geometry(selected).adjusted(-5,-5,5,5).contains(p)) hit=owner->m_selected;
        }
        if (hit.isEmpty()) for (auto it=owner->m_blocks.cbegin();it!=owner->m_blocks.cend();++it)
            if (it->widget && !it->widget->isHidden() && owner->geometry(*it).contains(p)) hit=it.key();
        if (hit.isEmpty()) return;
        owner->selectBlock(hit);
        active=hit;
        start=p;
        initial=owner->geometry(owner->m_blocks[hit]);
        edges=0;
        if (qAbs(p.x()-initial.left())<=8) edges|=1;
        if (qAbs(p.x()-initial.right())<=8) edges|=2;
        if (qAbs(p.y()-initial.top())<=8) edges|=4;
        if (qAbs(p.y()-initial.bottom())<=8) edges|=8;
        if (collapsed(owner->m_blocks[hit].widget)) edges=0;
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        event->accept();
        if (active.isEmpty() || !(event->buttons()&Qt::LeftButton)) return;
        QRect r=initial;
        const QPoint d=event->position().toPoint()-start;
        const QSize minimum=owner->minimumSize(owner->m_blocks[active]);
        if (!edges) r.translate(d);
        else if (!owner->m_blocks[active].aspectRatio.isEmpty())
            r=owner->resized(owner->m_blocks[active],initial,d,edges);
        else {
            if (edges&1) r.setLeft(qMin(initial.right()-minimum.width()+1,initial.left()+d.x()));
            if (edges&2) r.setRight(qMax(initial.left()+minimum.width()-1,initial.right()+d.x()));
            if (edges&4) r.setTop(qMin(initial.bottom()-minimum.height()+1,initial.top()+d.y()));
            if (edges&8) r.setBottom(qMax(initial.top()+minimum.height()-1,initial.bottom()+d.y()));
        }
        owner->place(owner->m_blocks[active],r,edges&&!owner->m_blocks[active].aspectRatio.isEmpty());
        owner->capture(active);
        emit owner->blockChanged(active);
        emit owner->layoutChanged();
        update();
    }
    void mouseReleaseEvent(QMouseEvent *event) override {
        event->accept();
        if (event->button()!=Qt::LeftButton) return;
        if (!active.isEmpty()) owner->save(active);
        active.clear();
    }
private:
    InterfaceLayoutController *owner;
    QString active;
    QPoint start;
    QRect initial;
    int edges=0;
};

InterfaceLayoutController::InterfaceLayoutController(QWidget *surface,QObject *parent)
    : QObject(parent),m_surface(surface) {
    QSettings settings("config.ini",QSettings::IniFormat);
    setObjectName("interface_layout_controller");
    m_settingsFile=QFileInfo(settings.fileName()).absoluteFilePath();
    if (surface) {
        m_overlay=new LayoutEditorOverlay(surface,this);
        surface->installEventFilter(this);
    }
}
InterfaceLayoutController::~InterfaceLayoutController() { delete m_overlay.data(); }

void InterfaceLayoutController::registerBlock(QString key,QWidget *widget,QString title,int h,int v,QSize aspectRatio) {
    if (!widget || m_blocks.contains(key)) return;
    Block b;
    b.widget=widget; b.title=title; b.initialSize=widget->size();
    b.initialMinimum=widget->minimumSize(); b.initialMaximum=widget->maximumSize();
    if (aspectRatio.width()>0&&aspectRatio.height()>0) {
        b.aspectRatio=aspectRatio;
        b.initialSize=constrainedSize(b,b.initialSize);
    }
    b.horizontal=b.defaultHorizontal=qBound(0,h,2); b.vertical=b.defaultVertical=qBound(0,v,2);
    QSettings s(m_settingsFile,QSettings::IniFormat); const QString p=prefix(key);
    if (s.value(p+"custom",false).toBool()) {
        b.horizontal=qBound(0,s.value(p+"anchorH",h).toInt(),2);
        b.vertical=qBound(0,s.value(p+"anchorV",v).toInt(),2);
        b.scale=s.value(p+"scaleWithWindow",false).toBool();
        b.offsetX=s.value(p+"offsetX").toDouble(); b.offsetY=s.value(p+"offsetY").toDouble();
        b.relativeWidth=s.value(p+"relativeWidth").toDouble(); b.relativeHeight=s.value(p+"relativeHeight").toDouble();
        b.fixedSize=QSize(s.value(p+"width").toInt(),s.value(p+"height").toInt());
        b.custom=std::isfinite(b.offsetX)&&std::isfinite(b.offsetY)&&qAbs(b.offsetX)<=2&&qAbs(b.offsetY)<=2
            &&std::isfinite(b.relativeWidth)&&std::isfinite(b.relativeHeight)
            &&b.relativeWidth>0&&b.relativeWidth<=2&&b.relativeHeight>0&&b.relativeHeight<=2
            &&b.fixedSize.width()>0&&b.fixedSize.height()>0&&b.fixedSize.width()<=100000&&b.fixedSize.height()<=100000;
    }
    m_blocks.insert(key,b);
    if (m_selected.isEmpty()) selectBlock(key);
}
void InterfaceLayoutController::setBlockWidget(const QString &key,QWidget *widget) {
    if (!m_blocks.contains(key)) return;
    auto &b=m_blocks[key]; if (b.widget==widget) return;
    if (b.widget&&!collapsed(b.widget)) { b.widget->setMinimumSize(b.initialMinimum); b.widget->setMaximumSize(b.initialMaximum); }
    b.widget=widget;
    if (!widget) { refreshOverlay(); return; }
    b.initialMinimum=widget->minimumSize(); b.initialMaximum=widget->maximumSize();
    if (b.custom) apply();
    else if (!b.aspectRatio.isEmpty()) place(b,QRect(geometry(b).topLeft(),b.initialSize));
}
QRect InterfaceLayoutController::geometry(const Block &b) const {
    return b.widget&&m_surface?QRect(b.widget->mapTo(m_surface,QPoint()),b.widget->size()):QRect();
}
QSize InterfaceLayoutController::minimumSize(const Block &b) const {
    if (!b.widget||!m_surface) return QSize(1,1);
    return b.initialMinimum.expandedTo(b.widget->minimumSizeHint()).expandedTo(QSize(24,24)).boundedTo(m_surface->size());
}
QSize InterfaceLayoutController::constrainedSize(const Block &b,QSize desired,QSize bounds) const {
    if (bounds.isEmpty()) bounds=m_surface?m_surface->size():desired;
    if (b.aspectRatio.isEmpty()) return desired.expandedTo(minimumSize(b)).boundedTo(bounds);
    const double rw=b.aspectRatio.width(), rh=b.aspectRatio.height();
    const QSize minimum=minimumSize(b);
    const double maximum=qMin(bounds.width()/rw,bounds.height()/rh);
    const double least=qMax(minimum.width()/rw,minimum.height()/rh);
    const double wanted=qMin(desired.width()/rw,desired.height()/rh);
    const double factor=qMin(maximum,qMax(least,wanted));
    return QSize(qMax(1,qRound(rw*factor)),qMax(1,qRound(rh*factor))).boundedTo(bounds);
}
QRect InterfaceLayoutController::resized(const Block &b,QRect initial,QPoint delta,int edges) const {
    const bool horizontal=edges&3, vertical=edges&12;
    const bool widthDriven=horizontal&&(!vertical||qAbs(double(delta.x())/initial.width())>=qAbs(double(delta.y())/initial.height()));
    const double ratio=double(b.aspectRatio.width())/b.aspectRatio.height();
    const double width=qMax(1,initial.width()+((edges&1)?-delta.x():delta.x()));
    const double height=qMax(1,initial.height()+((edges&4)?-delta.y():delta.y()));
    const QSize desired=widthDriven?QSize(qRound(width),qRound(width/ratio)):QSize(qRound(height*ratio),qRound(height));
    const double cx=initial.x()+initial.width()/2.0, cy=initial.y()+initial.height()/2.0;
    const QSize bounds=m_surface->size();
    const int maxWidth=horizontal?((edges&1)?initial.x()+initial.width():bounds.width()-initial.x()):int(std::floor(2*qMin(cx,bounds.width()-cx)));
    const int maxHeight=vertical?((edges&4)?initial.y()+initial.height():bounds.height()-initial.y()):int(std::floor(2*qMin(cy,bounds.height()-cy)));
    const QSize size=constrainedSize(b,desired,QSize(qMax(1,maxWidth),qMax(1,maxHeight)));
    const int x=horizontal?((edges&1)?initial.x()+initial.width()-size.width():initial.x()):qRound(cx-size.width()/2.0);
    const int y=vertical?((edges&4)?initial.y()+initial.height()-size.height():initial.y()):qRound(cy-size.height()/2.0);
    return QRect(QPoint(x,y),size);
}
void InterfaceLayoutController::place(Block &b,QRect r,bool sizeConstrained) {
    if (!b.widget||!m_surface||m_surface->size().isEmpty()) return;
    const QSize bounds=m_surface->size();
    if (collapsed(b.widget)) {
        const QPoint origin(qBound(0,r.x(),qMax(0,bounds.width()-b.widget->width())),
                            qBound(0,r.y(),qMax(0,bounds.height()-b.widget->height())));
        if (auto *parent=b.widget->parentWidget()) b.widget->move(parent->mapFrom(m_surface,origin));
        b.widget->raise();
        return;
    }
    if (!sizeConstrained) r.setSize(constrainedSize(b,r.size()));
    r.moveLeft(qBound(0,r.x(),bounds.width()-r.width())); r.moveTop(qBound(0,r.y(),bounds.height()-r.height()));
    b.widget->setMaximumSize(QWIDGETSIZE_MAX,QWIDGETSIZE_MAX);
    b.widget->setMinimumSize(minimumSize(b).boundedTo(r.size()));
    QWidget *parent=b.widget->parentWidget();
    if (parent) r.moveTopLeft(parent->mapFrom(m_surface,r.topLeft()));
    b.widget->setGeometry(r);
    b.widget->raise();
}
void InterfaceLayoutController::capture(const QString &key) {
    if (!m_surface||m_surface->size().isEmpty()||!m_blocks.contains(key)) return;
    auto &b=m_blocks[key]; QRect r=geometry(b); if (r.isEmpty()) return;
    if (!b.aspectRatio.isEmpty()&&!collapsed(b.widget)
        &&qAbs(double(r.width())*b.aspectRatio.height()-double(r.height())*b.aspectRatio.width())
            >qMax(b.aspectRatio.width(),b.aspectRatio.height())) { place(b,r); r=geometry(b); }
    const QSize size=m_surface->size();
    const bool folded=collapsed(b.widget);
    if (!folded || !b.custom) {
        b.fixedSize=folded?b.initialSize:r.size();
        b.relativeWidth=double(b.fixedSize.width())/size.width();
        b.relativeHeight=double(b.fixedSize.height())/size.height();
    }
    b.custom=true; b.pendingReset=false;
    b.offsetX=(r.x()-(size.width()-r.width())*anchor(b.horizontal))/size.width();
    b.offsetY=(r.y()-(size.height()-r.height())*anchor(b.vertical))/size.height();
}
void InterfaceLayoutController::save(const QString &key) {
    if (!m_blocks.contains(key)) return;
    const auto &b=m_blocks[key]; if (!b.custom) return;
    QSettings s(m_settingsFile,QSettings::IniFormat); const QString p=prefix(key);
    s.setValue(p+"custom",true); s.setValue(p+"anchorH",b.horizontal); s.setValue(p+"anchorV",b.vertical);
    s.setValue(p+"scaleWithWindow",b.scale); s.setValue(p+"offsetX",b.offsetX); s.setValue(p+"offsetY",b.offsetY);
    s.setValue(p+"relativeWidth",b.relativeWidth); s.setValue(p+"relativeHeight",b.relativeHeight);
    s.setValue(p+"width",b.fixedSize.width()); s.setValue(p+"height",b.fixedSize.height());
}
void InterfaceLayoutController::setEditing(bool editing) {
    if (m_editing==editing) return;
    m_editing=editing; if (!editing) for (auto it=m_blocks.cbegin();it!=m_blocks.cend();++it) save(it.key());
    refreshOverlay(); emit editingChanged(editing);
}
void InterfaceLayoutController::selectBlock(const QString &key) {
    if (!m_blocks.contains(key)||m_selected==key) return;
    m_selected=key; refreshOverlay(); emit selectionChanged(key);
}
int InterfaceLayoutController::horizontalAnchor(const QString &key) const { return m_blocks.value(key).horizontal; }
int InterfaceLayoutController::verticalAnchor(const QString &key) const { return m_blocks.value(key).vertical; }
bool InterfaceLayoutController::scaleWithWindow(const QString &key) const { return m_blocks.value(key).scale; }
void InterfaceLayoutController::setAnchors(const QString &key,int h,int v) {
    if (!m_blocks.contains(key)) return;
    auto &b=m_blocks[key]; b.horizontal=qBound(0,h,2); b.vertical=qBound(0,v,2);
    capture(key); save(key); refreshOverlay(); emit blockChanged(key); emit layoutChanged();
}
void InterfaceLayoutController::setScaleWithWindow(const QString &key,bool enabled) {
    if (!m_blocks.contains(key)) return;
    m_blocks[key].scale=enabled; capture(key); save(key); emit blockChanged(key); emit layoutChanged();
}
void InterfaceLayoutController::apply() {
    if (!m_surface||m_surface->size().isEmpty()) return;
    const QSize s=m_surface->size();
    for (auto it=m_blocks.begin();it!=m_blocks.end();++it) {
        auto &b=*it; if (!b.widget) continue;
        if (b.pendingReset&&!collapsed(b.widget)) {
            b.widget->setMinimumSize(b.initialMinimum); b.widget->setMaximumSize(b.initialMaximum);
            b.widget->resize(b.initialSize); b.pendingReset=false;
        }
        if (!b.custom) continue;
        const QSize desired=b.scale?QSize(qRound(s.width()*b.relativeWidth),qRound(s.height()*b.relativeHeight)):b.fixedSize;
        const QSize size=collapsed(b.widget)?b.widget->size():constrainedSize(b,desired);
        place(b,QRect(QPoint(qRound((s.width()-size.width())*anchor(b.horizontal)+s.width()*b.offsetX),
                             qRound((s.height()-size.height())*anchor(b.vertical)+s.height()*b.offsetY)),size));
    }
    refreshOverlay();
}
void InterfaceLayoutController::reset() {
    QSettings s(m_settingsFile,QSettings::IniFormat); s.remove("interface/layout");
    for (auto &b:m_blocks) {
        b.custom=false; b.scale=false; b.horizontal=b.defaultHorizontal; b.vertical=b.defaultVertical;
        b.pendingReset=collapsed(b.widget);
        if (b.widget&&!b.pendingReset) { b.widget->setMinimumSize(b.initialMinimum); b.widget->setMaximumSize(b.initialMaximum); b.widget->resize(b.initialSize); }
    }
    refreshOverlay(); emit resetRequested(); emit layoutChanged(); emit selectionChanged(m_selected);
}
void InterfaceLayoutController::refreshOverlay() {
    if (!m_overlay||!m_surface) return;
    m_overlay->setGeometry(m_surface->rect()); m_overlay->setVisible(m_editing);
    if (m_editing) { m_overlay->raise(); m_overlay->update(); }
}
bool InterfaceLayoutController::eventFilter(QObject *object,QEvent *event) {
    if (object==m_surface&&(event->type()==QEvent::Resize||event->type()==QEvent::Show)) refreshOverlay();
    return QObject::eventFilter(object,event);
}

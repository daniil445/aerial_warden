#include "conn_settings.h"
#include "ui_conn_settings.h"

#include <QHostAddress>
#include <QMessageBox>
#include <QSettings>
#include <QUrl>

conn_settings::conn_settings(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::conn_settings)
{
    ui->setupUi(this);

    QSettings settings("config.ini", QSettings::IniFormat);
    settings.beginGroup("connection");
    ui->url_main->setText(settings.value("server", ui->url_main->text()).toString());
    for (auto *port : ui->portGroup->findChildren<QSpinBox*>())
        port->setValue(settings.value(port->objectName(), port->value()).toInt());

    ui->rgb_narrow_path->setText(settings.value("rgb_narrow_path", ui->rgb_narrow_path->text()).toString());
    ui->rgb_switch_zoom->setValue(settings.value("rgb_switch_zoom", rgbSwitchZoom()).toDouble());
    ui->rgb_narrow_ratio->setMaximum(rgbSwitchZoom());
    ui->rgb_narrow_ratio->setValue(settings.value("rgb_narrow_ratio", rgbNarrowRatio()).toDouble());
    connect(ui->rgb_switch_zoom, &QDoubleSpinBox::valueChanged,
            ui->rgb_narrow_ratio, &QDoubleSpinBox::setMaximum);
}

conn_settings::~conn_settings()
{
    delete ui;
}

double conn_settings::rgbSwitchZoom() const
{
    return ui->rgb_switch_zoom->value();
}

double conn_settings::rgbNarrowRatio() const
{
    return ui->rgb_narrow_ratio->value();
}

QString conn_settings::rgbNarrowPath() const
{
    return ui->rgb_narrow_path->text().trimmed();
}

void conn_settings::on_btn_save_clicked()
{
    const QHostAddress server(ui->url_main->text().trimmed());
    if (server.protocol() != QAbstractSocket::IPv4Protocol || server == QHostAddress::AnyIPv4
            || server == QHostAddress::Broadcast || server.isMulticast()) {
        QMessageBox::warning(this, windowTitle(), tr("Укажите IPv4-адрес сервера."));
        ui->url_main->setFocus();
        return;
    }
    const QString path = rgbNarrowPath();
    const QUrl url(path, QUrl::StrictMode);
    if (!path.startsWith('/') || path.startsWith("//") || !url.isValid() || url.hasFragment()) {
        QMessageBox::warning(this, windowTitle(), tr("Укажите путь RTSP от корня, например /rgb."));
        ui->rgb_narrow_path->setFocus();
        return;
    }

    QSettings settings("config.ini", QSettings::IniFormat);
    settings.beginGroup("connection");
    settings.setValue("server", server.toString());
    settings.setValue("rgb_narrow_path", path);
    settings.setValue("rgb_switch_zoom", rgbSwitchZoom());
    settings.setValue("rgb_narrow_ratio", rgbNarrowRatio());

    QStringList connection{server.toString()};
    for (auto *port : {ui->port_meta, ui->port_meta_reciever, ui->port_cam_RGB,
                       ui->port_cam_IR, ui->port_cam_RGB_narrow}) {
        settings.setValue(port->objectName(), port->value());
        connection.append(QString::number(port->value()));
    }
    emit connect_to(connection);
    close();
}

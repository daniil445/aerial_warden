#pragma once
// CommandSender.h
#include <QUdpSocket>
#include <QJsonObject>
#include <QJsonDocument>
#include <QHostAddress>
#include <QDebug>
#include <QJsonArray>
#include <QTimer>
#include <QPoint>
#include <QPointF>
#include <cmath>

class CommandSender : public QObject
{
    Q_OBJECT
public:
    void setPlaybackBlocked(bool blocked) { m_playbackBlocked = blocked; }
    bool isPlaybackBlocked() const { return m_playbackBlocked; }
    QString main_ip;
    int main_port = 0;
    explicit CommandSender(QObject* parent = nullptr) : QObject(parent)
    {
        socket = new QUdpSocket(this);
        // Repeat only the registration in case the station starts later or restarts.
        m_registrationTimer.setInterval(5000);
        connect(&m_registrationTimer, &QTimer::timeout, this, &CommandSender::sendIp);
    }
    void disconnectFromStation()
    {
        if (m_registrationTimer.isActive()) sendClientIp(QString());
        m_registrationTimer.stop();
        socket->close();
        main_ip.clear();
        main_port = 0;
    }
    bool sendAddress(const QString &addr, int port)
    {
        disconnectFromStation();
        const QHostAddress station(addr);
        if (station.protocol() != QAbstractSocket::IPv4Protocol
                || station == QHostAddress::AnyIPv4 || station == QHostAddress::Broadcast
                || station.isMulticast() || port < 1 || port > 65535) {
            qWarning() << "Invalid UDP station address:" << addr << port;
            return false;
        }

        // Ask the OS for the route without sending a packet. Pin the command
        // socket to that source so registration and later commands agree.
        QUdpSocket route;
        route.connectToHost(station, quint16(port));
        const QHostAddress local = route.localAddress();
        if (route.state() != QAbstractSocket::ConnectedState
                || local.protocol() != QAbstractSocket::IPv4Protocol
                || local == QHostAddress::AnyIPv4) {
            qWarning() << "Could not select a local IPv4 address for" << station << route.errorString();
            return false;
        }
        if (!socket->bind(local, 0)) {
            qWarning() << "Could not bind UDP commands to" << local << socket->errorString();
            return false;
        }
        main_ip = station.toString();
        main_port = port;
        return true;
    }
    void sendZoom(const QString& camera, double value)
    {
        if ((camera != "rgb_cam" && camera != "ir_cam") || !std::isfinite(value)
                || value < 1 || value > (camera == "ir_cam" ? 6 : 50)) {
            qWarning() << "Invalid camera zoom:" << camera << value;
            return;
        }
        sendUserUpdate(QJsonObject{{camera, QJsonObject{{"zoom", value}}}});
    }
    void sendZoomSpeed(const QString& camera, double speed)
    {
        if ((camera != "rgb_cam" && camera != "ir_cam") || !std::isfinite(speed)
                || speed < -1 || speed > 1) return;
        sendUserUpdate(QJsonObject{{camera, QJsonObject{{"zoom_speed", speed}}}});
    }
    // Callers can combine supported fields in one UDP datagram.
    void sendUserUpdate(const QJsonObject& update)
    {
        const auto rgb = update.value("rgb_cam").toObject();
        if (rgb.contains("zoom")) {
            const auto value = rgb.value("zoom");
            const double zoom = value.toDouble(-1);
            if (!value.isDouble() || !std::isfinite(zoom) || zoom < 1 || zoom > 50) {
                qWarning() << "RGB zoom must be between 1 and 50:" << value;
                return;
            }
        }
        sendPacket(QJsonObject{{"user", update}});
    }
    void sendCmd(QString cmd,int val=0){
        if (cmd == "stop")
            sendUserUpdate(QJsonObject{{"ptz", QJsonObject{{"stop", true}}}});
        else if (cmd == "init")
            sendUserUpdate(QJsonObject{{"ptz", QJsonObject{{"init", true}}}});
        else if (cmd == "move_stab")
            sendUserUpdate(QJsonObject{{"ptz", QJsonObject{{"stabilization", val != 0}}}});
        else if (cmd == "range_stop")
            sendUserUpdate(QJsonObject{{"rangefinder", QJsonObject{{"mode", 0}}}});
        else if (cmd == "range_find" && val >= 1 && val <= 6)
            sendUserUpdate(QJsonObject{{"rangefinder", QJsonObject{{"mode", val}}}});
        else
            qWarning() << "Unsupported client command:" << cmd << val;
    }
    void sendMoveTo(QString value){
        QJsonArray values;
        if (!parseNumbers(value, 4, values)) return;
        const QJsonObject moveTo{{"position", QJsonArray{values[0], values[1]}},
                                 {"speed", QJsonArray{values[2], values[3]}}};
        sendUserUpdate(QJsonObject{{"ptz", QJsonObject{{"move_to", moveTo}}}});
    }
    void sendMove(QString value)
    {
        QJsonArray values;
        if (!parseNumbers(value, 2, values)) return;
        sendUserUpdate(QJsonObject{{"ptz", QJsonObject{{"move", values}}}});
    }
    void sendTarget(int dig_name,int f_count,int filled,QPointF angle,QPoint pix,
                    const QString &camera = QStringLiteral("rgb")){
        if (camera != "rgb" && camera != "ir") return;
        QJsonObject target;
        target["camera"] = camera;
        target["id"] = dig_name;
        target["f_step"] = f_count;
        target["filled"] = filled != 0;
        QJsonArray pos;
        pos.append(angle.x());
        pos.append(angle.y());
        target["a_pos"] = pos;
        QJsonArray pos_p;
        pos_p.append(pix.x());
        pos_p.append(pix.y());
        target["f_pos"] = pos_p;
        sendUserUpdate(QJsonObject{{"target", target}});
    }

    bool sendIp()
    {
        return sendClientIp(socket->localAddress().toString());
    }

    bool sendClientIp(const QString& ip)
    {
        if (!ip.isEmpty() && QHostAddress(ip) != socket->localAddress()) {
            qWarning() << "Invalid client IPv4 address:" << ip;
            return false;
        }
        if (!sendPacket(QJsonObject{{"user", QJsonObject{{"client_ip", ip}}}})) return false;
        if (ip.isEmpty()) m_registrationTimer.stop();
        else if (!m_registrationTimer.isActive()) m_registrationTimer.start();
        return true;
    }

private:
    bool sendPacket(const QJsonObject& packet)
    {
        if (m_playbackBlocked || socket->state() != QAbstractSocket::BoundState) return false;
        const QByteArray data = QJsonDocument(packet).toJson(QJsonDocument::Compact);
        if (socket->writeDatagram(data, QHostAddress(main_ip), main_port) == data.size())
            return true;
        qWarning() << "UDP command send failed:" << socket->errorString();
        return false;
    }
    static bool parseNumbers(const QString& text, int count, QJsonArray& values)
    {
        const auto parts = text.split('|');
        if (parts.size() != count) {
            qWarning() << "Invalid PTZ value:" << text;
            return false;
        }
        for (const auto& part : parts) {
            bool ok = false;
            const double number = part.toDouble(&ok);
            if (!ok || !std::isfinite(number)) {
                qWarning() << "Invalid PTZ number:" << part;
                return false;
            }
            values.append(number);
        }
        return true;
    }
    QUdpSocket* socket;
    QTimer m_registrationTimer;
    bool m_playbackBlocked = false;
};

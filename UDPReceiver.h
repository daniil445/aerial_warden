#pragma once

#include <QObject>
#include <QUdpSocket>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHostAddress>

class CommandReceiver : public QObject
{
    Q_OBJECT

public:
    void setPlaybackBlocked(bool blocked) { m_playbackBlocked = blocked; }
    explicit CommandReceiver(QObject* parent = nullptr)
        : QObject(parent)
    {
        socket = new QUdpSocket(this);

        connect(socket, &QUdpSocket::readyRead,
                this, &CommandReceiver::onReadyRead);
    }

    bool bind(QString addr,int port)
    {
        // Reconnection must discard queued telemetry and the previous identity.
        socket->close();
        m_serverAddress = QHostAddress(addr);
        m_serverId.clear();
        if (m_serverAddress.isNull() || m_serverAddress == QHostAddress::Any
                || m_serverAddress == QHostAddress::AnyIPv4
                || m_serverAddress == QHostAddress::AnyIPv6
                || m_serverAddress.isMulticast()) {
            qWarning() << "Telemetry requires a concrete server IP:" << addr;
            return false;
        }
        // listen on all interfaces
        bool ok = socket->bind(QHostAddress::Any, port);
//        bool ok = socket->bind(QHostAddress(addr), port);
        // qDebug() << "UDP:" <<addr<< port;
        if (!ok) {
            qDebug() << "UDP bind failed:" << socket->errorString();
        } else {
            // qDebug() << "UDP listening on port:" <<addr<< port;
        }

        return ok;
    }

signals:
    void jsonReceived(const QJsonObject& obj);
    void metadataReceived(quint32 frame, double zoom);
    void metaObjectsReceived(const QJsonObject& obj);

private slots:
    void onReadyRead()
    {
        while (socket->hasPendingDatagrams())
        {
            QByteArray datagram;
            datagram.resize(socket->pendingDatagramSize());

            QHostAddress sender;
            quint16 senderPort;

            const qint64 bytes = socket->readDatagram(datagram.data(), datagram.size(),
                                                      &sender, &senderPort);
            if (bytes < 0) continue;
            if (m_playbackBlocked) continue;
            if (m_serverAddress.isNull()
                    || !sender.isEqual(m_serverAddress, QHostAddress::ConvertV4MappedToIPv4)) continue;

            // 🔥 DEBUG
//            qDebug() << "UDP RAW:" << datagram;
            int start = datagram.indexOf('{');
            if (start >= 0) datagram = datagram.mid(start);
            // ---- JSON parse ----
            QJsonParseError err;
            QJsonDocument doc = QJsonDocument::fromJson(datagram, &err);

            if (err.error == QJsonParseError::NoError && doc.isObject())
            {
                QJsonObject obj = doc.object();
                const auto identity = obj.value(QStringLiteral("server_id"));
                if (!identity.isString() || identity.toString().trimmed().isEmpty()) continue;
                const QString serverId = identity.toString();
                if (m_serverId.isEmpty()) {
                    m_serverId = serverId;
                    qInfo() << "Telemetry server selected:" << m_serverAddress << m_serverId;
                }
                if (serverId != m_serverId) continue;
                emit metaObjectsReceived(obj);
            }
            else
            {
                qDebug() << "UDP JSON error:"
                         << err.errorString()
                         << datagram;
            }
        }
    }

private:
    QUdpSocket* socket;
    bool m_playbackBlocked = false;
    QHostAddress m_serverAddress;
    QString m_serverId;
};

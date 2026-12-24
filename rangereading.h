#pragma once
#include <QElapsedTimer>
#include <QJsonObject>
#include <QString>
#include <cmath>

class RangeReading
{
public:
    void update(const QJsonObject &laser)
    {
        if (laser.isEmpty()) return;
        m_distance = laser.value("distance").toDouble(-1);
        const auto age = laser.value("age_s");
        m_age = age.isDouble() ? age.toDouble(-1) : 0;
        m_valid = laser.contains("valid") ? laser.value("valid").toBool() : m_distance > 0;
        if (laser.contains("age_s") && !age.isDouble()) m_valid = false;
        const int mode = laser.value("frequency").toInt();
        m_continuous = laser.value("status").toInt() != 0 && mode >= 4 && mode <= 6;
        m_stale = laser.value("stale").toBool();
        m_received.start();
    }

    QString text(int decimals, bool advanceTime = true) const
    {
        const double age = m_age + (advanceTime && m_received.isValid() ? m_received.elapsed() / 1000.0 : 0);
        if (!m_received.isValid() || !m_valid || !std::isfinite(m_distance)
                || m_distance < 0 || !std::isfinite(age) || age < 0 || age >= 60)
            return QString::fromUtf8("—");
        QString result = QString::number(m_distance, 'f', decimals) + QString::fromUtf8(" м");
        if (m_stale || (m_continuous && age >= 2))
            result += QString::fromUtf8(" (устарело)");
        return result;
    }

private:
    QElapsedTimer m_received;
    double m_distance = -1;
    double m_age = 0;
    bool m_valid = false;
    bool m_stale = false;
    bool m_continuous = false;
};

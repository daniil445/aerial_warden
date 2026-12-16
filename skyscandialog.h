#pragma once
#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QTimer>

class QLabel;
class QPushButton;
class QSpinBox;
class QTableWidget;

class SkyScanDialog : public QDialog
{
    Q_OBJECT
public:
    explicit SkyScanDialog(QWidget *parent = nullptr, const QString &storageRoot = {});
    void setZoomParameters(int speed, int targetPercent);
    void updateTelemetry(const QJsonObject &packet);
    void stopScan();
signals:
    void commandRequested(const QJsonObject &update);
    void directionRequested(double azimuth, double elevation);
protected:
    void closeEvent(QCloseEvent *event) override;
private:
    void requestScan(bool enabled);
    void setPending(bool enabled);
    void restoreHistory();
    void appendRecord(const QJsonObject &record);
    bool logEvent(const QString &kind, const QJsonObject &data);
    void addRow(const QJsonObject &record);
    void updateSelection();
    QString className(int id) const;
    QString m_storageRoot, m_session;
    bool m_requested = false, m_pending = false;
    QTimer m_confirmationTimer;
    QSet<QString> m_recordKeys;
    QJsonArray m_records;
    QLabel *m_state, *m_target, *m_velocity, *m_historyStatus;
    QPushButton *m_scan, *m_go;
    QSpinBox *m_speed, *m_targetPercent;
    QTableWidget *m_table;
};

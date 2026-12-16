#include "skyscandialog.h"
#include <QAbstractItemView>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <cmath>

namespace {
bool finiteNumber(const QJsonValue &v) { return v.isDouble() && std::isfinite(v.toDouble()); }
QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
}

SkyScanDialog::SkyScanDialog(QWidget *parent, const QString &storageRoot) : QDialog(parent)
{
    setObjectName("sky_scan_dialog");
    setWindowTitle(tr("Sky scan"));
    resize(1040, 560);
    m_storageRoot = storageRoot.isEmpty()
            ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/sky_scan"
            : storageRoot;
    auto *layout = new QVBoxLayout(this);
    auto *sequence = new QLabel(tr("Patrol → find class −1 → measure velocity → zoom in → classify → save → zoom out → turn and continue"), this);
    sequence->setWordWrap(true);
    layout->addWidget(sequence);
    auto *form = new QFormLayout;
    m_speed = new QSpinBox(this);
    m_speed->setRange(1, 8);
    m_speed->setObjectName("scan_zoom_speed");
    form->addRow(tr("Zoom speed"), m_speed);
    m_targetPercent = new QSpinBox(this);
    m_targetPercent->setRange(1, 80);
    m_targetPercent->setValue(20);
    m_targetPercent->setSuffix(" %");
    form->addRow(tr("Target size, %"), m_targetPercent);
    layout->addLayout(form);
    m_state = new QLabel(tr("Stopped"), this);
    m_state->setObjectName("scan_state");
    m_target = new QLabel(tr("Current target: —"), this);
    m_target->setObjectName("scan_current_target");
    m_velocity = new QLabel(tr("Initial velocity: —"), this);
    layout->addWidget(m_state);
    layout->addWidget(m_target);
    layout->addWidget(m_velocity);
    m_scan = new QPushButton(tr("Scan"), this);
    m_scan->setObjectName("scan_start_stop");
    m_scan->setCheckable(true);
    layout->addWidget(m_scan);
    connect(m_scan, &QPushButton::clicked, this, &SkyScanDialog::requestScan);
    auto *archiveTitle = new QLabel(tr("Classified objects — saved across application restarts"), this);
    layout->addWidget(archiveTitle);
    m_table = new QTableWidget(0, 8, this);
    m_table->setObjectName("scan_archive");
    m_table->setToolTip(tr("Velocity is recorded before zooming in, in angular degrees per second."));
    m_table->setHorizontalHeaderLabels({tr("Time"), tr("Track ID"), tr("Class"),
            tr("Azimuth speed, °/s"), tr("Elevation speed, °/s"), tr("Azimuth, °"),
            tr("Elevation, °"), tr("Zoom")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(m_table, 1);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &SkyScanDialog::updateSelection);
    auto *buttons = new QHBoxLayout;
    m_go = new QPushButton(tr("Go to saved direction"), this);
    m_go->setObjectName("scan_go_to_direction");
    m_go->setToolTip(tr("Move to the recorded direction. The object may have moved since it was saved. Stop scanning first."));
    m_go->setEnabled(false);
    connect(m_go, &QPushButton::clicked, this, [this]() {
        const int row = m_table->currentRow();
        if (row < 0 || row >= m_records.size() || m_requested || m_pending) return;
        const auto record = m_records[row].toObject();
        if (finiteNumber(record.value("azimuth")) && finiteNumber(record.value("elevation")))
            emit directionRequested(record.value("azimuth").toDouble(), record.value("elevation").toDouble());
    });
    buttons->addWidget(m_go);
    auto *history = new QPushButton(tr("Open history folder"), this);
    connect(history, &QPushButton::clicked, this, [this]() {
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_storageRoot));
    });
    buttons->addWidget(history);
    buttons->addStretch();
    layout->addLayout(buttons);
    m_historyStatus = new QLabel(tr("History: %1").arg(m_storageRoot), this);
    m_historyStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_historyStatus->setWordWrap(true);
    layout->addWidget(m_historyStatus);
    m_confirmationTimer.setSingleShot(true);
    m_confirmationTimer.setInterval(5000);
    connect(&m_confirmationTimer, &QTimer::timeout, this, [this]() {
        const bool wasStarting = m_requested;
        m_pending = false;
        m_requested = false;
        m_scan->setChecked(false);
        m_scan->setText(tr("Scan"));
        m_speed->setEnabled(true);
        m_targetPercent->setEnabled(true);
        m_state->setText(wasStarting ? tr("Scan was not confirmed by the server")
                                    : tr("Stop was not confirmed by the server"));
        logEvent("confirmation_timeout", {});
        if (wasStarting)
            emit commandRequested(QJsonObject{{"sky_scan", QJsonObject{{"enabled", false}, {"session_id", m_session}}}});
        updateSelection();
    });
    restoreHistory();
}

void SkyScanDialog::setZoomParameters(int speed, int targetPercent)
{
    if (m_requested || m_pending) return;
    m_speed->setValue(speed);
    m_targetPercent->setValue(targetPercent);
}

void SkyScanDialog::setPending(bool enabled)
{
    m_requested = enabled;
    m_pending = true;
    m_state->setText(enabled ? tr("Waiting for scan confirmation…") : tr("Waiting for stop confirmation…"));
    m_scan->setChecked(enabled);
    m_scan->setText(enabled ? tr("Stop scan") : tr("Scan"));
    m_speed->setEnabled(false);
    m_targetPercent->setEnabled(false);
    m_confirmationTimer.start();
    updateSelection();
}

void SkyScanDialog::requestScan(bool enabled)
{
    if (enabled && m_pending) { m_scan->setChecked(m_requested); return; }
    if (enabled) {
        m_session = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_target->setText(tr("Current target: —"));
        m_velocity->setText(tr("Initial velocity: —"));
    }
    QJsonObject command{{"enabled", enabled}, {"session_id", m_session}};
    if (enabled) {
        command.insert("target_class", -1);
        command.insert("zoom_speed", qMax(0.01, (m_speed->value() - 1) / 7.0));
        command.insert("target_area_percent", m_targetPercent->value());
    }
    setPending(enabled);
    logEvent(enabled ? "start_requested" : "stop_requested", command);
    emit commandRequested(QJsonObject{{"sky_scan", command}});
}

void SkyScanDialog::stopScan()
{
    if (m_requested) requestScan(false);
}

void SkyScanDialog::closeEvent(QCloseEvent *event)
{
    stopScan();
    QDialog::closeEvent(event);
}

QString SkyScanDialog::className(int id) const
{
    switch (id) {
    case -1: return tr("Unclassified");
    case 0: return tr("Plane");
    case 1: return tr("Bird");
    case 2: return tr("Drone");
    case 3: return tr("Human");
    case 4: return tr("Car");
    default: return tr("Class %1").arg(id);
    }
}

void SkyScanDialog::updateTelemetry(const QJsonObject &packet)
{
    const auto scan = packet.value("sky_scan").toObject();
    if (m_session.isEmpty() || scan.value("session_id").toString() != m_session) return;
    const QString state = scan.value("state").toString();
    const QMap<QString, QString> states{
        {"patrolling", tr("Patrolling sky")}, {"measuring", tr("Measuring target velocity")},
        {"classifying", tr("Zooming in and classifying")}, {"recorded", tr("Object classified and saved")},
        {"zooming_out", tr("Zooming out")}, {"turning", tr("Turning to the next sector")},
        {"stopped", tr("Stopped")}, {"error", tr("Scan error")}};
    if (!states.contains(state)) return;
    // A late running packet cannot acknowledge a stop request or timed-out start.
    const bool stopped = state == "stopped" || state == "error";
    if (!m_requested && !stopped) return;
    m_confirmationTimer.stop();
    m_pending = false;
    m_requested = !stopped;
    if (m_state->text() != states.value(state))
        logEvent("state", QJsonObject{{"state", state}, {"active_target", scan.value("active_target")}});
    m_state->setText(states.value(state));
    m_scan->setChecked(m_requested);
    m_scan->setText(m_requested ? tr("Stop scan") : tr("Scan"));
    m_speed->setEnabled(stopped);
    m_targetPercent->setEnabled(stopped);
    const auto target = scan.value("active_target").toObject();
    m_target->setText(target.isEmpty() ? tr("Current target: —")
            : tr("Current target: %1 — %2").arg(target.value("id").toInt(-1)).arg(className(target.value("class_id").toInt(-1))));
    const auto velocity = target.value("velocity").toArray();
    m_velocity->setText(velocity.size() == 2 && finiteNumber(velocity[0]) && finiteNumber(velocity[1])
            ? tr("Initial velocity: %1 / %2 °/s").arg(velocity[0].toDouble(), 0, 'f', 2).arg(velocity[1].toDouble(), 0, 'f', 2)
            : tr("Initial velocity: —"));
    for (const auto &value : scan.value("classified").toArray()) {
        auto record = value.toObject();
        record.insert("session_id", m_session);
        appendRecord(record);
    }
    updateSelection();
}

bool SkyScanDialog::logEvent(const QString &kind, const QJsonObject &data)
{
    if (!QDir().mkpath(m_storageRoot)) {
        m_historyStatus->setText(tr("Could not create the history folder: %1").arg(m_storageRoot));
        return false;
    }
    QFile file(m_storageRoot + "/history.jsonl");
    const QByteArray line = QJsonDocument(QJsonObject{{"time", now()}, {"kind", kind},
                            {"session_id", m_session}, {"data", data}}).toJson(QJsonDocument::Compact) + '\n';
    bool written = file.open(QIODevice::ReadWrite | QIODevice::Append);
    if (written && file.size() > 0) {
        file.seek(file.size() - 1);
        if (file.read(1) != "\n") written = file.write("\n") == 1;
    }
    if (!written || file.write(line) != line.size() || !file.flush()) {
        m_historyStatus->setText(tr("Could not write scan history: %1").arg(file.errorString()));
        return false;
    }
    return true;
}

void SkyScanDialog::appendRecord(const QJsonObject &record)
{
    const QString session = record.value("session_id").toString();
    const QString event = record.value("event_id").toString();
    const auto velocity = record.value("velocity").toArray();
    if (session.isEmpty() || event.isEmpty() || record.value("class_id").toInt(-1) < 0
            || velocity.size() != 2 || !finiteNumber(velocity[0]) || !finiteNumber(velocity[1])) return;
    const QString key = session + ":" + event;
    if (m_recordKeys.contains(key)) return;
    if (!logEvent("classified", record)) return;
    m_recordKeys.insert(key);
    m_records.append(record);
    addRow(record);
}

void SkyScanDialog::restoreHistory()
{
    QFile file(m_storageRoot + "/history.jsonl");
    if (!file.exists()) return;
    if (!file.open(QIODevice::ReadOnly)) {
        m_historyStatus->setText(tr("Could not read scan history: %1").arg(file.errorString()));
        return;
    }
    while (!file.atEnd()) {
        const auto event = QJsonDocument::fromJson(file.readLine()).object();
        if (event.value("kind").toString() != "classified") continue;
        const auto record = event.value("data").toObject();
        const QString key = record.value("session_id").toString() + ":" + record.value("event_id").toString();
        if (record.value("event_id").toString().isEmpty() || m_recordKeys.contains(key)) continue;
        m_recordKeys.insert(key);
        m_records.append(record);
        addRow(record);
    }
}

void SkyScanDialog::addRow(const QJsonObject &record)
{
    const auto velocity = record.value("velocity").toArray();
    const auto number = [](const QJsonValue &v) { return finiteNumber(v) ? QString::number(v.toDouble(), 'f', 2) : QString::fromUtf8("—"); };
    const QStringList values{record.value("classified_at").toString(), QString::number(record.value("track_id").toInt(-1)),
        className(record.value("class_id").toInt(-1)), number(velocity.size() > 0 ? velocity[0] : QJsonValue()), number(velocity.size() > 1 ? velocity[1] : QJsonValue()),
        number(record.value("azimuth")), number(record.value("elevation")), number(record.value("zoom"))};
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    for (int column = 0; column < values.size(); ++column)
        m_table->setItem(row, column, new QTableWidgetItem(values[column]));
}

void SkyScanDialog::updateSelection()
{
    const int row = m_table->currentRow();
    const auto record = row >= 0 && row < m_records.size() ? m_records[row].toObject() : QJsonObject();
    m_go->setEnabled(!m_requested && !m_pending && finiteNumber(record.value("azimuth"))
                    && finiteNumber(record.value("elevation")));
}

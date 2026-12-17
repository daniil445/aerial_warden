#include "aisettingsdialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace {
constexpr const char *presets[2][2] = {
    {"standard", "small"},
    {"cloud", "small_cloud"},
};
}

bool AISettingsDialog::isValidPreset(const QString &id)
{
    for (const auto &weather : presets)
        for (const auto *preset : weather)
            if (id == QLatin1String(preset)) return true;
    return false;
}

AISettingsDialog::AISettingsDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName("ai_settings_dialog");
    setWindowTitle(tr("AI settings"));

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    m_clouds = new QComboBox(this);
    m_clouds->setObjectName("ai_clouds_combo");
    m_clouds->addItem(tr("No"));
    m_clouds->addItem(tr("Yes"));
    form->addRow(tr("Clouds (F1)"), m_clouds);

    m_size = new QComboBox(this);
    m_size->setObjectName("ai_size_combo");
    m_size->addItem(tr("Large"));
    m_size->addItem(tr("Small"));
    form->addRow(tr("Object size (F2)"), m_size);
    layout->addLayout(form);

    auto *description = new QLabel(tr("The preset applies to RGB and IR. Switching stops following and resets tracks; calibration is preserved."), this);
    description->setWordWrap(true);
    layout->addWidget(description);
    m_status = new QLabel(this);
    m_status->setObjectName("ai_preset_status");
    m_status->setWordWrap(true);
    layout->addWidget(m_status);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close, this);
    buttons->setObjectName("ai_settings_buttons");
    auto *apply = buttons->button(QDialogButtonBox::Apply);
    apply->setObjectName("ai_settings_apply");
    apply->setText(tr("Apply"));
    buttons->button(QDialogButtonBox::Close)->setText(tr("Close"));
    const auto requestPreset = [this] { emit presetRequested(preset()); };
    connect(m_clouds, &QComboBox::currentIndexChanged, this, requestPreset);
    connect(m_size, &QComboBox::currentIndexChanged, this, requestPreset);
    connect(apply, &QPushButton::clicked, this, requestPreset);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    setMinimumWidth(480);
}

QString AISettingsDialog::preset() const
{
    return QString::fromLatin1(presets[m_clouds->currentIndex()][m_size->currentIndex()]);
}

QString AISettingsDialog::presetDescription() const
{
    return tr("Clouds: %1, size: %2").arg(m_clouds->currentText(), m_size->currentText());
}

bool AISettingsDialog::setPreset(const QString &id)
{
    for (int clouds = 0; clouds < 2; ++clouds) {
        for (int size = 0; size < 2; ++size) {
            if (id == QLatin1String(presets[clouds][size])) {
                const QSignalBlocker cloudsBlocker(m_clouds);
                const QSignalBlocker sizeBlocker(m_size);
                m_clouds->setCurrentIndex(clouds);
                m_size->setCurrentIndex(size);
                return true;
            }
        }
    }
    return false;
}

void AISettingsDialog::setStatus(const QString &text)
{
    m_status->setText(text);
}

void AISettingsDialog::toggleClouds()
{
    m_clouds->setCurrentIndex(1 - m_clouds->currentIndex());
}

void AISettingsDialog::toggleSize()
{
    m_size->setCurrentIndex(1 - m_size->currentIndex());
}

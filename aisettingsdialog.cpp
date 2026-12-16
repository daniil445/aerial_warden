#include "aisettingsdialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

QString AISettingsDialog::capturePreset()
{
    return QStringLiteral("fancc_gtopk_scr_tgates_iou_03_vis_th_090_rec_d3_a4_"
                          "no_aspect_gates_std_006_optuna_gates_fixed_le_window_99_cuda.json");
}

QString AISettingsDialog::balancedPreset()
{
    return QStringLiteral("fancc_gtopk_scr_tgates_iou_03_vis_th_090_rec_d3_a4_"
                          "no_aspect_gates_std_006_tigates_tp_floor_080_aspect_"
                          "optuna_gates_fixed_le_window_99_cuda.json");
}

AISettingsDialog::AISettingsDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName("ai_settings_dialog");
    setWindowTitle(tr("AI settings"));

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    m_presets = new QComboBox(this);
    m_presets->setObjectName("ai_preset_combo");
    m_presets->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_presets->addItem(tr("Best acquisition"), capturePreset());
    m_presets->addItem(tr("Acquisition and false positive filtering balance"), balancedPreset());
    for (int index = 0; index < m_presets->count(); ++index)
        m_presets->setItemData(index, m_presets->itemData(index), Qt::ToolTipRole);
    setPreset(balancedPreset());
    form->addRow(tr("Preset"), m_presets);
    layout->addLayout(form);

    auto *description = new QLabel(tr("The preset applies to RGB and IR. Switching stops following and resets tracks; calibration is preserved."), this);
    description->setWordWrap(true);
    layout->addWidget(description);
    m_status = new QLabel(tr("Select a preset and click Apply."), this);
    m_status->setObjectName("ai_preset_status");
    m_status->setWordWrap(true);
    layout->addWidget(m_status);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Close, this);
    buttons->setObjectName("ai_settings_buttons");
    auto *apply = buttons->button(QDialogButtonBox::Apply);
    apply->setObjectName("ai_settings_apply");
    apply->setText(tr("Apply"));
    buttons->button(QDialogButtonBox::Close)->setText(tr("Close"));
    connect(apply, &QPushButton::clicked, this, [this] { emit presetApplied(preset()); });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
    setMinimumWidth(480);
}

QString AISettingsDialog::preset() const
{
    return m_presets->currentData().toString();
}

bool AISettingsDialog::setPreset(const QString &filename)
{
    const int index = m_presets->findData(filename);
    if (index < 0)
        return false;
    m_presets->setCurrentIndex(index);
    return true;
}

void AISettingsDialog::setStatus(const QString &text)
{
    m_status->setText(text);
}

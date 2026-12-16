#pragma once

#include <QDialog>

class QComboBox;
class QLabel;

class AISettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AISettingsDialog(QWidget *parent = nullptr);

    static QString capturePreset();
    static QString balancedPreset();
    QString preset() const;
    bool setPreset(const QString &filename);
    void setStatus(const QString &text);

signals:
    void presetApplied(const QString &filename);

private:
    QComboBox *m_presets;
    QLabel *m_status;
};

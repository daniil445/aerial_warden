#pragma once

#include <QDialog>

class QComboBox;
class QLabel;

class AISettingsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit AISettingsDialog(QWidget *parent = nullptr);

    static bool isValidPreset(const QString &id);
    QString preset() const;
    QString presetDescription() const;
    bool setPreset(const QString &id);
    void setStatus(const QString &text);
    void toggleClouds();
    void toggleSize();

signals:
    void presetRequested(const QString &id);

private:
    QComboBox *m_clouds;
    QComboBox *m_size;
    QLabel *m_status;
};

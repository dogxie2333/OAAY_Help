#pragma once

#include <QFrame>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QPlainTextEdit>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QWidget>

struct ParamConfig {
    double step;
    double minVal;
    double maxVal;
    bool isInteger;
};

struct RemoteItem {
    QString name;
    QString path;
    bool isDir = false;
};

class QSlider;
class QLabel;
class QComboBox;
class QPushButton;

class ParamRowWidget final : public QFrame {
    Q_OBJECT

public:
    ParamRowWidget(const QString& name, ParamConfig config, QWidget* parent = nullptr);

    double value() const;
    ParamConfig config() const;
    void setConfig(const ParamConfig& cfg);
    void setValue(double raw);

signals:
    void valueChanged();
    void configChanged();

private:
    static constexpr int kSliderScale = 1000;

    void syncFromConfig();
    double clamp(double v) const;
    int toSlider(double v) const;
    double fromSlider(int v) const;
    void syncEdit();
    void openConfigDialog();

    QString name_;
    ParamConfig config_;
    QLineEdit* valueEdit_ = nullptr;
    QSlider* slider_ = nullptr;
    double value_ = 0.0;
    bool syncing_ = false;
};

class MainWindow final : public QWidget {
    Q_OBJECT

public:
    MainWindow();
    ~MainWindow() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildUi();
    QWidget* buildSshPanel();
    QWidget* buildParamPanel();
    void appendTerminal(const QString& rawText) const;

    void startTcpServer();
    bool sendPidPacket();

    void loadCommandHistory();
    void saveCommandHistory() const;
    void rememberCommand(const QString& command);
    void loadSshConfig();
    void saveSshConfig();
    void saveNamedSshProfile();
    void deleteCurrentSshProfile();
    void onSshProfileChanged(int index);
    QJsonObject currentSshForm() const;
    void applySshForm(const QJsonObject& profile);
    void discoverSshDevices();
    void useSelectedDiscoveredDevice();

    QJsonObject loadHistoryObject() const;
    void saveHistoryObject(const QJsonObject& history) const;
    void pruneTemporaryHistory() const;
    QJsonObject snapshotParamConfigs() const;
    QJsonObject currentValues() const;
    void addHistoryEntry(bool permanent) const;
    void applyParamConfigs(const QJsonObject& saved);
    void applyHistory(const QJsonObject& entry);
    QString historyText(const QJsonObject& entry) const;

    QString findSshExecutable() const;
    bool hasPlink() const;
    void connectSsh();
    void disconnectSsh();
    QString runRemoteCommand(const QString& command, bool* ok = nullptr) const;
    void refreshRemoteList();
    void onRemoteDoubleClick();
    void onTerminalEnter();

    void saveCurrentParams();
    void sendParams();
    void openHistoryDialog();

    QString localIp(const QString& preferredHost) const;
    void startStatusTimer();

    QFrame* titleBar_ = nullptr;
    QLabel* localIpLabel_ = nullptr;
    QLabel* sshStatusLabel_ = nullptr;
    QLabel* remotePathLabel_ = nullptr;
    QLabel* tcpStatusLabel_ = nullptr;
    QLineEdit* sshHostEdit_ = nullptr;
    QLineEdit* sshPortEdit_ = nullptr;
    QLineEdit* sshUserEdit_ = nullptr;
    QLineEdit* sshPwdEdit_ = nullptr;
    QComboBox* sshProfileCombo_ = nullptr;
    QComboBox* sshDetectedCombo_ = nullptr;
    QPushButton* sshScanButton_ = nullptr;
    QListWidget* remoteList_ = nullptr;
    QPlainTextEdit* terminalOutput_ = nullptr;
    QLineEdit* terminalInput_ = nullptr;
    QMap<QString, ParamRowWidget*> paramRows_;

    QTcpServer tcpServer_;
    QTcpSocket* clientSocket_ = nullptr;
    QString clientAddress_;
    quint16 clientPort_ = 0;

    QProcess* sshProcess_ = nullptr;
    QString sshExecutable_;
    QString remoteCwd_ = "/";
    QVector<RemoteItem> remoteItems_;

    QStringList commandHistory_;
    int historyIndex_ = -1;
    QMap<QString, QJsonObject> sshProfiles_;
    bool sshProfileUiSync_ = false;

    bool dragging_ = false;
    QPoint dragOffset_;
};

#include "mainwindow.h"

#include <QApplication>
#include <QDataStream>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QComboBox>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHostAddress>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QNetworkInterface>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSlider>
#include <QStandardPaths>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <thread>

namespace {
constexpr int kServerPort = 8889;
constexpr int kMaxCommandHistory = 15;
const QRegularExpression kAnsiEscapeRe(QStringLiteral("\\x1b\\[[0-?]*[ -/]*[@-~]"));

QString trimFloat(const double value) {
    QString text = QString::number(value, 'f', 4);
    while (text.endsWith('0')) text.chop(1);
    if (text.endsWith('.')) text.chop(1);
    return text.isEmpty() ? QStringLiteral("0") : text;
}

QString shellQuote(const QString& input) {
    QString escaped = input;
    escaped.replace('\'', QStringLiteral("'\"'\"'"));
    return QStringLiteral("'") + escaped + QStringLiteral("'");
}

QString historyPath() {
    return QApplication::applicationDirPath() + QStringLiteral("/param_history.json");
}

QString commandHistoryPath() {
    return QApplication::applicationDirPath() + QStringLiteral("/command_history.json");
}

QString sshConfigPath() {
    return QApplication::applicationDirPath() + QStringLiteral("/ssh_config.json");
}
}  // namespace

ParamRowWidget::ParamRowWidget(const QString& name, const ParamConfig config, QWidget* parent)
    : QFrame(parent), name_(name), config_(config) {
    setObjectName("paramRow");
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(10, 8, 10, 8);
    grid->setHorizontalSpacing(7);
    grid->setVerticalSpacing(5);

    auto* nameLabel = new QLabel(name_, this);
    nameLabel->setObjectName("nameLabel");
    nameLabel->setFixedWidth(104);

    auto* minusBtn = new QPushButton("-", this);
    minusBtn->setFixedWidth(28);
    minusBtn->setObjectName("primaryButton");

    valueEdit_ = new QLineEdit(this);
    valueEdit_->setAlignment(Qt::AlignCenter);
    valueEdit_->setMinimumWidth(112);

    auto* plusBtn = new QPushButton("+", this);
    plusBtn->setFixedWidth(28);
    plusBtn->setObjectName("primaryButton");

    auto* cfgBtn = new QPushButton(QStringLiteral("配置"), this);
    cfgBtn->setObjectName("secondaryButton");
    cfgBtn->setProperty("compact", true);
    cfgBtn->setFixedWidth(66);

    slider_ = new QSlider(Qt::Horizontal, this);

    grid->addWidget(nameLabel, 0, 0);
    grid->addWidget(minusBtn, 0, 1);
    grid->addWidget(valueEdit_, 0, 2);
    grid->addWidget(plusBtn, 0, 3);
    grid->addWidget(cfgBtn, 0, 4);
    grid->addWidget(slider_, 1, 0, 1, 5);
    grid->setColumnStretch(2, 1);

    syncFromConfig();
    setValue(0.0);

    connect(minusBtn, &QPushButton::clicked, this, [this] { setValue(value_ - config_.step); });
    connect(plusBtn, &QPushButton::clicked, this, [this] { setValue(value_ + config_.step); });
    connect(valueEdit_, &QLineEdit::editingFinished, this, [this] {
        bool ok = false;
        const double parsed = valueEdit_->text().trimmed().toDouble(&ok);
        if (!ok) {
            syncEdit();
            return;
        }
        setValue(parsed);
    });
    connect(slider_, &QSlider::valueChanged, this, [this](const int raw) {
        if (syncing_) return;
        syncing_ = true;
        value_ = clamp(fromSlider(raw));
        syncEdit();
        syncing_ = false;
        emit valueChanged();
    });
    connect(cfgBtn, &QPushButton::clicked, this, &ParamRowWidget::openConfigDialog);
}

double ParamRowWidget::value() const { return value_; }
ParamConfig ParamRowWidget::config() const { return config_; }

void ParamRowWidget::setConfig(const ParamConfig& cfg) {
    config_ = cfg;
    syncFromConfig();
    setValue(value_);
}

void ParamRowWidget::setValue(double raw) {
    value_ = clamp(raw);
    syncing_ = true;
    syncEdit();
    slider_->setValue(toSlider(value_));
    syncing_ = false;
    emit valueChanged();
}

void ParamRowWidget::syncFromConfig() {
    slider_->setRange(toSlider(config_.minVal), toSlider(config_.maxVal));
}

double ParamRowWidget::clamp(double v) const {
    v = std::max(config_.minVal, std::min(config_.maxVal, v));
    return config_.isInteger ? std::round(v) : v;
}

int ParamRowWidget::toSlider(const double v) const { return static_cast<int>(std::lround(v * kSliderScale)); }
double ParamRowWidget::fromSlider(const int v) const { return static_cast<double>(v) / static_cast<double>(kSliderScale); }

void ParamRowWidget::syncEdit() {
    if (config_.isInteger) valueEdit_->setText(QString::number(static_cast<int>(std::lround(value_))));
    else valueEdit_->setText(trimFloat(value_));
}

void ParamRowWidget::openConfigDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Config - %1").arg(name_));
    auto* root = new QVBoxLayout(&dlg);
    auto* form = new QFormLayout();
    auto* stepEdit = new QLineEdit(config_.isInteger ? QString::number(static_cast<int>(config_.step)) : trimFloat(config_.step), &dlg);
    auto* minEdit = new QLineEdit(config_.isInteger ? QString::number(static_cast<int>(config_.minVal)) : trimFloat(config_.minVal), &dlg);
    auto* maxEdit = new QLineEdit(config_.isInteger ? QString::number(static_cast<int>(config_.maxVal)) : trimFloat(config_.maxVal), &dlg);
    form->addRow(QStringLiteral("Step"), stepEdit);
    form->addRow(QStringLiteral("Min"), minEdit);
    form->addRow(QStringLiteral("Max"), maxEdit);
    root->addLayout(form);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    root->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, [this, &dlg, stepEdit, minEdit, maxEdit] {
        bool ok1 = false, ok2 = false, ok3 = false;
        double step = stepEdit->text().trimmed().toDouble(&ok1);
        double minV = minEdit->text().trimmed().toDouble(&ok2);
        double maxV = maxEdit->text().trimmed().toDouble(&ok3);
        if (!ok1 || !ok2 || !ok3 || step <= 0.0 || minV >= maxV) return;
        if (config_.isInteger) {
            step = std::round(step);
            minV = std::round(minV);
            maxV = std::round(maxV);
            if (step <= 0.0 || minV >= maxV) return;
        }
        config_.step = step;
        config_.minVal = minV;
        config_.maxVal = maxV;
        syncFromConfig();
        setValue(value_);
        emit configChanged();
        dlg.accept();
    });
    dlg.exec();
}

MainWindow::MainWindow() {
    setWindowTitle(QStringLiteral("哦啊啊耶助手"));
    resize(1280, 780);
    setMinimumSize(640, 360);
    setWindowFlags(Qt::Window);
    loadCommandHistory();
    pruneTemporaryHistory();
    buildUi();
    loadSshConfig();
    startTcpServer();
    startStatusTimer();
}

MainWindow::~MainWindow() {
    saveSshConfig();
    disconnectSsh();
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (watched == titleBar_) {
        if (event->type() == QEvent::MouseButtonPress) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton) {
                dragging_ = true;
                dragOffset_ = mouse->globalPosition().toPoint() - frameGeometry().topLeft();
                return true;
            }
        } else if (event->type() == QEvent::MouseMove && dragging_) {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            move(mouse->globalPosition().toPoint() - dragOffset_);
            return true;
        } else if (event->type() == QEvent::MouseButtonRelease) {
            dragging_ = false;
            return true;
        }
    }
    if (watched == terminalInput_ && event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Up) {
            if (!commandHistory_.isEmpty()) {
                if (historyIndex_ < 0) historyIndex_ = 0;
                else if (historyIndex_ < commandHistory_.size() - 1) ++historyIndex_;
                terminalInput_->setText(commandHistory_.at(historyIndex_));
            }
            return true;
        }
        if (keyEvent->key() == Qt::Key_Down) {
            if (historyIndex_ > 0) {
                --historyIndex_;
                terminalInput_->setText(commandHistory_.at(historyIndex_));
            } else {
                historyIndex_ = -1;
                terminalInput_->clear();
            }
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void MainWindow::buildUi() {
    setStyleSheet(R"(
        QWidget { background:#1a1a1a; color:#fff6ea; font-size:14px; }
        #titleBar { background:#181818; border:1px solid rgba(255,153,0,0.62); border-radius:10px; }
        #panel { background:#242424; border:1px solid rgba(255,153,0,0.48); border-radius:12px; }
        #card { background:#2a2a2a; border:1px solid rgba(255,153,0,0.44); border-radius:10px; }
        #sectionTitle { color:#fff6e6; font-size:17px; font-weight:700; letter-spacing:0.3px; }
        #nameLabel { color:#fff1d7; font-weight:700; }
        QLineEdit, QListWidget, QPlainTextEdit { background:#202020; color:#fff6ea; border:1px solid #5a5a5a; border-radius:6px; padding:6px; selection-background-color:#ff9900; selection-color:#1a1408; }
        QLineEdit:focus, QListWidget:focus, QPlainTextEdit:focus { border:1px solid #ff9900; }
        QPlainTextEdit { font-size:13px; }
        QSlider::groove:horizontal { height:6px; background:#5d3d0f; border-radius:3px; }
        QSlider::sub-page:horizontal { background:#ff9900; border-radius:3px; }
        QSlider::handle:horizontal { width:14px; margin:-4px 0; border-radius:7px; background:#ff9900; border:1px solid #1a1408; }
        QPushButton { background:#3a3a3a; color:#ead9b6; border:1px solid #565656; border-radius:6px; padding:6px 12px; }
        QPushButton:hover { border:1px solid #5a5a5a; }
        QPushButton:pressed { background:#262626; }
        QPushButton#primaryButton { background:#ff9900; color:#1a1408; border:1px solid #e08500; font-weight:700; }
        QPushButton#primaryButton:hover { background:#ffad33; }
        QPushButton#primaryButton:pressed { background:#e68800; }
        QPushButton#secondaryButton { background:#3a3a3a; color:#ead9b6; }
        QPushButton[compact="true"] { padding:4px 8px; font-weight:700; }
        #paramRow { background:#2b2b2b; border:1px solid rgba(255,153,0,0.5); border-radius:10px; }
        QScrollBar:vertical { background:#1a1a1a; width:10px; border:none; border-radius:5px; }
        QScrollBar::handle:vertical { background:#3a3a3a; min-height:26px; border-radius:5px; }
        QScrollBar::handle:vertical:hover { background:#4a4a4a; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height:0; }
        QScrollBar:horizontal { background:#1a1a1a; height:10px; border:none; border-radius:5px; }
        QScrollBar::handle:horizontal { background:#3a3a3a; min-width:26px; border-radius:5px; }
        QScrollBar::handle:horizontal:hover { background:#4a4a4a; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width:0; }
    )");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 14, 14, 14);
    root->setSpacing(12);

    titleBar_ = new QFrame(this);
    titleBar_->setObjectName("titleBar");
    
    auto* titleLayout = new QHBoxLayout(titleBar_);
    titleLayout->setContentsMargins(12, 8, 12, 8);
    auto* titleLabel = new QLabel(QStringLiteral("哦啊啊耶助手"), titleBar_);
    titleLabel->setStyleSheet("font-size:15px;font-weight:700;color:#fff6e6;");
    titleLayout->addWidget(titleLabel);
    titleLayout->addStretch(1);
    auto* historyBtn = new QPushButton(QStringLiteral("历史"), titleBar_);
    historyBtn->setObjectName("secondaryButton");
    titleLayout->addWidget(historyBtn);
    root->addWidget(titleBar_);

    connect(historyBtn, &QPushButton::clicked, this, &MainWindow::openHistoryDialog);

    auto* content = new QHBoxLayout();
    content->setSpacing(10);
    root->addLayout(content, 1);
    content->addWidget(buildSshPanel(), 5);
    content->addWidget(buildParamPanel(), 4);
}

QWidget* MainWindow::buildSshPanel() {
    auto* left = new QFrame(this);
    left->setObjectName("panel");
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(12, 12, 12, 12);
    leftLayout->setSpacing(10);
    auto* section = new QLabel(QStringLiteral("SSH"), left);
    section->setObjectName("sectionTitle");
    leftLayout->addWidget(section);

    auto* connGrid = new QGridLayout();
    connGrid->setHorizontalSpacing(8);
    connGrid->setVerticalSpacing(6);
    connGrid->addWidget(new QLabel(QStringLiteral("地址"), left), 0, 0);
    connGrid->addWidget(new QLabel(QStringLiteral("端口"), left), 0, 1);
    connGrid->addWidget(new QLabel(QStringLiteral("用户"), left), 0, 2);
    connGrid->addWidget(new QLabel(QStringLiteral("密码"), left), 0, 3);
    sshHostEdit_ = new QLineEdit(QStringLiteral("10.20.235.97"), left);
    sshPortEdit_ = new QLineEdit(QStringLiteral("22"), left);
    sshUserEdit_ = new QLineEdit(QStringLiteral("root"), left);
    sshPwdEdit_ = new QLineEdit(left);
    sshPwdEdit_->setEchoMode(QLineEdit::Password);
    connGrid->addWidget(sshHostEdit_, 1, 0);
    connGrid->addWidget(sshPortEdit_, 1, 1);
    connGrid->addWidget(sshUserEdit_, 1, 2);
    connGrid->addWidget(sshPwdEdit_, 1, 3);
    localIpLabel_ = new QLabel(QStringLiteral("本机地址: 获取中..."), left);
    localIpLabel_->setStyleSheet("color:#bba98b;font-size:12px;padding-top:2px;");
    connGrid->addWidget(localIpLabel_, 2, 0, 1, 4);
    auto* profileLabel = new QLabel(QStringLiteral("配置"), left);
    sshProfileCombo_ = new QComboBox(left);
    auto* saveProfileBtn = new QPushButton(QStringLiteral("保存配置"), left);
    saveProfileBtn->setObjectName("secondaryButton");
    auto* deleteProfileBtn = new QPushButton(QStringLiteral("删除配置"), left);
    deleteProfileBtn->setObjectName("secondaryButton");
    connGrid->addWidget(profileLabel, 3, 0);
    connGrid->addWidget(sshProfileCombo_, 3, 1);
    connGrid->addWidget(saveProfileBtn, 3, 2);
    connGrid->addWidget(deleteProfileBtn, 3, 3);
    connGrid->addWidget(new QLabel(QStringLiteral("发现设备"), left), 4, 0);
    sshDetectedCombo_ = new QComboBox(left);
    sshDetectedCombo_->setEditable(false);
    sshDetectedCombo_->addItem(QStringLiteral("未扫描"));
    connGrid->addWidget(sshDetectedCombo_, 4, 1, 1, 2);
    sshScanButton_ = new QPushButton(QStringLiteral("扫描"), left);
    sshScanButton_->setObjectName("secondaryButton");
    connGrid->addWidget(sshScanButton_, 4, 3);
    leftLayout->addLayout(connGrid);

    auto* bar = new QHBoxLayout();
    auto* connectBtn = new QPushButton(QStringLiteral("连接"), left);
    connectBtn->setObjectName("primaryButton");
    auto* disconnectBtn = new QPushButton(QStringLiteral("断开"), left);
    disconnectBtn->setObjectName("secondaryButton");
    auto* refreshBtn = new QPushButton(QStringLiteral("刷新"), left);
    refreshBtn->setObjectName("secondaryButton");
    sshStatusLabel_ = new QLabel(QStringLiteral("Disconnected"), left);
    sshStatusLabel_->setStyleSheet("color:#e8d4aa;font-weight:600;");
    bar->addWidget(connectBtn);
    bar->addWidget(disconnectBtn);
    bar->addWidget(refreshBtn);
    bar->addStretch(1);
    bar->addWidget(sshStatusLabel_);
    leftLayout->addLayout(bar);

    connect(connectBtn, &QPushButton::clicked, this, &MainWindow::connectSsh);
    connect(disconnectBtn, &QPushButton::clicked, this, &MainWindow::disconnectSsh);
    connect(refreshBtn, &QPushButton::clicked, this, &MainWindow::refreshRemoteList);
    connect(sshHostEdit_, &QLineEdit::editingFinished, this, &MainWindow::saveSshConfig);
    connect(sshPortEdit_, &QLineEdit::editingFinished, this, &MainWindow::saveSshConfig);
    connect(sshUserEdit_, &QLineEdit::editingFinished, this, &MainWindow::saveSshConfig);
    connect(sshPwdEdit_, &QLineEdit::editingFinished, this, &MainWindow::saveSshConfig);
    connect(sshProfileCombo_, &QComboBox::currentIndexChanged, this, &MainWindow::onSshProfileChanged);
    connect(saveProfileBtn, &QPushButton::clicked, this, &MainWindow::saveNamedSshProfile);
    connect(deleteProfileBtn, &QPushButton::clicked, this, &MainWindow::deleteCurrentSshProfile);
    connect(sshScanButton_, &QPushButton::clicked, this, &MainWindow::discoverSshDevices);
    connect(sshDetectedCombo_, &QComboBox::currentIndexChanged, this, [this](int) { useSelectedDiscoveredDevice(); });

    auto* body = new QHBoxLayout();
    leftLayout->addLayout(body, 1);

    auto* filesCard = new QFrame(left);
    filesCard->setObjectName("card");
    auto* filesLayout = new QVBoxLayout(filesCard);
    filesLayout->setContentsMargins(10, 10, 10, 10);
    filesLayout->addWidget(new QLabel(QStringLiteral("远程文件"), filesCard));
    remotePathLabel_ = new QLabel(QStringLiteral("Not connected"), filesCard);
    remotePathLabel_->setStyleSheet("color:#bba98b;font-size:12px;padding-bottom:2px;");
    filesLayout->addWidget(remotePathLabel_);
    remoteList_ = new QListWidget(filesCard);
    filesLayout->addWidget(remoteList_, 1);
    body->addWidget(filesCard, 3);
    connect(remoteList_, &QListWidget::itemDoubleClicked, this, &MainWindow::onRemoteDoubleClick);

    auto* termCard = new QFrame(left);
    termCard->setObjectName("card");
    auto* termLayout = new QVBoxLayout(termCard);
    termLayout->setContentsMargins(10, 10, 10, 10);
    termLayout->setSpacing(8);
    termLayout->addWidget(new QLabel(QStringLiteral("终端"), termCard));
    terminalOutput_ = new QPlainTextEdit(termCard);
    terminalOutput_->setReadOnly(true);
    terminalOutput_->setUndoRedoEnabled(false);
    termLayout->addWidget(terminalOutput_, 1);
    terminalInput_ = new QLineEdit(termCard);
    terminalInput_->setPlaceholderText(QStringLiteral("输入命令并回车"));
    terminalInput_->installEventFilter(this);
    termLayout->addWidget(terminalInput_);
    body->addWidget(termCard, 6);
    connect(terminalInput_, &QLineEdit::returnPressed, this, &MainWindow::onTerminalEnter);
    appendTerminal(QStringLiteral("[SSH] disconnected\n"));
    return left;
}

QWidget* MainWindow::buildParamPanel() {
    auto* right = new QFrame(this);
    right->setObjectName("panel");
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(12, 12, 12, 12);
    rightLayout->setSpacing(10);
    auto* section = new QLabel(QStringLiteral("参数"), right);
    section->setObjectName("sectionTitle");
    rightLayout->addWidget(section);

    auto* rowsArea = new QWidget(right);
    auto* rowsLayout = new QVBoxLayout(rowsArea);
    rowsLayout->setContentsMargins(0, 0, 0, 0);
    rowsLayout->setSpacing(8);
    const QList<QPair<QString, ParamConfig>> defs = {
        {"target_speed", {1.0, 0.0, 1000.0, true}},
        {"p_l", {0.1, 0.0, 1000.0, false}},
        {"i_l", {0.1, 0.0, 1000.0, false}},
        {"d_l", {0.1, 0.0, 1000.0, false}},
        {"p_r", {0.1, 0.0, 1000.0, false}},
        {"i_r", {0.1, 0.0, 1000.0, false}},
        {"d_r", {0.1, 0.0, 1000.0, false}},
        {"camera_kp", {0.1, 0.0, 1000.0, false}},
    };
    for (const auto& [name, cfg] : defs) {
        auto* row = new ParamRowWidget(name, cfg, rowsArea);
        paramRows_.insert(name, row);
        rowsLayout->addWidget(row);
    }
    rowsLayout->addStretch(1);
    rightLayout->addWidget(rowsArea, 1);

    auto* footer = new QVBoxLayout();
    auto* statusCard = new QFrame(right);
    statusCard->setObjectName("card");
    auto* statusLayout = new QVBoxLayout(statusCard);
    statusLayout->setContentsMargins(12, 10, 12, 10);
    auto* head = new QLabel(QStringLiteral("TCP"), statusCard);
    head->setStyleSheet("color:#e8d4aa;font-weight:700;letter-spacing:0.3px;");
    tcpStatusLabel_ = new QLabel(QStringLiteral("Waiting for TCP client..."), statusCard);
    statusLayout->addWidget(head);
    statusLayout->addWidget(tcpStatusLabel_);
    footer->addWidget(statusCard);

    auto* actions = new QHBoxLayout();
    actions->setSpacing(8);
    auto* saveBtn = new QPushButton(QStringLiteral("手动保存"), right);
    saveBtn->setObjectName("secondaryButton");
    auto* sendBtn = new QPushButton(QStringLiteral("发送参数"), right);
    sendBtn->setObjectName("primaryButton");
    actions->addWidget(saveBtn);
    actions->addWidget(sendBtn);
    footer->addLayout(actions);
    rightLayout->addLayout(footer);
    connect(saveBtn, &QPushButton::clicked, this, &MainWindow::saveCurrentParams);
    connect(sendBtn, &QPushButton::clicked, this, &MainWindow::sendParams);
    return right;
}

void MainWindow::appendTerminal(const QString& rawText) const {
    QString text = rawText;
    text.replace("\r\n", "\n");
    text.replace('\r', '\n');
    text.remove(kAnsiEscapeRe);
    terminalOutput_->moveCursor(QTextCursor::End);
    terminalOutput_->insertPlainText(text);
    terminalOutput_->moveCursor(QTextCursor::End);
}

void MainWindow::startTcpServer() {
    connect(&tcpServer_, &QTcpServer::newConnection, this, [this] {
        while (tcpServer_.hasPendingConnections()) {
            QTcpSocket* sock = tcpServer_.nextPendingConnection();
            if (clientSocket_) {
                sock->disconnectFromHost();
                sock->deleteLater();
                continue;
            }
            clientSocket_ = sock;
            clientAddress_ = sock->peerAddress().toString();
            clientPort_ = sock->peerPort();
            connect(sock, &QTcpSocket::disconnected, this, [this] {
                if (!clientSocket_) return;
                clientSocket_->deleteLater();
                clientSocket_ = nullptr;
                clientAddress_.clear();
                clientPort_ = 0;
            });
        }
    });
    tcpServer_.listen(QHostAddress::AnyIPv4, kServerPort);
}

bool MainWindow::sendPidPacket() {
    if (!clientSocket_) return false;
    const QJsonObject values = currentValues();
    QByteArray payload;
    QDataStream data(&payload, QIODevice::WriteOnly);
    data.setByteOrder(QDataStream::BigEndian);
    data << static_cast<qint32>(values.value("target_speed").toInt())
         << static_cast<float>(values.value("p_l").toDouble())
         << static_cast<float>(values.value("i_l").toDouble())
         << static_cast<float>(values.value("d_l").toDouble())
         << static_cast<float>(values.value("p_r").toDouble())
         << static_cast<float>(values.value("i_r").toDouble())
         << static_cast<float>(values.value("d_r").toDouble())
         << static_cast<float>(values.value("camera_kp").toDouble());
    QByteArray frame;
    QDataStream head(&frame, QIODevice::WriteOnly);
    head.setByteOrder(QDataStream::BigEndian);
    head << static_cast<quint32>(payload.size());
    frame += payload;
    if (clientSocket_->write(frame) != frame.size()) {
        clientSocket_->disconnectFromHost();
        return false;
    }
    return clientSocket_->waitForBytesWritten(1000);
}

void MainWindow::loadCommandHistory() {
    commandHistory_.clear();
    QFile file(commandHistoryPath());
    if (!file.open(QIODevice::ReadOnly)) return;
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isArray()) return;
    for (const auto& item : doc.array()) {
        const QString cmd = item.toString().trimmed();
        if (cmd.isEmpty()) continue;
        commandHistory_.append(cmd);
        if (commandHistory_.size() >= kMaxCommandHistory) break;
    }
}

void MainWindow::saveCommandHistory() const {
    QJsonArray arr;
    for (const QString& cmd : commandHistory_) if (!cmd.trimmed().isEmpty()) arr.append(cmd);
    QFile file(commandHistoryPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    file.write(QJsonDocument(arr).toJson(QJsonDocument::Indented));
}

void MainWindow::rememberCommand(const QString& command) {
    const QString text = command.trimmed();
    if (text.isEmpty()) return;
    commandHistory_.removeAll(text);
    commandHistory_.prepend(text);
    while (commandHistory_.size() > kMaxCommandHistory) commandHistory_.removeLast();
    saveCommandHistory();
}

void MainWindow::loadSshConfig() {
    if (!sshHostEdit_ || !sshPortEdit_ || !sshUserEdit_ || !sshPwdEdit_) return;
    QFile file(sshConfigPath());
    sshProfiles_.clear();

    QString activeName = QStringLiteral("默认");
    if (file.open(QIODevice::ReadOnly)) {
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        if (doc.isObject()) {
            const QJsonObject root = doc.object();
            if (root.contains("profiles")) {
                activeName = root.value("active_profile").toString(activeName);
                const QJsonArray profiles = root.value("profiles").toArray();
                for (const auto& raw : profiles) {
                    const QJsonObject p = raw.toObject();
                    const QString name = p.value("name").toString().trimmed();
                    if (!name.isEmpty()) sshProfiles_.insert(name, p);
                }
            } else {
                QJsonObject legacy = root;
                legacy.insert("name", activeName);
                sshProfiles_.insert(activeName, legacy);
            }
        }
    }

    if (sshProfiles_.isEmpty()) {
        QJsonObject defaultProfile;
        defaultProfile.insert("name", activeName);
        defaultProfile.insert("host", sshHostEdit_->text().trimmed());
        defaultProfile.insert("port", sshPortEdit_->text().trimmed());
        defaultProfile.insert("user", sshUserEdit_->text().trimmed());
        defaultProfile.insert("password", sshPwdEdit_->text());
        sshProfiles_.insert(activeName, defaultProfile);
    }

    sshProfileUiSync_ = true;
    sshProfileCombo_->clear();
    for (auto it = sshProfiles_.begin(); it != sshProfiles_.end(); ++it) {
        sshProfileCombo_->addItem(it.key());
    }
    int idx = sshProfileCombo_->findText(activeName);
    if (idx < 0) idx = 0;
    sshProfileCombo_->setCurrentIndex(idx);
    sshProfileUiSync_ = false;

    onSshProfileChanged(sshProfileCombo_->currentIndex());
    saveSshConfig();
}

QJsonObject MainWindow::currentSshForm() const {
    QJsonObject obj;
    obj.insert("host", sshHostEdit_->text().trimmed());
    obj.insert("port", sshPortEdit_->text().trimmed());
    obj.insert("user", sshUserEdit_->text().trimmed());
    obj.insert("password", sshPwdEdit_->text());
    return obj;
}

void MainWindow::applySshForm(const QJsonObject& profile) {
    sshProfileUiSync_ = true;
    sshHostEdit_->setText(profile.value("host").toString(sshHostEdit_->text()));
    sshPortEdit_->setText(profile.value("port").toString(sshPortEdit_->text()));
    sshUserEdit_->setText(profile.value("user").toString(sshUserEdit_->text()));
    sshPwdEdit_->setText(profile.value("password").toString());
    sshProfileUiSync_ = false;
}

void MainWindow::onSshProfileChanged(const int index) {
    if (sshProfileUiSync_ || index < 0 || !sshProfileCombo_) return;
    const QString name = sshProfileCombo_->itemText(index);
    if (!sshProfiles_.contains(name)) return;
    applySshForm(sshProfiles_.value(name));
    saveSshConfig();
}

void MainWindow::saveNamedSshProfile() {
    bool ok = false;
    QString suggested = sshProfileCombo_ && sshProfileCombo_->currentIndex() >= 0
                            ? sshProfileCombo_->currentText()
                            : QStringLiteral("默认");
    QString name = QInputDialog::getText(this, "保存 SSH 配置", "配置名称：", QLineEdit::Normal, suggested, &ok).trimmed();
    if (!ok || name.isEmpty()) return;
    QJsonObject profile = currentSshForm();
    profile.insert("name", name);
    sshProfiles_.insert(name, profile);

    sshProfileUiSync_ = true;
    if (sshProfileCombo_->findText(name) < 0) sshProfileCombo_->addItem(name);
    sshProfileCombo_->setCurrentText(name);
    sshProfileUiSync_ = false;
    saveSshConfig();
}

void MainWindow::deleteCurrentSshProfile() {
    if (!sshProfileCombo_ || sshProfileCombo_->currentIndex() < 0) return;
    const QString name = sshProfileCombo_->currentText();
    if (sshProfiles_.size() <= 1) return;
    if (QMessageBox::question(this, "删除 SSH 配置", QStringLiteral("确认删除配置“%1”？").arg(name)) != QMessageBox::Yes) return;
    sshProfiles_.remove(name);
    sshProfileUiSync_ = true;
    sshProfileCombo_->removeItem(sshProfileCombo_->currentIndex());
    sshProfileUiSync_ = false;
    onSshProfileChanged(sshProfileCombo_->currentIndex());
    saveSshConfig();
}

void MainWindow::saveSshConfig() {
    if (!sshHostEdit_ || !sshPortEdit_ || !sshUserEdit_ || !sshPwdEdit_ || !sshProfileCombo_) return;
    QString activeName = sshProfileCombo_->currentIndex() >= 0 ? sshProfileCombo_->currentText() : QStringLiteral("默认");
    if (activeName.isEmpty()) activeName = QStringLiteral("默认");

    QJsonObject profile = currentSshForm();
    profile.insert("name", activeName);
    sshProfiles_.insert(activeName, profile);

    QJsonArray profiles;
    for (int i = 0; i < sshProfileCombo_->count(); ++i) {
        const QString name = sshProfileCombo_->itemText(i);
        if (!sshProfiles_.contains(name)) continue;
        QJsonObject p = sshProfiles_.value(name);
        p.insert("name", name);
        profiles.append(p);
    }
    if (profiles.isEmpty()) profiles.append(profile);

    QJsonObject root;
    root.insert("active_profile", activeName);
    root.insert("profiles", profiles);
    QFile out(sshConfigPath());
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
}

void MainWindow::discoverSshDevices() {
    if (!sshDetectedCombo_ || !sshScanButton_) return;
    if (!sshScanButton_->isEnabled()) return;

    sshScanButton_->setEnabled(false);
    sshScanButton_->setText(QStringLiteral("扫描中..."));
    sshDetectedCombo_->clear();
    sshDetectedCombo_->addItem(QStringLiteral("扫描中..."));

    const QString local = localIp(sshHostEdit_ ? sshHostEdit_->text().trimmed() : QString());
    QString prefix = local;
    const int lastDot = prefix.lastIndexOf('.');
    if (lastDot > 0) prefix = prefix.left(lastDot + 1);
    else {
        const QString host = sshHostEdit_ ? sshHostEdit_->text().trimmed() : QString();
        const int hostDot = host.lastIndexOf('.');
        prefix = hostDot > 0 ? host.left(hostDot + 1) : QStringLiteral("192.168.1.");
    }

    QPointer<MainWindow> self(this);
    std::thread([self, prefix, local] {
        QStringList found;
        QString localHost = local;
        const int localLastDot = localHost.lastIndexOf('.');
        if (localLastDot > 0) localHost = localHost.left(localLastDot + 1);

        for (int i = 1; i <= 254; ++i) {
            const QString ip = prefix + QString::number(i);
            if (ip == local) continue;
            QTcpSocket sock;
            sock.connectToHost(ip, 22);
            const bool ok = sock.waitForConnected(35);
            if (ok) {
                found.push_back(ip);
                sock.disconnectFromHost();
            }
            if (!self) return;
        }

        QMetaObject::invokeMethod(self, [self, found] {
            if (!self || !self->sshDetectedCombo_ || !self->sshScanButton_) return;
            self->sshDetectedCombo_->clear();
            if (found.isEmpty()) {
                self->sshDetectedCombo_->addItem(QStringLiteral("未发现 SSH 设备"));
            } else {
                self->sshDetectedCombo_->addItems(found);
                self->sshDetectedCombo_->setCurrentIndex(0);
                self->useSelectedDiscoveredDevice();
            }
            self->sshScanButton_->setEnabled(true);
            self->sshScanButton_->setText(QStringLiteral("扫描"));
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::useSelectedDiscoveredDevice() {
    if (!sshDetectedCombo_ || !sshHostEdit_) return;
    const QString text = sshDetectedCombo_->currentText().trimmed();
    static const QRegularExpression ipRe(QStringLiteral(R"(^\d{1,3}(\.\d{1,3}){3}$)"));
    if (!ipRe.match(text).hasMatch()) return;
    sshHostEdit_->setText(text);
    saveSshConfig();
}

QJsonObject MainWindow::loadHistoryObject() const {
    QFile file(historyPath());
    if (!file.open(QIODevice::ReadOnly)) return {};
    const auto doc = QJsonDocument::fromJson(file.readAll());
    return doc.isObject() ? doc.object() : QJsonObject{};
}

void MainWindow::saveHistoryObject(const QJsonObject& history) const {
    QFile file(historyPath());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;
    file.write(QJsonDocument(history).toJson(QJsonDocument::Indented));
}

void MainWindow::pruneTemporaryHistory() const {
    const QJsonObject history = loadHistoryObject();
    QJsonObject cleaned;
    bool changed = false;
    for (auto it = history.begin(); it != history.end(); ++it) {
        QJsonArray kept;
        for (const auto& raw : it.value().toArray()) {
            const QJsonObject entry = raw.toObject();
            const bool permanent = entry.value("permanent").isUndefined() || entry.value("permanent").toBool(true);
            if (permanent) kept.append(entry);
            else changed = true;
        }
        if (!kept.isEmpty()) cleaned.insert(it.key(), kept);
    }
    if (changed) saveHistoryObject(cleaned);
}

QJsonObject MainWindow::snapshotParamConfigs() const {
    QJsonObject out;
    for (auto it = paramRows_.begin(); it != paramRows_.end(); ++it) {
        const ParamConfig cfg = it.value()->config();
        QJsonObject c;
        c.insert("step", cfg.step);
        c.insert("min_val", cfg.minVal);
        c.insert("max_val", cfg.maxVal);
        out.insert(it.key(), c);
    }
    return out;
}

QJsonObject MainWindow::currentValues() const {
    QJsonObject obj;
    obj.insert("target_speed", static_cast<int>(std::lround(paramRows_.value("target_speed")->value())));
    obj.insert("p_l", paramRows_.value("p_l")->value());
    obj.insert("i_l", paramRows_.value("i_l")->value());
    obj.insert("d_l", paramRows_.value("d_l")->value());
    obj.insert("p_r", paramRows_.value("p_r")->value());
    obj.insert("i_r", paramRows_.value("i_r")->value());
    obj.insert("d_r", paramRows_.value("d_r")->value());
    obj.insert("camera_kp", paramRows_.value("camera_kp")->value());
    return obj;
}

void MainWindow::addHistoryEntry(const bool permanent) const {
    QJsonObject history = loadHistoryObject();
    const QDateTime now = QDateTime::currentDateTime();
    const QString dateKey = now.date().toString("yyyy-MM-dd");
    QJsonArray arr = history.value(dateKey).toArray();
    QJsonObject entry;
    entry.insert("time", now.time().toString("HH:mm:ss"));
    entry.insert("note", "");
    entry.insert("permanent", permanent);
    entry.insert("param_configs", snapshotParamConfigs());
    const QJsonObject vals = currentValues();
    for (auto it = vals.begin(); it != vals.end(); ++it) entry.insert(it.key(), it.value());
    arr.prepend(entry);
    history.insert(dateKey, arr);
    saveHistoryObject(history);
}

void MainWindow::applyParamConfigs(const QJsonObject& saved) {
    for (auto it = saved.begin(); it != saved.end(); ++it) {
        if (!paramRows_.contains(it.key())) continue;
        const QJsonObject cfgObj = it.value().toObject();
        ParamConfig cfg = paramRows_.value(it.key())->config();
        if (cfgObj.contains("step")) cfg.step = cfgObj.value("step").toDouble(cfg.step);
        if (cfgObj.contains("min_val")) cfg.minVal = cfgObj.value("min_val").toDouble(cfg.minVal);
        if (cfgObj.contains("max_val")) cfg.maxVal = cfgObj.value("max_val").toDouble(cfg.maxVal);
        paramRows_.value(it.key())->setConfig(cfg);
    }
}

void MainWindow::applyHistory(const QJsonObject& entry) {
    applyParamConfigs(entry.value("param_configs").toObject());
    for (auto it = paramRows_.begin(); it != paramRows_.end(); ++it) {
        if (!entry.contains(it.key())) continue;
        it.value()->setValue(entry.value(it.key()).toDouble());
    }
}

QString MainWindow::historyText(const QJsonObject& entry) const {
    QStringList lines;
    lines << QStringLiteral("Time: %1").arg(entry.value("time").toString());
    const QString note = entry.value("note").toString();
    lines << QStringLiteral("Note: %1").arg(note.isEmpty() ? QStringLiteral("None") : note);
    lines << QStringLiteral("Saved: %1").arg(entry.value("permanent").toBool(true) ? QStringLiteral("Permanent") : QStringLiteral("Temporary"));
    lines << QStringLiteral("target_speed: %1").arg(entry.value("target_speed").toInt());
    lines << QStringLiteral("p_l: %1").arg(trimFloat(entry.value("p_l").toDouble()));
    lines << QStringLiteral("i_l: %1").arg(trimFloat(entry.value("i_l").toDouble()));
    lines << QStringLiteral("d_l: %1").arg(trimFloat(entry.value("d_l").toDouble()));
    lines << QStringLiteral("p_r: %1").arg(trimFloat(entry.value("p_r").toDouble()));
    lines << QStringLiteral("i_r: %1").arg(trimFloat(entry.value("i_r").toDouble()));
    lines << QStringLiteral("d_r: %1").arg(trimFloat(entry.value("d_r").toDouble()));
    lines << QStringLiteral("camera_kp: %1").arg(trimFloat(entry.value("camera_kp").toDouble()));
    const QJsonObject cfg = entry.value("param_configs").toObject();
    if (!cfg.isEmpty()) {
        lines << "" << "Configs:";
        for (auto it = cfg.begin(); it != cfg.end(); ++it) {
            const QJsonObject c = it.value().toObject();
            lines << QStringLiteral("%1: step=%2, min=%3, max=%4")
                         .arg(it.key(), trimFloat(c.value("step").toDouble()), trimFloat(c.value("min_val").toDouble()), trimFloat(c.value("max_val").toDouble()));
        }
    }
    return lines.join('\n');
}

QString MainWindow::findSshExecutable() const {
    QString ssh = QStandardPaths::findExecutable("ssh");
    if (!ssh.isEmpty()) return ssh;
    return QStandardPaths::findExecutable("plink");
}

bool MainWindow::hasPlink() const {
    return !sshExecutable_.isEmpty() && QFileInfo(sshExecutable_).baseName().compare("plink", Qt::CaseInsensitive) == 0;
}

void MainWindow::connectSsh() {
    disconnectSsh();
    const QString host = sshHostEdit_->text().trimmed();
    const QString user = sshUserEdit_->text().trimmed();
    const QString port = sshPortEdit_->text().trimmed();
    const QString password = sshPwdEdit_->text();
    if (host.isEmpty() || user.isEmpty()) {
        QMessageBox::warning(this, "SSH", "Host and user are required.");
        return;
    }
    saveSshConfig();
    sshExecutable_ = findSshExecutable();
    if (sshExecutable_.isEmpty()) {
        QMessageBox::critical(this, "SSH", "未找到 ssh 或 plink 可执行文件。");
        return;
    }
    sshProcess_ = new QProcess(this);
    sshProcess_->setProcessChannelMode(QProcess::MergedChannels);
    connect(sshProcess_, &QProcess::readyReadStandardOutput, this, [this] {
        appendTerminal(QString::fromUtf8(sshProcess_->readAllStandardOutput()));
    });
    connect(sshProcess_, &QProcess::finished, this, [this] {
        sshStatusLabel_->setText("Disconnected");
        appendTerminal("\n[SSH] disconnected\n");
    });
    QStringList args;
    if (hasPlink()) {
        args << "-ssh" << "-P" << port << "-l" << user;
        if (!password.isEmpty()) args << "-pw" << password;
        args << host;
    } else {
        args << "-tt" << "-p" << port << (user + "@" + host);
    }
    sshProcess_->start(sshExecutable_, args);
    if (!sshProcess_->waitForStarted(4000)) {
        QMessageBox::critical(this, "SSH", "SSH 进程启动失败。");
        sshProcess_->deleteLater();
        sshProcess_ = nullptr;
        return;
    }
    sshStatusLabel_->setText(QStringLiteral("Connected: %1").arg(host));
    remoteCwd_ = "/";
    appendTerminal(QStringLiteral("\n[SSH] connected to %1@%2:%3\n").arg(user, host, port));
    refreshRemoteList();
}

void MainWindow::disconnectSsh() {
    if (sshProcess_) {
        sshProcess_->kill();
        sshProcess_->waitForFinished(1000);
        sshProcess_->deleteLater();
        sshProcess_ = nullptr;
    }
    remoteItems_.clear();
    remoteList_->clear();
    remotePathLabel_->setText("Not connected");
    sshStatusLabel_->setText("Disconnected");
}

QString MainWindow::runRemoteCommand(const QString& command, bool* ok) const {
    if (ok) *ok = false;
    if (sshExecutable_.isEmpty()) return {};
    const QString host = sshHostEdit_->text().trimmed();
    const QString user = sshUserEdit_->text().trimmed();
    const QString port = sshPortEdit_->text().trimmed();
    const QString password = sshPwdEdit_->text();
    QProcess proc;
    QStringList args;
    if (hasPlink()) {
        args << "-batch" << "-P" << port << "-l" << user;
        if (!password.isEmpty()) args << "-pw" << password;
        args << host << command;
    } else {
        args << "-p" << port << "-o" << "BatchMode=yes" << (user + "@" + host) << command;
    }
    proc.start(sshExecutable_, args);
    if (!proc.waitForStarted(3000)) return {};
    if (!proc.waitForFinished(10000)) {
        proc.kill();
        return {};
    }
    const QString out = QString::fromUtf8(proc.readAllStandardOutput());
    const QString err = QString::fromUtf8(proc.readAllStandardError());
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) return err.isEmpty() ? out : err;
    if (ok) *ok = true;
    return out;
}

void MainWindow::refreshRemoteList() {
    if (!sshProcess_) return;
    const QString current = remoteCwd_.isEmpty() ? "/" : remoteCwd_;
    bool ok = false;
    const QString output = runRemoteCommand(QStringLiteral("cd %1 && pwd && ls -1Ap").arg(shellQuote(current)), &ok);
    if (!ok) {
        QMessageBox::warning(this, "Refresh failed", output.isEmpty() ? QStringLiteral("Refresh failed.") : output.trimmed());
        return;
    }
    const QStringList lines = output.split('\n', Qt::SkipEmptyParts);
    if (lines.isEmpty()) return;
    remoteCwd_ = lines.first().trimmed();
    if (remoteCwd_.isEmpty()) remoteCwd_ = "/";
    remoteItems_.clear();
    if (remoteCwd_ != "/") {
        const int slash = remoteCwd_.lastIndexOf('/');
        const QString parent = slash <= 0 ? "/" : remoteCwd_.left(slash);
        remoteItems_.push_back({"..", parent, true});
    }
    for (int i = 1; i < lines.size(); ++i) {
        QString name = lines.at(i).trimmed();
        if (name.isEmpty()) continue;
        const bool isDir = name.endsWith('/');
        if (isDir) name.chop(1);
        const QString path = remoteCwd_ == "/" ? "/" + name : remoteCwd_ + "/" + name;
        remoteItems_.push_back({name, path, isDir});
    }
    remotePathLabel_->setText(remoteCwd_ + QStringLiteral(" (shell)"));
    remoteList_->clear();
    for (const auto& item : remoteItems_) remoteList_->addItem((item.isDir ? "[DIR] " : "      ") + item.name);
}

void MainWindow::onRemoteDoubleClick() {
    const int row = remoteList_->currentRow();
    if (row < 0 || row >= remoteItems_.size()) return;
    const RemoteItem& item = remoteItems_.at(row);
    if (item.isDir) {
        remoteCwd_ = item.path;
        refreshRemoteList();
        return;
    }
    QString cmd = item.path;
    if (item.path.endsWith(".py")) cmd = QStringLiteral("python3 %1").arg(shellQuote(item.path));
    else if (item.path.endsWith(".sh")) cmd = QStringLiteral("bash %1").arg(shellQuote(item.path));
    terminalInput_->setText(cmd);
    onTerminalEnter();
}

void MainWindow::onTerminalEnter() {
    if (!sshProcess_) return;
    const QString cmd = terminalInput_->text();
    if (cmd.trimmed().isEmpty()) return;
    sshProcess_->write((cmd + "\n").toUtf8());
    appendTerminal("> " + cmd + "\n");
    rememberCommand(cmd);
    historyIndex_ = -1;
    terminalInput_->clear();
}

void MainWindow::saveCurrentParams() { addHistoryEntry(true); }

void MainWindow::sendParams() {
    if (sendPidPacket()) {
        addHistoryEntry(false);
        terminalInput_->setFocus();
    }
}

void MainWindow::openHistoryDialog() {
    QDialog dlg(this);
    dlg.setWindowTitle("History");
    dlg.resize(700, 480);
    dlg.setStyleSheet("QDialog{background:#161616;color:#f2ece1;}");
    auto* root = new QVBoxLayout(&dlg);
    auto* top = new QHBoxLayout();
    auto* title = new QLabel("History", &dlg);
    title->setStyleSheet("font-size:16px;font-weight:700;color:#fff3d6;");
    auto* permanentRadio = new QRadioButton(QStringLiteral("永久"), &dlg);
    auto* temporaryRadio = new QRadioButton(QStringLiteral("临时"), &dlg);
    permanentRadio->setChecked(true);
    top->addWidget(title);
    top->addStretch(1);
    top->addWidget(permanentRadio);
    top->addWidget(temporaryRadio);
    root->addLayout(top);

    auto* lists = new QHBoxLayout();
    auto* dateList = new QListWidget(&dlg);
    auto* detailList = new QListWidget(&dlg);
    lists->addWidget(dateList, 2);
    lists->addWidget(detailList, 3);
    root->addLayout(lists, 1);

    auto* detailText = new QPlainTextEdit(&dlg);
    detailText->setReadOnly(true);
    root->addWidget(detailText, 1);

    auto* bar = new QHBoxLayout();
    auto* restoreBtn = new QPushButton("Restore", &dlg);
    restoreBtn->setObjectName("primaryButton");
    auto* noteBtn = new QPushButton("Note", &dlg);
    noteBtn->setObjectName("secondaryButton");
    auto* permanentBtn = new QPushButton(QStringLiteral("设为永久"), &dlg);
    permanentBtn->setObjectName("secondaryButton");
    bar->addWidget(restoreBtn);
    bar->addWidget(noteBtn);
    bar->addWidget(permanentBtn);
    bar->addStretch(1);
    root->addLayout(bar);

    QJsonObject history = loadHistoryObject();
    QStringList visibleDates;
    QVector<QJsonArray> visibleEntries;
    int selectedDate = -1;
    int selectedEntry = -1;

    auto rowTitle = [](const QJsonObject& entry) {
        const QString note = entry.value("note").toString().trimmed();
        const QString prefix = entry.value("permanent").toBool(true) ? "[永久]" : "[临时]";
        return note.isEmpty() ? QStringLiteral("%1 %2").arg(prefix, entry.value("time").toString()) : QStringLiteral("%1 %2 | %3").arg(prefix, entry.value("time").toString(), note);
    };

    auto refreshDates = [&] {
        dateList->clear(); detailList->clear(); detailText->clear();
        visibleDates.clear(); visibleEntries.clear(); selectedDate = -1; selectedEntry = -1;
        QStringList keys = history.keys();
        std::sort(keys.begin(), keys.end(), std::greater<>());
        const bool wantPermanent = permanentRadio->isChecked();
        for (const QString& key : keys) {
            QJsonArray filtered;
            for (const auto& raw : history.value(key).toArray()) {
                const QJsonObject e = raw.toObject();
                if (e.value("permanent").toBool(true) == wantPermanent) filtered.append(e);
            }
            if (filtered.isEmpty()) continue;
            visibleDates.push_back(key);
            visibleEntries.push_back(filtered);
            dateList->addItem(QStringLiteral("%1 (%2)").arg(key).arg(filtered.size()));
        }
        if (dateList->count() > 0) dateList->setCurrentRow(0);
        else detailText->setPlainText("No history");
    };

    auto showEntries = [&] {
        detailList->clear(); detailText->clear();
        selectedDate = dateList->currentRow(); selectedEntry = -1;
        if (selectedDate < 0 || selectedDate >= visibleEntries.size()) return;
        const QJsonArray& arr = visibleEntries.at(selectedDate);
        for (const auto& raw : arr) detailList->addItem(rowTitle(raw.toObject()));
        if (detailList->count() > 0) detailList->setCurrentRow(0);
    };

    auto showDetail = [&] {
        detailText->clear();
        selectedEntry = detailList->currentRow();
        if (selectedDate < 0 || selectedDate >= visibleEntries.size()) return;
        const QJsonArray& arr = visibleEntries.at(selectedDate);
        if (selectedEntry < 0 || selectedEntry >= arr.size()) return;
        detailText->setPlainText(historyText(arr.at(selectedEntry).toObject()));
    };

    auto updateSelectedInStorage = [&](const QJsonObject& updated) {
        if (selectedDate < 0 || selectedDate >= visibleDates.size() || selectedEntry < 0) return;
        QJsonArray arr = history.value(visibleDates.at(selectedDate)).toArray();
        const QString selectedTime = visibleEntries.at(selectedDate).at(selectedEntry).toObject().value("time").toString();
        for (int i = 0; i < arr.size(); ++i) {
            if (arr.at(i).toObject().value("time").toString() == selectedTime) {
                arr.replace(i, updated);
                break;
            }
        }
        history.insert(visibleDates.at(selectedDate), arr);
        saveHistoryObject(history);
    };

    connect(dateList, &QListWidget::currentRowChanged, &dlg, [&] { showEntries(); });
    connect(detailList, &QListWidget::currentRowChanged, &dlg, [&] { showDetail(); });
    connect(permanentRadio, &QRadioButton::toggled, &dlg, [&] { refreshDates(); });
    connect(temporaryRadio, &QRadioButton::toggled, &dlg, [&] { refreshDates(); });
    connect(restoreBtn, &QPushButton::clicked, &dlg, [&] {
        if (selectedDate < 0 || selectedDate >= visibleEntries.size() || selectedEntry < 0) return;
        applyHistory(visibleEntries.at(selectedDate).at(selectedEntry).toObject());
    });
    connect(noteBtn, &QPushButton::clicked, &dlg, [&] {
        if (selectedDate < 0 || selectedDate >= visibleEntries.size() || selectedEntry < 0) return;
        QJsonObject entry = visibleEntries[selectedDate].at(selectedEntry).toObject();
        bool ok = false;
        const QString note = QInputDialog::getText(&dlg, "Note", "Edit note:", QLineEdit::Normal, entry.value("note").toString(), &ok);
        if (!ok) return;
        entry.insert("note", note.trimmed());
        visibleEntries[selectedDate].replace(selectedEntry, entry);
        updateSelectedInStorage(entry);
        detailList->item(selectedEntry)->setText(rowTitle(entry));
        showDetail();
    });
    connect(permanentBtn, &QPushButton::clicked, &dlg, [&] {
        if (selectedDate < 0 || selectedDate >= visibleEntries.size() || selectedEntry < 0) return;
        QJsonObject entry = visibleEntries[selectedDate].at(selectedEntry).toObject();
        if (entry.value("permanent").toBool(false)) return;
        entry.insert("permanent", true);
        updateSelectedInStorage(entry);
        refreshDates();
    });
    refreshDates();
    dlg.exec();
}

QString MainWindow::localIp(const QString& preferredHost) const {
    const QString prefix = preferredHost.section('.', 0, 2);
    for (const QHostAddress& addr : QNetworkInterface::allAddresses()) {
        if (addr.protocol() == QAbstractSocket::IPv4Protocol && !addr.isLoopback() && addr.toString().startsWith(prefix)) return addr.toString();
    }
    for (const QHostAddress& addr : QNetworkInterface::allAddresses()) {
        if (addr.protocol() == QAbstractSocket::IPv4Protocol && !addr.isLoopback()) return addr.toString();
    }
    return "Unknown";
}

void MainWindow::startStatusTimer() {
    auto* timer = new QTimer(this);
    auto update = [this] {
        if (clientSocket_) tcpStatusLabel_->setText(QStringLiteral("Connected: %1:%2").arg(clientAddress_).arg(clientPort_));
        else tcpStatusLabel_->setText("Waiting for TCP client...");
        localIpLabel_->setText(QStringLiteral("本机地址: %1").arg(localIp(sshHostEdit_->text().trimmed())));
    };
    connect(timer, &QTimer::timeout, this, update);
    timer->start(1000);
    update();
}

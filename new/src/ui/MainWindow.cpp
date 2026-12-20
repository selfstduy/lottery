#include "ui/MainWindow.h"

#include "db/DatabaseManager.h"
#include "print/PrintService.h"

#include <QAbstractItemView>
#include <QAction>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDate>
#include <QDateTime>
#include <QDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QGridLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLabel>
#include <QLineEdit>
#include <QInputDialog>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QProcess>
#include <QPushButton>
#include <QPrinterInfo>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>
#include <memory>
#include <algorithm>

namespace {

// options per panel index
const QStringList kPanel0Options = {"3D单选", "3D组选", "1D", "2D", "猜2D"};
const QStringList kPanel1Options = {"3D组三复式", "3D组六复式", "单选单复式", "单选双复式"};
const QStringList kPanel2Options = {"3D复式"};
const QStringList kPanel3Options = {"单选全胆拖", "组选全胆拖", "组三胆拖", "组六胆拖", "组三单选胆拖", "组六单选胆拖"};
const QStringList kPanel4Options = {"选一单式", "选二单式", "选三单式", "选四单式",
                                    "选二复式", "选三复式", "选四复式", "选五复式", "选五胆拖"};

const QList<QStringList> kPanelOptions = {
    kPanel0Options, kPanel1Options, kPanel2Options, kPanel3Options, kPanel4Options
};

const char kLicensedMachineCode[] = "B025AA8D8A51BFCBFBFF000B0671";
const char kLegacyVersion[] = "1.0.0.6";

QLineEdit *makeNumberEdit(QWidget *parent, int w = 52)
{
    auto *e = new QLineEdit(parent);
    e->setAlignment(Qt::AlignCenter);
    e->setMaxLength(3);
    e->setFixedWidth(w);
    return e;
}

QString randomHexGroups(const QList<int> &groups)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    QStringList parts;
    parts.reserve(groups.size());

    for (int groupLength : groups) {
        QString part;
        part.reserve(groupLength);
        for (int i = 0; i < groupLength; ++i) {
            part.append(QLatin1Char(kHex[QRandomGenerator::global()->bounded(16)]));
        }
        parts.append(part);
    }
    return parts.join('-');
}

QString nextSalePeriodToken(const QString &issue)
{
    bool ok = false;
    const int issueNumber = issue.right(3).toInt(&ok);
    if (!ok) {
        return QString();
    }

    const int token = issueNumber - 47;
    return QString::number(token > 0 ? token : issueNumber);
}

int combinationCount(int n, int k)
{
    if (n < k || k <= 0) {
        return 0;
    }

    int result = 1;
    for (int i = 1; i <= k; ++i) {
        result = result * (n - k + i) / i;
    }
    return result;
}

bool danSubsetOfCombo(const QSet<QString> &dan, const QString &a, const QString &b, const QString &c)
{
    const QSet<QString> combo{a, b, c};
    for (const QString &digit : dan) {
        if (!combo.contains(digit)) {
            return false;
        }
    }
    return true;
}

void insertDistinctPerms(QSet<QString> &seen, const QString &a, const QString &b, const QString &c)
{
    QStringList sorted{a, b, c};
    std::sort(sorted.begin(), sorted.end());
    do {
        seen.insert(sorted.join(QLatin1Char(',')));
    } while (std::next_permutation(sorted.begin(), sorted.end()));
}

QStringList sortedUniquePool(const QSet<QString> &dan, const QSet<QString> &tuo)
{
    QSet<QString> pool = dan;
    pool.unite(tuo);
    QStringList values = QStringList(pool.begin(), pool.end());
    std::sort(values.begin(), values.end());
    return values;
}

class PlayComboItemDelegate : public QStyledItemDelegate
{
public:
    explicit PlayComboItemDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent)
    {
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        const bool highlighted = option.state.testFlag(QStyle::State_Selected)
            || option.state.testFlag(QStyle::State_MouseOver);

        painter->save();
        painter->fillRect(option.rect, highlighted ? QColor(0x16, 0x88, 0xc7) : Qt::white);
        painter->setPen(highlighted ? Qt::white : Qt::black);
        painter->drawText(option.rect.adjusted(6, 0, -6, 0),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          index.data(Qt::DisplayRole).toString());
        painter->restore();
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QSize size = QStyledItemDelegate::sizeHint(option, index);
        size.setHeight(qMax(size.height(), 24));
        return size;
    }
};

void applyLegacyComboPopupStyle(QComboBox *combo, int width)
{
    combo->setItemDelegate(new PlayComboItemDelegate(combo));
    combo->view()->setMouseTracking(true);
    combo->setFixedWidth(width);
    combo->view()->setMinimumWidth(width);
    combo->setStyleSheet(
        "QComboBox { border: 1px solid #808080; background: white; padding-left: 3px; }"
        "QComboBox QAbstractItemView { border: 1px solid #808080; outline: none; }");
}

class RefreshingPrinterComboBox : public QComboBox
{
public:
    using QComboBox::QComboBox;

    std::function<void()> beforePopup;

    void showPopup() override
    {
        if (beforePopup) {
            beforePopup();
        }
        QComboBox::showPopup();
    }
};

} // namespace

MainWindow::MainWindow(DatabaseManager &databaseManager, QWidget *parent)
    : QMainWindow(parent)
    , m_settings(databaseManager.database())
{
    setWindowTitle("ASA v1.0.6.6");
    setFixedSize(680, 648);
    m_drawNetwork = new QNetworkAccessManager(this);

    setCentralWidget(createPrintTab());
    menuBar()->hide();

    setStyleSheet(
        "QGroupBox { font-weight: bold; border: 1px solid #b0b0b0;"
        "  margin-top: 8px; padding: 6px 4px 4px 4px; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 3px; }"
        "QPushButton { min-height: 22px; padding: 1px 10px; }"
        "QPushButton[primary=\"true\"] { background: rgb(255, 128, 0); color: white;"
        "  border: 1px solid rgb(230, 115, 0); }"
        "QPushButton[modeBtn=\"true\"]:!checked { background: #444444; color: white;"
        "  border: 1px solid #222222; font-weight: bold; }"
        "QPushButton[modeBtn=\"true\"]:checked { background: rgb(255, 128, 0); color: white;"
        "  border: 1px solid rgb(230, 115, 0); font-weight: bold; }"
        "QLineEdit, QComboBox, QSpinBox { border: 1px solid #b0b0b0; background: white; }"
        "QComboBox QAbstractItemView { border: 1px solid #b0b0b0; outline: none; }");

    statusBar()->showMessage("就绪");
    loadSettings();
    refreshVerificationCode();
    refreshTicketMetadata();

    connect(&m_apiClient, &ApiClient::responseReady, this, &MainWindow::handleApiResponse);
}

// ---------------------------------------------------------------------------
// createPrintTab
// ---------------------------------------------------------------------------
QWidget *MainWindow::createPrintTab()
{
    auto *page = new QWidget();
    auto *root = new QVBoxLayout(page);
    root->setContentsMargins(6, 4, 6, 4);
    root->setSpacing(4);

    // --- top row: 用户信息 + 打印机设置 ---
    auto *topRow = new QHBoxLayout();

    auto *userBox = new QGroupBox("用户信息", page);
    auto *userForm = new QFormLayout(userBox);
    userForm->setSpacing(4);
    m_userIdEdit   = new QLineEdit("0", userBox);
    m_userNoteEdit = new QLineEdit("管理员", userBox);
    auto *loginBtn = new QPushButton("登录/查询", userBox);
    loginBtn->setProperty("primary", true);
    userForm->addRow("用户 I D:", m_userIdEdit);
    userForm->addRow("用户备注:", m_userNoteEdit);
    userForm->addRow(QString(), loginBtn);
    userBox->setFixedWidth(190);
    connect(loginBtn, &QPushButton::clicked, this, &MainWindow::loginAccount);

    auto *printerBox = new QGroupBox("打印机设置", page);
    auto *pg = new QGridLayout(printerBox);
    pg->setSpacing(4);
    auto *printerCombo = new RefreshingPrinterComboBox(printerBox);
    m_printerCombo    = printerCombo;
    m_printerCombo->setItemDelegate(new PlayComboItemDelegate(m_printerCombo));
    m_printerCombo->view()->setMouseTracking(true);
    m_widthSpin       = new QSpinBox(printerBox);
    m_rightOffsetSpin = new QSpinBox(printerBox);
    m_topOffsetSpin   = new QSpinBox(printerBox);
    m_widthSpin->setRange(100, 3000);
    m_rightOffsetSpin->setRange(-1000, 1000);
    m_topOffsetSpin->setRange(-1000, 1000);

    auto refreshPrinterList = [this](const QString &preferred = QString()) {
        const QString current = preferred.isEmpty()
            ? (m_printerCombo ? m_printerCombo->currentText() : QString())
            : preferred;

        m_printerCombo->clear();
        for (const QPrinterInfo &info : QPrinterInfo::availablePrinters()) {
            m_printerCombo->addItem(info.printerName());
        }

        const int currentIndex = current.isEmpty() ? -1 : m_printerCombo->findText(current);
        if (currentIndex >= 0) {
            m_printerCombo->setCurrentIndex(currentIndex);
            return;
        }

        const QPrinterInfo defaultPrinter = QPrinterInfo::defaultPrinter();
        const int defaultIndex = m_printerCombo->findText(defaultPrinter.printerName());
        if (defaultIndex >= 0) {
            m_printerCombo->setCurrentIndex(defaultIndex);
        }
    };
    refreshPrinterList();

    auto *propBtn    = new QPushButton("属性",     printerBox);
    auto *defaultBtn = new QPushButton("默认打印机", printerBox);
    propBtn->setProperty("primary", true);
    defaultBtn->setProperty("primary", true);

    pg->addWidget(new QLabel("设备名称:", printerBox), 0, 0);
    pg->addWidget(m_printerCombo,  0, 1, 1, 3);
    pg->addWidget(propBtn,         0, 4);
    pg->addWidget(new QLabel("宽度:",   printerBox), 1, 0);
    pg->addWidget(m_widthSpin,     1, 1);
    pg->addWidget(new QLabel("右偏移:", printerBox), 1, 2);
    pg->addWidget(m_rightOffsetSpin, 1, 3);
    pg->addWidget(new QLabel("顶偏移:", printerBox), 1, 4);
    pg->addWidget(m_topOffsetSpin, 1, 5);
    pg->addWidget(defaultBtn,      2, 4, 1, 2);

    topRow->addWidget(userBox);
    topRow->addWidget(printerBox, 1);

    printerCombo->beforePopup = [refreshPrinterList]() { refreshPrinterList(); };
    connect(propBtn, &QPushButton::clicked, this, [this]() {
        const QString printerName = m_printerCombo->currentText().trimmed();
        if (printerName.isEmpty()) {
            QMessageBox::information(this, "未选择打印机", "请先连接并选择打印机。");
            return;
        }
        QProcess::startDetached("rundll32.exe", {"printui.dll,PrintUIEntry", "/p", "/n", printerName});
    });
    connect(defaultBtn, &QPushButton::clicked, this, [this, refreshPrinterList]() {
        const QString printerName = m_printerCombo->currentText().trimmed();
        if (printerName.isEmpty()) {
            QMessageBox::information(this, "未选择打印机", "请先连接并选择打印机。");
            return;
        }
        QProcess::startDetached("rundll32.exe", {"printui.dll,PrintUIEntry", "/y", "/n", printerName});
        refreshPrinterList(printerName);
        setStatus("已请求设置默认打印机：" + printerName);
    });

    // --- 订单信息行: 串码 + 复选框 + 清空 ---
    auto *orderBox = new QGroupBox("订单信息", page);
    auto *orderLayout = new QHBoxLayout(orderBox);
    orderLayout->setSpacing(6);
    m_serialEdit = new QLineEdit(orderBox);
    m_serialEdit->setPlaceholderText("串码");
    m_quantityDefaultCheck = new QCheckBox("数量默认1", orderBox);
    m_clearPlayCheck       = new QCheckBox("清除玩法",  orderBox);
    auto *clearBtn = new QPushButton("清空", orderBox);
    clearBtn->setProperty("primary", true);
    orderLayout->addWidget(new QLabel("串码:", orderBox));
    orderLayout->addWidget(m_serialEdit, 1);
    orderLayout->addWidget(m_quantityDefaultCheck);
    orderLayout->addWidget(m_clearPlayCheck);
    orderLayout->addWidget(clearBtn);

    // --- 玩法模式按钮 (tab-style) ---
    auto *modeRow = new QHBoxLayout();
    modeRow->setSpacing(0);
    const QStringList modeNames = {"3D单选/组选/2D", "3D组选复式", "3D复式", "3D胆拖", "快乐8复式"};
    auto *modeGroup = new QButtonGroup(page);
    modeGroup->setExclusive(true);
    for (int i = 0; i < modeNames.size(); ++i) {
        auto *btn = new QPushButton(modeNames.at(i), page);
        btn->setCheckable(true);
        btn->setProperty("modeBtn", true);
        if (i == 0) btn->setChecked(true);
        modeGroup->addButton(btn, i);
        modeRow->addWidget(btn);
    }
    modeRow->addStretch();

    connect(modeGroup, &QButtonGroup::idClicked, this, &MainWindow::switchPanel);

    // --- 玩法下拉 ---
    auto *playRow = new QHBoxLayout();
    playRow->setSpacing(6);
    m_playCombo = new QComboBox(page);
    m_playCombo->setItemDelegate(new PlayComboItemDelegate(m_playCombo));
    m_playCombo->view()->setMouseTracking(true);
    m_playCombo->addItems(kPanel0Options);
    m_playCombo->setFixedWidth(180);
    connect(m_playCombo, &QComboBox::currentTextChanged, this, &MainWindow::refreshTicketPrice);
    playRow->addWidget(new QLabel("玩法:", page));
    playRow->addWidget(m_playCombo);
    playRow->addStretch();

    // --- 输入面板 (stacked) ---
    m_inputStack = new QStackedWidget(page);
    m_inputStack->addWidget(buildPanel0());
    m_inputStack->addWidget(buildPanel1());
    m_inputStack->addWidget(buildPanel2());
    m_inputStack->addWidget(buildPanel3());
    m_inputStack->addWidget(buildPanel4());
    m_inputStack->setCurrentIndex(0);

    // --- 底部票据信息 ---
    auto *ticketGrid = new QGridLayout();
    ticketGrid->setSpacing(4);
    m_priceEdit       = new QLineEdit("10.00", page);
    m_drawNumberEdit  = new QLineEdit(page);
    m_redeemCheck     = new QCheckBox("兑奖", page);
    auto *updateDrawBtn = new QPushButton("更新", page);
    auto *attachRedeemBtn = new QPushButton("附兑奖", page);
    updateDrawBtn->setProperty("primary", true);
    attachRedeemBtn->setProperty("primary", true);
    m_saleIssueEdit   = new QLineEdit(page);
    m_salePeriodEdit  = new QLineEdit(page);
    m_saleTimeEdit    = new QLineEdit(
        QDateTime::currentDateTime().toString("yyyy/MM/dd-HH:mm:ss"), page);
    m_autoTimeCheck   = new QCheckBox("自动", page);
    m_autoTimeCheck->setChecked(true);
    m_verificationCodeEdit = new QLineEdit(page);
    m_activityEdit    = new QLineEdit(page);
    m_addressEdit     = new QLineEdit(page);

    m_priceEdit->setFixedWidth(80);
    updateDrawBtn->setFixedWidth(58);

    ticketGrid->addWidget(new QLabel("价格",     page), 0, 0);
    ticketGrid->addWidget(m_priceEdit,            0, 1);
    ticketGrid->addWidget(new QLabel("开奖号:",   page), 0, 2);
    ticketGrid->addWidget(m_drawNumberEdit,        0, 3);
    ticketGrid->addWidget(updateDrawBtn,           0, 4);
    ticketGrid->addWidget(m_redeemCheck,           0, 5);
    ticketGrid->addWidget(attachRedeemBtn,         0, 6);

    ticketGrid->addWidget(new QLabel("销售期:",   page), 1, 0);
    ticketGrid->addWidget(m_saleIssueEdit,         1, 1);
    ticketGrid->addWidget(m_salePeriodEdit,        1, 2);
    ticketGrid->addWidget(m_saleTimeEdit,          1, 3);
    ticketGrid->addWidget(m_autoTimeCheck,         1, 4);

    ticketGrid->addWidget(new QLabel("验票码:",   page), 2, 0);
    ticketGrid->addWidget(m_verificationCodeEdit,  2, 1, 1, 6);

    ticketGrid->addWidget(new QLabel("活动:",     page), 3, 0);
    ticketGrid->addWidget(m_activityEdit,          3, 1, 1, 2);
    ticketGrid->addWidget(new QLabel("地址:",     page), 3, 3);
    ticketGrid->addWidget(m_addressEdit,           3, 4, 1, 3);

    ticketGrid->setColumnStretch(3, 1);

    // --- 底部按钮行 ---
    auto *btnRow = new QHBoxLayout();
    auto *joinBtn    = new QPushButton("合买选号", page);
    auto *histBtn    = new QPushButton("历史",     page);
    auto *saveBtn    = new QPushButton("保存",     page);
    auto *printBtn   = new QPushButton("开始打印", page);
    joinBtn->setProperty("primary", true);
    printBtn->setProperty("primary", true);
    btnRow->addWidget(joinBtn);
    btnRow->addStretch();
    btnRow->addWidget(histBtn);
    btnRow->addWidget(saveBtn);
    btnRow->addWidget(printBtn);

    connect(clearBtn,   &QPushButton::clicked, this, &MainWindow::clearCurrentPanel);
    connect(updateDrawBtn, &QPushButton::clicked, this, &MainWindow::refreshTicketMetadata);
    connect(joinBtn,    &QPushButton::clicked, this, &MainWindow::joinGroupPurchase);
    connect(histBtn,    &QPushButton::clicked, this, &MainWindow::showPrintHistoryWindow);
    connect(saveBtn,    &QPushButton::clicked, this, &MainWindow::saveSettings);
    connect(printBtn,   &QPushButton::clicked, this, &MainWindow::printTicket);
    for (QLineEdit *edit : std::as_const(m_p0Edits)) {
        connect(edit, &QLineEdit::textChanged, this, &MainWindow::refreshTicketPrice);
    }
    for (QSpinBox *spin : std::as_const(m_p0Spins)) {
        connect(spin, &QSpinBox::valueChanged, this, &MainWindow::refreshTicketPrice);
    }
    for (QLineEdit *edit : std::as_const(m_p1Edits)) {
        connect(edit, &QLineEdit::textChanged, this, &MainWindow::refreshTicketPrice);
    }
    connect(m_p1Spin, &QSpinBox::valueChanged, this, &MainWindow::refreshTicketPrice);
    for (QLineEdit *edit : std::as_const(m_p3DanEdits)) {
        connect(edit, &QLineEdit::textChanged, this, &MainWindow::refreshTicketPrice);
    }
    for (QLineEdit *edit : std::as_const(m_p3TuoEdits)) {
        connect(edit, &QLineEdit::textChanged, this, &MainWindow::refreshTicketPrice);
    }
    connect(m_p3Spin, &QSpinBox::valueChanged, this, &MainWindow::refreshTicketPrice);
    for (QLineEdit *edit : std::as_const(m_p4SingleEdits)) {
        connect(edit, &QLineEdit::textChanged, this, &MainWindow::refreshTicketPrice);
    }
    for (QLineEdit *edit : std::as_const(m_p4Edits)) {
        connect(edit, &QLineEdit::textChanged, this, &MainWindow::refreshTicketPrice);
    }
    connect(m_p4Spin, &QSpinBox::valueChanged, this, &MainWindow::refreshTicketPrice);
    refreshTicketPrice();

    root->addLayout(topRow);
    root->addWidget(orderBox);
    root->addLayout(modeRow);
    root->addLayout(playRow);
    root->addWidget(m_inputStack, 1);
    root->addLayout(ticketGrid);
    root->addLayout(btnRow);

    return page;
}

// ---------------------------------------------------------------------------
// Panel builders
// ---------------------------------------------------------------------------

QWidget *MainWindow::buildPanel0()
{
    auto *w = new QWidget();
    auto *grid = new QGridLayout(w);
    grid->setSpacing(6);
    grid->setContentsMargins(4, 4, 4, 4);

    for (int row = 0; row < 5; ++row) {
        auto *lbl = new QLabel(QString::number(row + 1), w);
        lbl->setAlignment(Qt::AlignCenter);
        lbl->setFixedWidth(20);
        grid->addWidget(lbl, row, 0);

        for (int col = 0; col < 3; ++col) {
            auto *e = makeNumberEdit(w);
            e->setMaxLength(1);
            m_p0Edits.append(e);
            grid->addWidget(e, row, col + 1);
        }

        grid->addWidget(new QLabel("数量", w), row, 4);
        auto *spin = new QSpinBox(w);
        spin->setRange(0, 9999);
        spin->setValue(0);
        spin->setSpecialValueText(" "); // 0 时显示空白，让用户自行输入
        spin->setFixedWidth(60);
        m_p0Spins.append(spin);
        grid->addWidget(spin, row, 5);
    }

    // 输入一个数字后自动跳到下一个输入框 (row 内 0→1→2, 行末跳下一行首)
    const int editCount = m_p0Edits.size();
    for (int i = 0; i < editCount - 1; ++i) {
        QLineEdit *cur  = m_p0Edits.at(i);
        QLineEdit *next = m_p0Edits.at(i + 1);
        connect(cur, &QLineEdit::textChanged, next, [cur, next](const QString &text) {
            if (text.length() >= cur->maxLength()) {
                next->setFocus();
                next->selectAll();
            }
        });
    }

    grid->setColumnStretch(6, 1);
    return w;
}

QWidget *MainWindow::buildPanel1()
{
    auto *w = new QWidget();
    auto *grid = new QGridLayout(w);
    grid->setSpacing(10);
    grid->setContentsMargins(42, 22, 4, 4);

    for (int i = 0; i < 10; ++i) {
        const int row = i / 5;
        const int column = (i % 5) * 2;
        auto *e = makeNumberEdit(w, 74);
        m_p1Edits.append(e);
        grid->addWidget(e, row, column);
        if (i % 5 != 4) {
            auto *plus = new QLabel("+", w);
            plus->setAlignment(Qt::AlignCenter);
            grid->addWidget(plus, row, column + 1);
        }
    }

    m_p1Spin = new QSpinBox(w);
    m_p1Spin->setRange(1, 9999);
    m_p1Spin->setValue(1);
    m_p1Spin->setFixedWidth(70);
    grid->addWidget(new QLabel("数量", w), 2, 7, Qt::AlignRight);
    grid->addWidget(m_p1Spin, 2, 8);
    grid->setColumnStretch(10, 1);
    grid->setRowStretch(3, 1);
    return w;
}

QWidget *MainWindow::buildPanel2()
{
    auto *w = new QWidget();
    auto *vbox = new QVBoxLayout(w);
    vbox->setContentsMargins(4, 4, 4, 4);
    vbox->setSpacing(6);

    auto *gw = new QWidget(w);
    auto *gg = new QGridLayout(gw);
    gg->setSpacing(6);
    gg->setContentsMargins(0, 0, 0, 0);

    const QStringList positions = {"百位", "十位", "个位"};
    for (int row = 0; row < 3; ++row) {
        gg->addWidget(new QLabel(positions.at(row), gw), row, 0);
        for (int col = 0; col < 10; ++col) {
            auto *e = makeNumberEdit(gw, 38);
            e->setPlaceholderText(QString::number(col));
            m_p2Edits.append(e);
            gg->addWidget(e, row, col + 1);
        }
    }

    m_p2Spin = new QSpinBox(w);
    m_p2Spin->setRange(1, 9999);
    m_p2Spin->setValue(1);
    m_p2Spin->setFixedWidth(70);

    auto *mr = new QHBoxLayout();
    mr->addStretch();
    mr->addWidget(new QLabel("数量", w));
    mr->addWidget(m_p2Spin);

    vbox->addWidget(gw);
    vbox->addLayout(mr);
    vbox->addStretch();
    return w;
}

QWidget *MainWindow::buildPanel3()
{
    auto *w = new QWidget();
    auto *vbox = new QVBoxLayout(w);
    vbox->setSpacing(6);
    vbox->setContentsMargins(4, 4, 4, 4);

    auto *danRow = new QHBoxLayout();
    danRow->setSpacing(6);
    danRow->addWidget(new QLabel("胆码:", w));
    for (int i = 0; i < 2; ++i) {
        auto *e = makeNumberEdit(w);
        m_p3DanEdits.append(e);
        danRow->addWidget(e);
    }
    danRow->addStretch();

    auto *tuoRow = new QHBoxLayout();
    tuoRow->setSpacing(6);
    tuoRow->addWidget(new QLabel("拖码:", w));
    for (int i = 0; i < 9; ++i) {
        auto *e = makeNumberEdit(w);
        m_p3TuoEdits.append(e);
        tuoRow->addWidget(e);
    }
    tuoRow->addStretch();

    auto *multRow = new QHBoxLayout();
    multRow->addStretch();
    multRow->addWidget(new QLabel("数量", w));
    m_p3Spin = new QSpinBox(w);
    m_p3Spin->setRange(1, 9999);
    m_p3Spin->setValue(1);
    m_p3Spin->setFixedWidth(70);
    multRow->addWidget(m_p3Spin);

    vbox->addLayout(danRow);
    vbox->addLayout(tuoRow);
    vbox->addLayout(multRow);
    vbox->addStretch();
    return w;
}

QWidget *MainWindow::buildPanel4()
{
    auto *w = new QWidget();
    auto *vbox = new QVBoxLayout(w);
    vbox->setSpacing(6);
    vbox->setContentsMargins(4, 4, 4, 4);

    m_p4SingleWidget = new QWidget(w);
    auto *singleRow = new QHBoxLayout(m_p4SingleWidget);
    singleRow->setContentsMargins(42, 22, 4, 4);
    singleRow->setSpacing(10);
    for (int i = 0; i < 4; ++i) {
        auto *edit = makeNumberEdit(m_p4SingleWidget, 74);
        m_p4SingleEdits.append(edit);
        singleRow->addWidget(edit);
        if (i < 3) {
            auto *plus = new QLabel("+", m_p4SingleWidget);
            plus->setAlignment(Qt::AlignCenter);
            m_p4SinglePlusLabels.append(plus);
            singleRow->addWidget(plus);
        }
    }
    singleRow->addStretch();

    m_p4TitleLabel = new QLabel("标题:", w);
    m_p4TitleEdit = new QLineEdit(w);
    m_p4TitleEdit->setFixedWidth(200);

    m_p4GridWidget = new QWidget(w);
    m_p4NumGrid = new QGridLayout(m_p4GridWidget);
    m_p4NumGrid->setSpacing(10);
    m_p4NumGrid->setContentsMargins(42, 22, 4, 4);
    for (int i = 0; i < 11; ++i) {
        const int row = (i < 10) ? (i / 5) : 2;
        const int column = (i < 10) ? ((i % 5) * 2) : 0;
        auto *e = makeNumberEdit(m_p4GridWidget, 74);
        m_p4Edits.append(e);
        m_p4NumGrid->addWidget(e, row, column);
        if (i % 5 != 4 && i < 9) {
            auto *plus = new QLabel("+", m_p4GridWidget);
            plus->setAlignment(Qt::AlignCenter);
            m_p4NumGrid->addWidget(plus, row, column + 1);
        }
    }
    m_p4NumGrid->addWidget(new QLabel("数量", m_p4GridWidget), 2, 7, Qt::AlignRight);
    m_p4Spin = new QSpinBox(m_p4GridWidget);
    m_p4Spin->setRange(1, 9999);
    m_p4Spin->setValue(1);
    m_p4Spin->setFixedWidth(70);
    m_p4NumGrid->addWidget(m_p4Spin, 2, 8);
    m_p4NumGrid->setColumnStretch(10, 1);
    m_p4NumGrid->setRowStretch(3, 1);

    m_p4QuantityWidget = new QWidget(w);
    m_p4QuantityLayout = new QHBoxLayout(m_p4QuantityWidget);
    m_p4QuantityLayout->setContentsMargins(42, 0, 4, 4);
    m_p4QuantityLayout->addStretch();
    m_p4QuantityLayout->addWidget(new QLabel("数量", m_p4QuantityWidget));

    vbox->addWidget(m_p4SingleWidget);
    vbox->addWidget(m_p4GridWidget);
    vbox->addWidget(m_p4QuantityWidget);
    vbox->addStretch();
    updateKuaile8PanelMode();
    return w;
}

// ---------------------------------------------------------------------------
// Slots
// ---------------------------------------------------------------------------

void MainWindow::switchPanel(int index)
{
    m_activePanel = index;
    m_inputStack->setCurrentIndex(index);
    m_playCombo->blockSignals(true);
    m_playCombo->clear();
    m_playCombo->addItems(kPanelOptions.at(index));
    m_playCombo->blockSignals(false);
    refreshTicketPrice();
}

void MainWindow::clearCurrentPanel()
{
    switch (m_activePanel) {
    case 0:
        for (QLineEdit *e : std::as_const(m_p0Edits)) e->clear();
        for (QSpinBox  *s : std::as_const(m_p0Spins)) s->setValue(0);
        break;
    case 1:
        for (QLineEdit *e : std::as_const(m_p1Edits)) e->clear();
        m_p1Spin->setValue(1);
        break;
    case 2:
        for (QLineEdit *e : std::as_const(m_p2Edits)) e->clear();
        m_p2Spin->setValue(1);
        break;
    case 3:
        for (QLineEdit *e : std::as_const(m_p3DanEdits)) e->clear();
        for (QLineEdit *e : std::as_const(m_p3TuoEdits)) e->clear();
        m_p3Spin->setValue(1);
        break;
    case 4:
        m_p4TitleEdit->clear();
        for (QLineEdit *e : std::as_const(m_p4SingleEdits)) e->clear();
        for (QLineEdit *e : std::as_const(m_p4Edits)) e->clear();
        m_p4Spin->setValue(1);
        break;
    }
    refreshTicketPrice();
}

void MainWindow::refreshTicketPrice()
{
    if (m_activePanel != 0 || !m_priceEdit) {
        if (m_activePanel != 1 && m_activePanel != 3 && m_activePanel != 4) {
            return;
        }
    }

    updateKuaile8PanelMode();
    const double price = currentStakeCount() * 2.0;
    m_priceEdit->setText(QString::number(price, 'f', 2));
}

void MainWindow::refreshTicketMetadata()
{
    refreshVerificationCode();
    if (m_autoTimeCheck && m_autoTimeCheck->isChecked()) {
        m_saleTimeEdit->setText(QDateTime::currentDateTime().toString("yyyy/MM/dd-HH:mm:ss"));
    }

    const QUrl url("https://www.cwl.gov.cn/cwl_admin/front/cwlkj/search/kjxx/findDrawNotice"
                   "?name=3d&issueCount=1&issueStart=&issueEnd=&dayStart=&dayEnd="
                   "&pageNo=1&pageSize=30&week=&systemType=PC");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36");

    QNetworkReply *reply = m_drawNetwork->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const QByteArray body = reply->readAll();
        const bool ok = reply->error() == QNetworkReply::NoError;
        const QString error = reply->errorString();
        reply->deleteLater();

        if (!ok) {
            setStatus("开奖号更新失败: " + error);
            return;
        }

        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);
        if (parseError.error != QJsonParseError::NoError) {
            setStatus("开奖号解析失败: " + parseError.errorString());
            return;
        }

        applyDrawNotice(document);
    });
}

void MainWindow::saveSettings()
{
    if (m_printerCombo) {
        m_settings.setValue("打印机名称", m_printerCombo->currentText().trimmed());
    }
    m_settings.setValue("打印宽度",   QString::number(m_widthSpin->value()));
    m_settings.setValue("打印右偏移", QString::number(m_rightOffsetSpin->value()));
    m_settings.setValue("打印顶偏移", QString::number(m_topOffsetSpin->value()));
    m_settings.setValue("活动",       m_activityEdit->text());
    m_settings.setValue("地址",       m_addressEdit ? m_addressEdit->text() : QString());

    m_apiClient.post("/baocundizhi.php", saveAddressFields());
    setStatus("配置已保存，地址同步中...");
}

void MainWindow::showPrintHistoryWindow()
{
    QDialog dialog(this);
    dialog.setWindowTitle("打印历史");
    dialog.resize(1100, 610);

    auto *root = new QVBoxLayout(&dialog);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);

    auto *historyBox = new QGroupBox("打印历史", &dialog);
    auto *historyLayout = new QVBoxLayout(historyBox);
    historyLayout->setContentsMargins(8, 6, 8, 8);

    auto *filterRow = new QHBoxLayout();
    auto *issueEdit = new QLineEdit(m_saleIssueEdit ? m_saleIssueEdit->text().trimmed() : QString(), historyBox);
    auto *saleTimeEdit = new QLineEdit(QDate::currentDate().addDays(-1).toString("yyyy-MM-dd"), historyBox);
    auto *currentSalesLabel = new QLabel("当前销量：0", historyBox);
    auto *ticketTypeCombo = new QComboBox(historyBox);
    ticketTypeCombo->addItems({"全部", "合买", "散票"});
    applyLegacyComboPopupStyle(ticketTypeCombo, 62);
    auto *scopeCombo = new QComboBox(historyBox);
    scopeCombo->addItems({"全部", "3D", "快乐8"});
    applyLegacyComboPopupStyle(scopeCombo, 90);
    auto *statsBtn = new QPushButton("统计", historyBox);
    auto *queryBtn = new QPushButton("查询", historyBox);
    queryBtn->setProperty("primary", true);

    filterRow->addWidget(new QLabel("销售期:", historyBox));
    filterRow->addWidget(issueEdit);
    filterRow->addSpacing(10);
    filterRow->addWidget(new QLabel("销售时间:", historyBox));
    filterRow->addWidget(saleTimeEdit);
    filterRow->addSpacing(10);
    filterRow->addWidget(currentSalesLabel);
    filterRow->addStretch();
    filterRow->addWidget(ticketTypeCombo);
    filterRow->addWidget(scopeCombo);
    filterRow->addWidget(statsBtn);
    filterRow->addWidget(queryBtn);

    auto *summaryBox = new QGroupBox("打印历史", historyBox);
    auto *summaryLayout = new QVBoxLayout(summaryBox);

    // 统计专用顶部行: 自定义开奖号 / 当前开奖号 / 中奖总赔付 / X返回
    // 仅在统计视图时可见, 打印历史视图时隐藏。
    auto *statsHeaderWidget = new QWidget(summaryBox);
    auto *statsHeaderRow = new QHBoxLayout(statsHeaderWidget);
    statsHeaderRow->setContentsMargins(0, 0, 0, 0);
    auto *customDrawBtn = new QPushButton("自定义开奖号码", statsHeaderWidget);
    customDrawBtn->setProperty("primary", true);
    auto *drawLabel = new QLabel("当前开奖号:" + (m_drawNumberEdit ? m_drawNumberEdit->text().trimmed() : QString()), statsHeaderWidget);
    auto *totalCompensationLabel = new QLabel("中奖总赔付:——元", statsHeaderWidget);
    auto *backToHistoryBtn = new QPushButton("✕", statsHeaderWidget);
    backToHistoryBtn->setFixedSize(26, 26);
    backToHistoryBtn->setToolTip("返回打印历史");
    statsHeaderRow->addWidget(customDrawBtn);
    statsHeaderRow->addStretch();
    statsHeaderRow->addWidget(drawLabel);
    statsHeaderRow->addSpacing(36);
    statsHeaderRow->addWidget(totalCompensationLabel);
    statsHeaderRow->addStretch();
    statsHeaderRow->addWidget(backToHistoryBtn);
    statsHeaderWidget->setVisible(false); // 默认隐藏, 进入统计模式后才显示

    auto *table = new QTableWidget(historyBox);
    table->setColumnCount(11);
    table->setHorizontalHeaderLabels(
        {"流水号", "时间", "金额", "玩法", "号码", "最高赔", "注数", "已卖", "状态", "所属IC", "名称"});
    table->horizontalHeader()->setStretchLastSection(true);
    table->horizontalHeader()->setStyleSheet("QHeaderView::section { color: #d9722e; }");
    table->verticalHeader()->setVisible(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);

    summaryLayout->addWidget(statsHeaderWidget);
    summaryLayout->addWidget(table, 1);

    historyLayout->addLayout(filterRow);
    historyLayout->addWidget(summaryBox, 1);
    root->addWidget(historyBox);

    auto *api = new ApiClient(&dialog);

    auto recordText = [](const QJsonObject &record, const QStringList &keys) {
        for (const QString &key : keys) {
            const QJsonValue value = record.value(key);
            if (value.isUndefined() || value.isNull()) {
                continue;
            }
            if (value.isArray()) {
                QStringList parts;
                const QJsonArray array = value.toArray();
                for (const QJsonValue &item : array) {
                    const QString text = item.toVariant().toString().trimmed();
                    if (!text.isEmpty()) {
                        parts.append(text);
                    }
                }
                if (!parts.isEmpty()) {
                    return parts.join(",");
                }
            } else {
                const QString text = value.toVariant().toString().trimmed();
                if (!text.isEmpty()) {
                    return text;
                }
            }
        }
        return QString();
    };

    // number_data 按注存放: 定数玩法(单选/直选/组选/2D/1D)为 [号码..., 注数] 等长分组;
    // 复式/胆拖等不定长玩法则前若干位为号码池、number11 位为注数。
    auto rawNumbers = [&recordText](const QJsonObject &record) {
        QStringList values;
        for (int i = 1; i <= 31; ++i) {
            values.append(recordText(record, {QString("number%1").arg(i)}));
        }
        return values;
    };

    auto digitsPerBet = [](const QString &play) -> int {
        if (play.contains("复式") || play.contains("胆拖")) return 0; // 不定长号码池
        if (play.contains("猜2D") || play.contains("2D")) return 2;
        if (play.contains("1D") || play.contains("一D")) return 1;
        if (play.contains("单选") || play.contains("直选")
            || play.contains("组三") || play.contains("组六") || play.contains("组选")) return 3;
        return 0;
    };

    // 按原版客户端样式把一条记录的号码渲染成【n,n,n×N注】并按注分组拼接。
    auto numberCellText = [&rawNumbers, &digitsPerBet](const QJsonObject &record, const QString &play) {
        const QStringList nums = rawNumbers(record);
        const int per = digitsPerBet(play);
        QStringList groups;
        if (per > 0) {
            for (int i = 0; i + per <= nums.size(); i += per + 1) {
                QStringList digits;
                for (int k = 0; k < per; ++k) {
                    const QString v = nums.at(i + k).trimmed();
                    if (!v.isEmpty()) {
                        digits.append(v);
                    }
                }
                if (digits.isEmpty()) {
                    break; // 后续均为空, 结束
                }
                QString qty = (i + per < nums.size()) ? nums.at(i + per).trimmed() : QString();
                if (qty.isEmpty()) {
                    qty = "1";
                }
                groups.append(QString("【%1×%2注】").arg(digits.join(","), qty));
            }
        } else {
            QStringList pool;
            const int poolSlots = play.startsWith(QStringLiteral("选")) ? 11 : 10;
            const int qtyIndex = poolSlots;
            for (int i = 0; i < poolSlots && i < nums.size(); ++i) {
                const QString v = nums.at(i).trimmed();
                if (!v.isEmpty()) {
                    pool.append(v);
                }
            }
            const QString qty = (nums.size() > qtyIndex && !nums.at(qtyIndex).trimmed().isEmpty())
                                    ? nums.at(qtyIndex).trimmed() : QString("1");
            if (!pool.isEmpty()) {
                groups.append(QString("【%1×%2注】").arg(pool.join(","), qty));
            }
        }
        if (groups.isEmpty()) {
            return QString();
        }
        return groups.join("");
    };

    // 金额按原版口径在客户端除以 100 以元展示(后端以分存储)。
    auto fenToYuan = [](int fen) -> QString {
        if (fen % 100 == 0) {
            return QString::number(fen / 100);
        }
        return QString::number(fen / 100.0, 'f', 2);
    };

    // 散票按玩法的单注最高赔(元), 与原版客户端历史列表「最高赔」列一致; 合买未加购前为 0。
    auto maxPrizeByPlay = [](const QString &play) -> int {
        if (play.contains("单选") || play.contains("直选")) return 1040;
        if (play.contains("组三") || play.contains("组选三")) return 364;
        if (play.contains("组六") || play.contains("组选")) return 173;
        return 0;
    };

    auto hemaiMaxPrizeYuan = [](int zuigaopeiFen, int share, int munStored) -> QString {
        if (zuigaopeiFen <= 0 || share <= 0 || munStored <= 0) {
            return QStringLiteral("0");
        }
        const double yuan = static_cast<double>(zuigaopeiFen) / share * (munStored / 100.0);
        const qint64 rounded = static_cast<qint64>(yuan * 100.0 + 0.5);
        if (rounded % 100 == 0) {
            return QString::number(rounded / 100);
        }
        return QString::number(rounded / 100.0, 'f', 2);
    };

    struct StatsCtx {
        int rDirect = 1040;
        int rGroup3 = 364;
        int rGroup6 = 173;
        bool kl8Pending = false;
        bool inStats3d = false;
        QString title = "3D统计";
    };
    auto ctx = std::make_shared<StatsCtx>();

    auto refreshTable = [this, table, summaryBox, statsHeaderWidget, currentSalesLabel, totalCompensationLabel, recordText, numberCellText, fenToYuan, maxPrizeByPlay, hemaiMaxPrizeYuan, ctx](const QJsonDocument &document) {
        ctx->inStats3d = false;
        const QList<QJsonObject> records = responseRecords(document);
        const QJsonObject root = document.object();
        QMap<QString, int> zuigaopeiByCid;
        const QJsonValue zuigaopeiVal = root.value(QStringLiteral("combination_zuigaopei"));
        if (zuigaopeiVal.isObject()) {
            const QJsonObject obj = zuigaopeiVal.toObject();
            for (auto it = obj.begin(); it != obj.end(); ++it) {
                zuigaopeiByCid.insert(it.key(), it.value().toString().toInt());
            }
        }

        int totalSales = 0;
        int totalCompensation = 0;

        summaryBox->setTitle("打印历史");
        statsHeaderWidget->setVisible(false);
        table->clear();
        table->setColumnCount(11);
        table->setHorizontalHeaderLabels(
            {"流水号", "时间", "金额", "玩法", "号码", "最高赔", "注数", "已卖", "状态", "所属IC", "名称"});
        table->setRowCount(records.size());
        for (int row = 0; row < records.size(); ++row) {
            const QJsonObject record = records.at(row);
            const QString combinationType = recordText(record, {"combination_type"});
            const bool isHemai = !combinationType.isEmpty() && combinationType != "0";

            const int price = recordText(record, {"price", "combination_price"}).toInt();
            const QString playing = recordText(record, {"playing", "playing_data"});
            const QString calculate = recordText(record, {"calculate"});
            const QString combinationMun = recordText(record, {"combination_mun"});
            const QString combinationPrice = recordText(record, {"combination_price"});

            const QString numberCell = numberCellText(record, playing);

            QString maxPrizeStr;
            if (isHemai) {
                const QString cid = recordText(record, {"combination_id"});
                const int share = recordText(record, {"combination_share"}).toInt();
                const int munStored = combinationMun.toInt();
                maxPrizeStr = hemaiMaxPrizeYuan(zuigaopeiByCid.value(cid), share, munStored);
            } else {
                maxPrizeStr = QString::number(maxPrizeByPlay(playing));
            }
            const QString zhushu = isHemai ? (combinationMun.isEmpty() ? "0" : combinationMun)
                                           : (calculate.isEmpty() ? "0" : calculate);
            const QString sold = isHemai
                                     ? (combinationPrice.isEmpty() ? QStringLiteral("0") : fenToYuan(combinationPrice.toInt()))
                                     : fenToYuan(price);

            totalSales += price;
            totalCompensation += maxPrizeStr.toDouble();

            const QStringList cells = {
                recordText(record, {"serial_number"}),            // 流水号
                recordText(record, {"Sale_time", "Create_time"}), // 时间
                fenToYuan(price),                                  // 金额(分->元)
                isHemai ? QStringLiteral("合买") : playing,         // 玩法
                numberCell,                                        // 号码
                maxPrizeStr,                                       // 最高赔
                zhushu,                                            // 注数
                sold,                                              // 已卖
                QStringLiteral("已上传"),                           // 状态
                recordText(record, {"zhanghao_id"}),               // 所属IC
                recordText(record, {"notes"})                      // 名称
            };

            for (int col = 0; col < cells.size(); ++col) {
                table->setItem(row, col, new QTableWidgetItem(cells.at(col)));
            }
        }

        table->resizeColumnsToContents();
        currentSalesLabel->setText(QString("当前销量：%1").arg(totalSales));
        totalCompensationLabel->setText(QString("中奖总赔付:%1元").arg(totalCompensation));
        setStatus(QString("打印历史已加载 %1 条").arg(records.size()));
    };

    // 与 AA.exe 一致: 全部=2, 合买=1, 散票=0。
    auto ticketTypeParam = [ticketTypeCombo]() -> QString {
        const QString t = ticketTypeCombo->currentText();
        if (t == QStringLiteral("合买")) {
            return QStringLiteral("1");
        }
        if (t == QStringLiteral("散票")) {
            return QStringLiteral("0");
        }
        return QStringLiteral("2");
    };

    auto queryHistory = [this, api, issueEdit, ticketTypeParam]() {
        QVariantMap fields = commonApiFields();
        fields.insert("page", "1");
        fields.insert("code", issueEdit->text().trimmed());
        fields.insert("zhanghao_id", m_userIdEdit ? m_userIdEdit->text().trimmed() : QString());
        fields.insert("combination_type", ticketTypeParam());
        api->post("/huoqulishiliebiao.php", fields);
        setStatus("正在查询打印历史...");
    };

    // 统计视图: 把同一张表切换成 号码|流水号|赔付金额|玩法/注数 四列。
    // 赔付一律在客户端按"赔率 × 注数"本地计算(后端只回 playing_data 注数, 与原版一致):
    // 默认/下限赔率(元) = 单选 1040 / 组三 364 / 组六 173, 自定义3D统计可上调。
    auto switchToStatsColumns = [table, summaryBox, statsHeaderWidget, totalCompensationLabel, ctx]() {
        summaryBox->setTitle(ctx->title);
        statsHeaderWidget->setVisible(true);
        totalCompensationLabel->setText("中奖总赔付:——元");
        table->clear();
        table->setColumnCount(4);
        table->setHorizontalHeaderLabels({"号码", "流水号", "赔付金额", "玩法/注数"});
    };

    // 解析 playing_data: "[单选/29][组六复式/1]" -> [(单选,29),(组六复式,1)]
    auto parsePlays = [](const QString &pd) {
        QList<QPair<QString, int>> out;
        QRegularExpression re("\\[([^/\\]]+)/(\\d+)\\]");
        auto it = re.globalMatch(pd);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            out.append({m.captured(1), m.captured(2).toInt()});
        }
        return out;
    };

    // 3D 赔率分类: 名称含"单选"按单选; 含"组三"按组三; 含"组六/组选"按组六。
    auto rate3dFor = [ctx](const QString &play) -> int {
        if (play.contains("单选")) return ctx->rDirect;
        if (play.contains("组三")) return ctx->rGroup3;
        if (play.contains("组六") || play.contains("组选")) return ctx->rGroup6;
        return ctx->rDirect;
    };

    auto showStats3d = [this, table, currentSalesLabel, totalCompensationLabel, recordText, fenToYuan, parsePlays, switchToStatsColumns, ctx](const QJsonDocument &document) {
        ctx->inStats3d = true;
        const QList<QJsonObject> records = responseRecords(document);
        switchToStatsColumns();
        table->setRowCount(records.size());
        for (int row = 0; row < records.size(); ++row) {
            const QJsonObject record = records.at(row);
            const QString playingData = recordText(record, {"playing_data"});
            const int payoutFen = recordText(record, {"compensation_price"}).toInt();
            const QString payout = fenToYuan(payoutFen);
            const QStringList cells = {
                recordText(record, {"number"}),
                recordText(record, {"serial_number", "number_id"}),
                payout,
                playingData
            };
            for (int col = 0; col < cells.size(); ++col) {
                table->setItem(row, col, new QTableWidgetItem(cells.at(col)));
            }
        }
        table->resizeColumnsToContents();
        currentSalesLabel->setText(QString("统计行数：%1").arg(records.size()));
        totalCompensationLabel->setText(QString("中奖总赔付:——元"));
        setStatus(QString("%1已加载 %2 条").arg(ctx->title).arg(records.size()));
    };

    // 快乐8 单注最高奖金(元), 取自原版客户端内嵌赔付表(按选号玩法估算)。
    auto kl8PrizeYuan = [](const QString &play) -> int {
        if (play.contains("选一")) return 5;
        if (play.contains("选二")) return 19;
        if (play.contains("选三")) return 53;
        if (play.contains("选四")) return 93;
        if (play.contains("选五")) return 1000;
        return 0;
    };

    auto showStatsKl8 = [this, table, currentSalesLabel, totalCompensationLabel, recordText, kl8PrizeYuan, switchToStatsColumns, ctx](const QJsonDocument &document) {
        const QList<QJsonObject> records = responseRecords(document);
        switchToStatsColumns();

        struct Agg { QStringList serials; QMap<QString, int> plays; int payout = 0; };
        QList<QString> order;
        QMap<QString, Agg> groups;
        for (const QJsonObject &record : records) {
            QStringList nums;
            for (int i = 1; i <= 20; ++i) {
                const QString v = recordText(record, {QString("number%1").arg(i)});
                if (!v.isEmpty()) nums.append(v);
            }
            const QString number = nums.join(",");
            if (number.isEmpty()) continue;
            const QString play = recordText(record, {"playing"});
            const int zhu = qMax(1, recordText(record, {"calculate"}).toInt());
            if (!groups.contains(number)) {
                groups.insert(number, Agg{});
                order.append(number);
            }
            Agg &g = groups[number];
            g.serials.append(recordText(record, {"serial_number"}));
            g.plays[play] += zhu;
            g.payout += zhu * kl8PrizeYuan(play);
        }

        table->setRowCount(order.size());
        int total = 0;
        for (int row = 0; row < order.size(); ++row) {
            const Agg &g = groups[order.at(row)];
            total += g.payout;
            QString playingData;
            for (auto it = g.plays.constBegin(); it != g.plays.constEnd(); ++it) {
                playingData += QString("[%1/%2]").arg(it.key()).arg(it.value());
            }
            const QStringList cells = {order.at(row), g.serials.join(","),
                                       QString::number(g.payout), playingData};
            for (int col = 0; col < cells.size(); ++col) {
                table->setItem(row, col, new QTableWidgetItem(cells.at(col)));
            }
        }
        table->resizeColumnsToContents();
        currentSalesLabel->setText(QString("统计行数：%1").arg(order.size()));
        totalCompensationLabel->setText(QString("中奖总赔付:%1元").arg(total));
        setStatus(QString("%1已加载 %2 条").arg(ctx->title).arg(order.size()));
    };

    connect(api, &ApiClient::responseReady, &dialog, [this, refreshTable, showStats3d, showStatsKl8, ctx](const QString &endpoint, const ApiResponse &response) {
        if (!response.networkOk) {
            QMessageBox::warning(this, "查询失败", response.error);
            return;
        }
        if (endpoint == "/huoqulishiliebiao.php") {
            if (ctx->kl8Pending) {
                ctx->kl8Pending = false;
                showStatsKl8(response.json);
            } else {
                refreshTable(response.json);
            }
        } else if (endpoint == "/tongji.php") {
            showStats3d(response.json);
        }
    });

    connect(queryBtn, &QPushButton::clicked, &dialog, queryHistory);

    // 统计面板右上角 X: 返回打印历史视图
    connect(backToHistoryBtn, &QPushButton::clicked, &dialog, queryHistory);

    // 统计3D / 自定义3D统计: 走 /tongji.php; 顶部「全部/合买/散票」切换时带 combination_type 重请求。
    auto runStats3d = [this, api, issueEdit, ctx, ticketTypeParam](const QString &title) {
        ctx->title = title;
        ctx->kl8Pending = false;
        ctx->inStats3d = true;
        QVariantMap fields = commonApiFields();
        fields.insert("code", issueEdit->text().trimmed());
        fields.insert("zhanghao_id", m_userIdEdit ? m_userIdEdit->text().trimmed() : QString());
        fields.insert("combination_type", ticketTypeParam());
        fields.insert("danxuan", QString::number(ctx->rDirect));
        fields.insert("zu3", QString::number(ctx->rGroup3));
        fields.insert("zu6", QString::number(ctx->rGroup6));
        fields.insert("danpiaoman", "0");
        api->post("/tongji.php", fields);
        setStatus(QString("正在%1...").arg(title));
    };

    connect(ticketTypeCombo, &QComboBox::currentTextChanged, &dialog,
            [ctx, runStats3d, queryHistory](const QString &) {
                if (ctx->inStats3d) {
                    runStats3d(ctx->title);
                } else {
                    queryHistory();
                }
            });

    auto *statsMenu = new QMenu(statsBtn);
    QAction *stat3d = statsMenu->addAction("统计3D");
    QAction *statCustom = statsMenu->addAction("自定义3D统计");
    QAction *statKl8 = statsMenu->addAction("统计快乐8");
    statsBtn->setMenu(statsMenu);

    connect(stat3d, &QAction::triggered, &dialog, [ctx, runStats3d]() {
        ctx->rDirect = 1040;
        ctx->rGroup3 = 364;
        ctx->rGroup6 = 173;
        runStats3d("3D统计");
    });
    connect(statCustom, &QAction::triggered, &dialog, [this, ctx, runStats3d]() {
        // 自定义赔率(元): 逆向自原版校验 —— 不能低于默认值(单选1040/组三364/组六173), 不能为负数。
        bool ok = false;
        const int d = QInputDialog::getInt(this, "自定义3D统计", "单选赔率(元, 不能低于1040)",
                                            ctx->rDirect, 1040, 100000000, 1, &ok);
        if (!ok) return;
        const int z3 = QInputDialog::getInt(this, "自定义3D统计", "组三赔率(元, 不能低于364)",
                                             ctx->rGroup3, 364, 100000000, 1, &ok);
        if (!ok) return;
        const int z6 = QInputDialog::getInt(this, "自定义3D统计", "组六赔率(元, 不能低于173)",
                                             ctx->rGroup6, 173, 100000000, 1, &ok);
        if (!ok) return;
        ctx->rDirect = d;
        ctx->rGroup3 = z3;
        ctx->rGroup6 = z6;
        runStats3d("自定义3D统计");
    });
    connect(statKl8, &QAction::triggered, &dialog, [this, api, ctx]() {
        ctx->title = "快乐8统计";
        ctx->kl8Pending = true;
        QVariantMap fields = commonApiFields();
        fields.insert("page", "1");
        fields.insert("zhanghao_id", m_userIdEdit ? m_userIdEdit->text().trimmed() : QString());
        // 快乐8 玩法清单(逆向自原版), 后端按 playing_list 精确过滤。
        const QStringList kl8Plays = {"选二复式", "选三复式", "选四复式", "选五复式", "选五胆拖",
                                      "选一单式", "选二单式", "选三单式", "选四单式"};
        fields.insert("playing_list",
                      QString::fromUtf8(QJsonDocument(QJsonArray::fromStringList(kl8Plays))
                                            .toJson(QJsonDocument::Compact)));
        api->post("/huoqulishiliebiao.php", fields);
        setStatus("正在统计快乐8...");
    });
    connect(customDrawBtn, &QPushButton::clicked, &dialog, [this, drawLabel, table, totalCompensationLabel]() {
        bool ok = false;
        const QString value = QInputDialog::getText(this, "自定义开奖号", "请输入中奖号码", QLineEdit::Normal, drawLabel->text().section(':', 1), &ok);
        if (!ok || value.trimmed().isEmpty()) {
            return;
        }
        const QString draw = value.trimmed().remove(' ').remove(QChar(0xFF0C)); // 去空格/全角逗号
        drawLabel->setText("当前开奖号:" + value.trimmed());

        QString payoutText = "——";
        for (int row = 0; row < table->rowCount(); ++row) {
            const QTableWidgetItem *numItem = table->item(row, 0);
            const QTableWidgetItem *payItem = table->item(row, 2);
            if (!numItem || !payItem) {
                continue;
            }
            const QString num = numItem->text().trimmed().remove(' ').remove(QChar(0xFF0C));
            if (num == draw) {
                payoutText = payItem->text().trimmed();
                break;
            }
        }
        totalCompensationLabel->setText(QString("中奖总赔付:%1元").arg(payoutText));
    });

    queryHistory();
    dialog.exec();
}

void MainWindow::loginAccount()
{
    QVariantMap fields = commonApiFields();
    m_apiClient.post("/zhanghao_denglu.php", fields);
    setStatus("正在登录...");
}

void MainWindow::queryUser()
{
    QVariantMap fields = commonApiFields();
    fields.insert("zhanghao_id", m_userIdEdit->text().trimmed());
    m_apiClient.post("/chaxunyonghu.php", fields);
    setStatus("正在查询用户...");
}

void MainWindow::joinGroupPurchase()
{
    if (m_activePanel == 0) {
        const QString error = panel0ValidationError();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "号码出错", error);
            return;
        }
        refreshTicketPrice();
    }
    if (m_activePanel == 1) {
        const QString error = panel1ValidationError();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "号码出错", error);
            return;
        }
        refreshTicketPrice();
    }
    if (m_activePanel == 3) {
        const QString error = panel3ValidationError();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "号码出错", error);
            return;
        }
        refreshTicketPrice();
    }
    if (m_activePanel == 4) {
        const QString error = panel4ValidationError();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "号码出错", error);
            return;
        }
        refreshTicketPrice();
    }

    if (m_saleIssueEdit->text().trimmed().isEmpty()) {
        QMessageBox::warning(this, "销售期填写不正确", "请先更新或填写销售期。");
        return;
    }

    if (m_autoTimeCheck && m_autoTimeCheck->isChecked()) {
        m_saleTimeEdit->setText(QDateTime::currentDateTime().toString("yyyy/MM/dd-HH:mm:ss"));
    }

    QDialog dialog(this);
    dialog.setWindowTitle("合买选号");
    dialog.resize(760, 360);

    auto *root = new QVBoxLayout(&dialog);
    auto *topRow = new QHBoxLayout();
    auto *title = new QLabel("合买详情", &dialog);
    title->setStyleSheet("font-weight: bold;");
    auto *issueLabel = new QLabel("销售期　" + m_saleIssueEdit->text().trimmed(), &dialog);
    auto *amountLabel = new QLabel("总金额　" + m_priceEdit->text().trimmed(), &dialog);
    auto *printBtn = new QPushButton("打印", &dialog);
    auto *statsBtn = new QPushButton("统计", &dialog);
    auto *clearBtn = new QPushButton("清空", &dialog);
    printBtn->setProperty("primary", true);
    statsBtn->setProperty("primary", true);

    topRow->addWidget(title);
    topRow->addSpacing(24);
    topRow->addWidget(issueLabel);
    topRow->addSpacing(24);
    topRow->addWidget(amountLabel);
    topRow->addStretch();
    topRow->addWidget(printBtn);
    topRow->addWidget(statsBtn);
    topRow->addWidget(clearBtn);

    auto *table = new QTableWidget(&dialog);
    table->setColumnCount(5);
    table->setHorizontalHeaderLabels({"金额", "玩法", "号码", "赔偿额", "注数"});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->setVisible(false);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);

    const QStringList numbers = currentGroupPurchaseNumbers();
    table->setRowCount(numbers.isEmpty() ? 0 : 1);
    if (!numbers.isEmpty()) {
        table->setItem(0, 0, new QTableWidgetItem(m_priceEdit->text().trimmed()));
        table->setItem(0, 1, new QTableWidgetItem(m_playCombo->currentText()));
        table->setItem(0, 2, new QTableWidgetItem(numbers.join("   ")));
        table->setItem(0, 3, new QTableWidgetItem(QString::number(currentCompensationAmount())));
        table->setItem(0, 4, new QTableWidgetItem(QString::number(currentStakeCount())));
    }
    table->resizeColumnsToContents();

    root->addLayout(topRow);
    root->addWidget(table);

    connect(printBtn, &QPushButton::clicked, this, [this, &dialog]() {
        bool ok = false;
        const int shareCount = QInputDialog::getInt(
            &dialog,
            "分股数",
            "请分股数量,默认为10",
            10,
            1,
            100000,
            1,
            &ok);
        if (!ok) {
            return;
        }
        m_apiClient.post("/dayinhemai.php", groupPurchaseFields(shareCount));
        setStatus("正在提交合买...");
        dialog.accept();
    });
    connect(statsBtn, &QPushButton::clicked, this, [this]() {
        QVariantMap fields = commonApiFields();
        fields.insert("danxuan", m_playCombo->currentText() == "3D单选" ? QString::number(currentStakeCount()) : "0");
        fields.insert("zu3", m_playCombo->currentText() == "3D组选" ? QString::number(currentStakeCount()) : "0");
        fields.insert("zu6", "0");
        fields.insert("danpiaoman", m_priceEdit->text().trimmed());
        m_apiClient.post("/tongji.php", fields);
        setStatus("正在统计合买选号...");
    });
    connect(clearBtn, &QPushButton::clicked, this, [this, table]() {
        clearCurrentPanel();
        table->setRowCount(0);
    });

    dialog.exec();
}

void MainWindow::previewTicket()
{
    if (m_autoTimeCheck && m_autoTimeCheck->isChecked())
        m_saleTimeEdit->setText(QDateTime::currentDateTime().toString("yyyy/MM/dd-HH:mm:ss"));

    PrintService svc;
    svc.printPreview(collectTicketData(), this);
}

void MainWindow::printTicket()
{
    if (m_activePanel == 0) {
        const QString error = panel0ValidationError();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "号码出错", error);
            return;
        }
        refreshTicketPrice();
    }
    if (m_activePanel == 1) {
        const QString error = panel1ValidationError();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "号码出错", error);
            return;
        }
        refreshTicketPrice();
    }
    if (m_activePanel == 3) {
        const QString error = panel3ValidationError();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "号码出错", error);
            return;
        }
        refreshTicketPrice();
    }
    if (m_activePanel == 4) {
        const QString error = panel4ValidationError();
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "号码出错", error);
            return;
        }
        refreshTicketPrice();
    }

    if (m_autoTimeCheck && m_autoTimeCheck->isChecked())
        m_saleTimeEdit->setText(QDateTime::currentDateTime().toString("yyyy/MM/dd-HH:mm:ss"));

    refreshVerificationCode();

    m_apiClient.post("/zuixin_dayin.php", printUploadFields());
    setStatus("打印记录上传中...");

    PrintService svc;
    if (!svc.print(collectTicketData(), this)) {
        const QString err = svc.lastError().isEmpty() ? "打印失败（未知原因）" : svc.lastError();
        QMessageBox::warning(this, "打印失败", err);
    }
}

void MainWindow::handleApiResponse(const QString &endpoint, const ApiResponse &response)
{
    if (response.networkOk && response.json.isObject()) {
        const QJsonObject root = response.json.object();
        const QJsonValue dataValue = root.value("data");
        if (endpoint == "/zhanghao_denglu.php") {
            if (dataValue.isObject()) {
                applyUserData(dataValue.toObject());
                queryUser();
            }
        } else if (endpoint == "/chaxunyonghu.php") {
            if (dataValue.isObject()) {
                applyUserData(dataValue.toObject());
            } else if (dataValue.isArray() && !dataValue.toArray().isEmpty()) {
                applyUserData(dataValue.toArray().first().toObject());
            }
        } else if (endpoint == "/zuixin_dayin.php" || endpoint == "/dayinhemai.php") {
            if (response.status == "1") {
                advanceFlowSerialAfterPrint();
                setStatus(endpoint == "/dayinhemai.php" ? "合买记录已上传" : "打印记录已上传");
            } else {
                const QString label = endpoint == "/dayinhemai.php" ? "合买记录" : "打印记录";
                setStatus(label + "上传失败: " + response.message);
                QMessageBox::warning(this, "上传失败",
                    label + "未能保存到服务器:\n" + response.message);
            }
        } else if (endpoint == "/baocundizhi.php") {
            if (response.status == "1") {
                setStatus("配置已保存，地址已同步到服务器");
            } else {
                setStatus("配置已保存，地址同步失败: " + response.message);
            }
        } else if (response.networkOk) {
            setStatus("接口请求完成");
        }
    } else if (!response.networkOk && endpoint == "/zuixin_dayin.php") {
        setStatus("打印记录上传失败: 网络错误");
        QMessageBox::warning(this, "上传失败", "打印记录未能保存到服务器:\n" + response.error);
    } else if (!response.networkOk && endpoint == "/baocundizhi.php") {
        setStatus("配置已保存，地址同步失败: " + response.error);
    } else if (!response.networkOk) {
        setStatus("接口请求失败: " + response.error);
    }
}

QVariantMap MainWindow::commonApiFields() const
{
    QVariantMap fields;
    fields.insert("timestamp", QString::number(QDateTime::currentSecsSinceEpoch()));
    fields.insert("banben", QString::fromLatin1(kLegacyVersion));
    fields.insert("Machine_code", QString::fromLatin1(kLicensedMachineCode));
    fields.insert("global_type", QStringLiteral("PC_version"));
    return fields;
}

QVariantMap MainWindow::saveAddressFields() const
{
    QVariantMap fields = commonApiFields();
    fields.insert("address", m_addressEdit ? m_addressEdit->text().trimmed() : QString());
    fields.insert("zhanghao_id", m_userIdEdit ? m_userIdEdit->text().trimmed() : QString());
    return fields;
}

QVariantMap MainWindow::printUploadFields() const
{
    QVariantMap fields = commonApiFields();
    fields.insert("cash_price", m_priceEdit->text().trimmed());
    fields.insert("Winning_numbers", m_drawNumberEdit->text().trimmed());
    fields.insert("calculate", QString::number(currentStakeCount()));
    fields.insert("activity", m_activityEdit->text().trimmed());
    fields.insert("Ticket_code", m_verificationCodeEdit->text().trimmed());
    fields.insert("String_code", m_serialEdit->text().trimmed());
    fields.insert("Sale_time", m_saleTimeEdit->text().trimmed());
    fields.insert("number_data", QString::fromUtf8(QJsonDocument::fromVariant(flatNumberData()).toJson(QJsonDocument::Compact)));
    fields.insert("serial_number", currentFlowSerial());
    fields.insert("code", m_saleIssueEdit->text().trimmed());
    fields.insert("price", m_priceEdit->text().trimmed());
    fields.insert("playing", m_playCombo->currentText());
    fields.insert("global_type", m_activePanel == 4 ? "快乐8" : "3D");
    fields.insert("zhanghao_id", m_userIdEdit ? m_userIdEdit->text().trimmed() : QString());
    return fields;
}

QVariantMap MainWindow::groupPurchaseFields(int shareCount) const
{
    QJsonObject data;
    data.insert("code", m_saleIssueEdit->text().trimmed());
    data.insert("activity", m_activityEdit->text().trimmed());
    data.insert("Sale_time", m_saleTimeEdit->text().trimmed());
    data.insert("String_code", m_serialEdit->text().trimmed());
    data.insert("Ticket_code", m_verificationCodeEdit->text().trimmed());
    data.insert("serial_number", currentFlowSerial());
    data.insert("number_data", QJsonArray::fromStringList(flatNumberData()));
    data.insert("playing", m_playCombo->currentText());
    data.insert("price", m_priceEdit->text().trimmed());
    data.insert("Winning_numbers", m_drawNumberEdit->text().trimmed());
    data.insert("calculate", QString::number(currentStakeCount()));
    data.insert("global_type", m_activePanel == 4 ? "快乐8" : "3D");
    data.insert("zhanghao_id", m_userIdEdit->text().trimmed());
    data.insert("notes", m_userNoteEdit->text().trimmed());

    QVariantMap fields = commonApiFields();
    fields.insert("combination_share", QString::number(shareCount));
    fields.insert("data", QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
    return fields;
}

QStringList MainWindow::flatNumberData() const
{
    QStringList values;
    values.reserve(31);

    switch (m_activePanel) {
    case 0:
        for (QLineEdit *edit : m_p0Edits) {
            values.append(edit->text().trimmed());
        }
        break;
    case 1:
        for (QLineEdit *edit : m_p1Edits) {
            values.append(edit->text().trimmed());
        }
        break;
    case 2:
        for (QLineEdit *edit : m_p2Edits) {
            values.append(edit->text().trimmed());
        }
        break;
    case 3:
        for (QLineEdit *edit : m_p3DanEdits) {
            values.append(edit->text().trimmed());
        }
        for (QLineEdit *edit : m_p3TuoEdits) {
            values.append(edit->text().trimmed());
        }
        values.append(m_p3Spin ? QString::number(m_p3Spin->value()) : QStringLiteral("1"));
        break;
    case 4:
        if (isKuaile8SinglePlay()) {
            for (QLineEdit *edit : m_p4SingleEdits) {
                values.append(edit->text().trimmed());
            }
        } else {
            for (QLineEdit *edit : m_p4Edits) {
                values.append(edit->text().trimmed());
            }
            values.append(m_p4Spin ? QString::number(m_p4Spin->value()) : QStringLiteral("1"));
        }
        break;
    }

    while (values.size() < 31) {
        values.append(QString());
    }
    return values.mid(0, 31);
}

QStringList MainWindow::currentGroupPurchaseNumbers() const
{
    QStringList rows;

    switch (m_activePanel) {
    case 0:
        for (int row = 0; row < 5; ++row) {
            QStringList parts;
            for (int col = 0; col < 3; ++col) {
                const QString value = m_p0Edits.at(row * 3 + col)->text().trimmed();
                if (!value.isEmpty()) {
                    parts.append(value);
                }
            }
            if (!parts.isEmpty()) {
                rows.append(QString("[%1×%2注]")
                    .arg(parts.join(','))
                    .arg(m_p0Spins.at(row)->value()));
            }
        }
        break;
    case 1: {
        QStringList selected;
        for (QLineEdit *edit : m_p1Edits) {
            const QString value = edit->text().trimmed();
            if (!value.isEmpty()) {
                selected.append(value);
            }
        }
        if (!selected.isEmpty()) {
            rows.append(QString("[%1×%2注]").arg(selected.join(','), QString::number(m_p1Spin->value())));
        }
        break;
    }
    case 2:
        rows.append(QString("[%1×%2注]").arg(flatNumberData().join(','), QString::number(m_p2Spin->value())));
        break;
    case 3: {
        QStringList dan;
        QStringList tuo;
        for (QLineEdit *edit : m_p3DanEdits) {
            if (!edit->text().trimmed().isEmpty()) {
                dan.append(edit->text().trimmed());
            }
        }
        for (QLineEdit *edit : m_p3TuoEdits) {
            if (!edit->text().trimmed().isEmpty()) {
                tuo.append(edit->text().trimmed());
            }
        }
        if (!dan.isEmpty() || !tuo.isEmpty()) {
            rows.append(QString("[胆:%1 拖:%2×%3注]").arg(dan.join(','), tuo.join(','), QString::number(m_p3Spin->value())));
        }
        break;
    }
    case 4: {
        QStringList nums;
        const QList<QLineEdit *> edits = isKuaile8SinglePlay() ? m_p4SingleEdits : m_p4Edits;
        for (QLineEdit *edit : edits) {
            const QString value = edit->text().trimmed();
            if (!value.isEmpty()) {
                nums.append(value);
            }
        }
        if (!nums.isEmpty()) {
            rows.append(QString("[%1×%2注]").arg(nums.join(','), QString::number(currentStakeCount())));
        }
        break;
    }
    }

    return rows;
}

int MainWindow::currentCompensationAmount() const
{
    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    if (play == "选三单式") {
        return 52;
    }
    if (play == "选二单式") {
        return 19;
    }
    if (play == "选一单式") {
        return 5;
    }
    if (play == "选四单式") {
        return 93;
    }
    if (play.contains("组三")) {
        return m_settings.intValue("自定义组三", 364);
    }
    if (play.contains("组六") || play == "3D组选") {
        return m_settings.intValue("自定义组六", 173);
    }
    return m_settings.intValue("自定义单选", 1040);
}

QList<QJsonObject> MainWindow::responseRecords(const QJsonDocument &document) const
{
    const QJsonObject root = document.object();
    QList<QJsonArray> candidates;

    const QJsonValue data = root.value("data");
    if (data.isArray()) {
        candidates.append(data.toArray());
    } else if (data.isObject()) {
        const QJsonObject dataObject = data.toObject();
        for (const QString &key : QStringList{"data", "list", "rows", "result"}) {
            if (dataObject.value(key).isArray()) {
                candidates.append(dataObject.value(key).toArray());
            }
        }
    }

    if (root.value("result").isArray()) {
        candidates.append(root.value("result").toArray());
    }
    if (root.value("list").isArray()) {
        candidates.append(root.value("list").toArray());
    }

    for (const QJsonArray &array : std::as_const(candidates)) {
        QList<QJsonObject> records;
        for (const QJsonValue &value : array) {
            if (value.isObject()) {
                records.append(value.toObject());
            }
        }
        if (!records.isEmpty()) {
            return records;
        }
    }

    return {};
}

int MainWindow::panel0StakeCount() const
{
    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    int requiredCount = 3;
    if (play == "1D") {
        requiredCount = 1;
    } else if (play == "2D") {
        requiredCount = 2;
    }

    int stakeCount = 0;
    for (int row = 0; row < 5; ++row) {
        int filledCount = 0;
        for (int col = 0; col < 3; ++col) {
            if (!m_p0Edits.at(row * 3 + col)->text().trimmed().isEmpty()) {
                ++filledCount;
            }
        }

        if (filledCount == requiredCount) {
            stakeCount += m_p0Spins.at(row)->value();
        }
    }
    return stakeCount;
}

int MainWindow::currentStakeCount() const
{
    if (m_activePanel == 0) {
        return panel0StakeCount();
    }

    if (m_activePanel == 1) {
        return panel1StakeCount();
    }

    if (m_activePanel == 3) {
        return panel3StakeCount();
    }

    if (m_activePanel == 4) {
        if (isKuaile8SinglePlay()) {
            int filledCount = 0;
            for (int i = 0; i < kuaile8SingleRequiredCount() && i < m_p4SingleEdits.size(); ++i) {
                if (!m_p4SingleEdits.at(i)->text().trimmed().isEmpty()) {
                    ++filledCount;
                }
            }
            return filledCount == kuaile8SingleRequiredCount() ? m_p4Spin->value() : 0;
        }

        const int requiredCount = kuaile8FushiRequiredCount();
        int filledCount = 0;
        for (QLineEdit *edit : m_p4Edits) {
            if (!edit->text().trimmed().isEmpty()) {
                ++filledCount;
            }
        }
        const int combinations = requiredCount > 0
            ? combinationCount(filledCount, requiredCount)
            : (filledCount > 0 ? 1 : 0);
        return combinations * m_p4Spin->value();
    }

    return 0;
}

int MainWindow::panel1StakeCount() const
{
    int filledCount = 0;
    for (QLineEdit *edit : m_p1Edits) {
        if (!edit->text().trimmed().isEmpty()) {
            ++filledCount;
        }
    }

    int count = 0;
    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    if (play == "3D组三复式" || play == "单选双复式") {
        if (filledCount >= 2) {
            count = filledCount * (filledCount - 1);
        }
    } else if (play == "3D组六复式" || play == "单选单复式") {
        if (filledCount >= 3) {
            count = filledCount * (filledCount - 1) * (filledCount - 2) / 6;
        }
    }

    return count * (m_p1Spin ? m_p1Spin->value() : 1);
}

QString MainWindow::panel1ValidationError() const
{
    int filledCount = 0;
    for (QLineEdit *edit : m_p1Edits) {
        if (!edit->text().trimmed().isEmpty()) {
            ++filledCount;
        }
    }

    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    const int minimumCount = (play == "3D组六复式" || play == "单选单复式") ? 3 : 2;
    if (filledCount > 0 && filledCount < minimumCount) {
        return QString("%1 至少需要填写 %2 个号码。").arg(play).arg(minimumCount);
    }
    if (filledCount >= minimumCount && m_p1Spin->value() <= 0) {
        return QString("%1 数量不能为 0。").arg(play);
    }
    return QString();
}

int MainWindow::panel3StakeCount() const
{
    QSet<QString> dan;
    QSet<QString> tuo;
    for (QLineEdit *edit : m_p3DanEdits) {
        const QString value = edit->text().trimmed();
        if (!value.isEmpty()) {
            dan.insert(value);
        }
    }
    for (QLineEdit *edit : m_p3TuoEdits) {
        const QString value = edit->text().trimmed();
        if (!value.isEmpty()) {
            tuo.insert(value);
        }
    }

    const QStringList pool = sortedUniquePool(dan, tuo);
    if (pool.size() < 3 && dan.isEmpty()) {
        return 0;
    }

    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    int count = 0;

    if (play == QStringLiteral("单选全胆拖")) {
        for (const QString &a : pool) {
            for (const QString &b : pool) {
                for (const QString &c : pool) {
                    if (danSubsetOfCombo(dan, a, b, c)) {
                        ++count;
                    }
                }
            }
        }
    } else if (play == QStringLiteral("组选全胆拖")) {
        QSet<QString> seen;
        for (int i = 0; i < pool.size(); ++i) {
            for (int j = i; j < pool.size(); ++j) {
                for (int k = j; k < pool.size(); ++k) {
                    if (!danSubsetOfCombo(dan, pool.at(i), pool.at(j), pool.at(k))) {
                        continue;
                    }
                    insertDistinctPerms(seen, pool.at(i), pool.at(j), pool.at(k));
                }
            }
        }
        count = seen.size();
    } else if (play == QStringLiteral("组三胆拖") || play == QStringLiteral("组三单选胆拖")) {
        QSet<QString> seen;
        for (const QString &a : pool) {
            for (const QString &b : pool) {
                if (a == b || !danSubsetOfCombo(dan, a, a, b)) {
                    continue;
                }
                insertDistinctPerms(seen, a, a, b);
            }
        }
        count = seen.size();
    } else if (play == QStringLiteral("组六胆拖") || play == QStringLiteral("组六单选胆拖")) {
        QSet<QString> seen;
        const int n = pool.size();
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) {
                for (int k = j + 1; k < n; ++k) {
                    if (!danSubsetOfCombo(dan, pool.at(i), pool.at(j), pool.at(k))) {
                        continue;
                    }
                    insertDistinctPerms(seen, pool.at(i), pool.at(j), pool.at(k));
                }
            }
        }
        count = seen.size();
    }

    return count * (m_p3Spin ? m_p3Spin->value() : 1);
}

QString MainWindow::panel3ValidationError() const
{
    bool hasInput = false;
    for (QLineEdit *edit : m_p3DanEdits) {
        if (!edit->text().trimmed().isEmpty()) {
            hasInput = true;
            break;
        }
    }
    if (!hasInput) {
        for (QLineEdit *edit : m_p3TuoEdits) {
            if (!edit->text().trimmed().isEmpty()) {
                hasInput = true;
                break;
            }
        }
    }
    if (!hasInput) {
        return QString();
    }

    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    if (panel3StakeCount() <= 0) {
        return QString("%1 号码不足，无法组成有效注数。").arg(play);
    }
    if (m_p3Spin->value() <= 0) {
        return QString("%1 数量不能为 0。").arg(play);
    }
    return QString();
}

bool MainWindow::isKuaile8SinglePlay() const
{
    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    return m_activePanel == 4 && play.endsWith("单式");
}

int MainWindow::kuaile8SingleRequiredCount() const
{
    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    if (play == "选一单式") return 1;
    if (play == "选二单式") return 2;
    if (play == "选三单式") return 3;
    if (play == "选四单式") return 4;
    return 0;
}

int MainWindow::kuaile8FushiRequiredCount() const
{
    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    if (play == "选二复式") return 2;
    if (play == "选三复式") return 3;
    if (play == "选四复式") return 4;
    if (play == "选五复式") return 5;
    return 0;
}

QString MainWindow::panel4ValidationError() const
{
    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    if (isKuaile8SinglePlay()) {
        const int requiredCount = kuaile8SingleRequiredCount();
        int filledCount = 0;
        for (int i = 0; i < requiredCount && i < m_p4SingleEdits.size(); ++i) {
            if (!m_p4SingleEdits.at(i)->text().trimmed().isEmpty()) {
                ++filledCount;
            }
        }
        if (filledCount > 0 && filledCount < requiredCount) {
            return QString("%1 需要填写 %2 个号码。").arg(play).arg(requiredCount);
        }
        return QString();
    }

    const int requiredCount = kuaile8FushiRequiredCount();
    if (requiredCount <= 0) {
        return QString();
    }

    int filledCount = 0;
    for (QLineEdit *edit : m_p4Edits) {
        if (!edit->text().trimmed().isEmpty()) {
            ++filledCount;
        }
    }
    if (filledCount > 0 && filledCount < requiredCount) {
        return QString("%1 至少需要填写 %2 个号码。").arg(play).arg(requiredCount);
    }
    return QString();
}

void MainWindow::updateKuaile8PanelMode()
{
    if (!m_p4SingleWidget || !m_p4GridWidget) {
        return;
    }

    const bool single = isKuaile8SinglePlay();
    const int requiredCount = kuaile8SingleRequiredCount();
    m_p4SingleWidget->setVisible(single);
    m_p4GridWidget->setVisible(!single);
    if (m_p4QuantityWidget) {
        m_p4QuantityWidget->setVisible(single);
    }
    m_p4TitleLabel->setVisible(false);
    m_p4TitleEdit->setVisible(false);

    if (m_p4Spin && m_p4NumGrid && m_p4QuantityLayout) {
        if (single) {
            if (m_p4Spin->parentWidget() == m_p4GridWidget) {
                m_p4NumGrid->removeWidget(m_p4Spin);
                m_p4QuantityLayout->addWidget(m_p4Spin);
            }
        } else if (m_p4Spin->parentWidget() == m_p4QuantityWidget) {
            m_p4QuantityLayout->removeWidget(m_p4Spin);
            m_p4NumGrid->addWidget(m_p4Spin, 2, 8);
        }
    }

    for (int i = 0; i < m_p4SingleEdits.size(); ++i) {
        m_p4SingleEdits.at(i)->setVisible(i < requiredCount);
    }
    for (int i = 0; i < m_p4SinglePlusLabels.size(); ++i) {
        m_p4SinglePlusLabels.at(i)->setVisible(single && i < requiredCount - 1);
    }
}

QString MainWindow::panel0ValidationError() const
{
    const QString play = m_playCombo ? m_playCombo->currentText() : QString();
    int requiredCount = 3;
    if (play == "1D") {
        requiredCount = 1;
    } else if (play == "2D") {
        requiredCount = 2;
    }

    for (int row = 0; row < 5; ++row) {
        int filledCount = 0;
        for (int col = 0; col < 3; ++col) {
            if (!m_p0Edits.at(row * 3 + col)->text().trimmed().isEmpty()) {
                ++filledCount;
            }
        }

        if (filledCount > 0 && filledCount != requiredCount) {
            return QString("%1 第 %2 行需要填写 %3 个号码。")
                .arg(play)
                .arg(row + 1)
                .arg(requiredCount);
        }
        if (filledCount == requiredCount && m_p0Spins.at(row)->value() <= 0) {
            return QString("%1 第 %2 行数量不能为 0。")
                .arg(play)
                .arg(row + 1);
        }
    }
    return QString();
}

void MainWindow::applyDrawNotice(const QJsonDocument &document)
{
    const QJsonObject root = document.object();
    const QJsonArray result = root.value("result").toArray();
    if (result.isEmpty()) {
        setStatus("开奖号更新失败: 返回数据为空");
        return;
    }

    const QJsonObject first = result.first().toObject();
    const QString currentIssue = first.value("code").toString().trimmed();
    QString red = first.value("red").toString().trimmed();
    if (currentIssue.isEmpty() || red.isEmpty()) {
        setStatus("开奖号更新失败: 缺少期号或开奖号");
        return;
    }

    red.replace(',', ' ');
    m_drawNumberEdit->setText(QString("第%1期开奖号： %2").arg(currentIssue, red));

    bool ok = false;
    const int nextIssue = currentIssue.toInt(&ok) + 1;
    const QString nextIssueText = ok ? QString::number(nextIssue) : currentIssue;
    m_saleIssueEdit->setText(nextIssueText);
    m_salePeriodEdit->setText(nextSalePeriodToken(nextIssueText));
    setStatus("开奖号已更新");
}

void MainWindow::applyUserData(const QJsonObject &data)
{
    const QString userId = data.value("zhanghao_id").toVariant().toString();
    const QString notes = data.value("notes").toString();
    const QString address = data.value("address").toString();
    const QString tip = data.value("tishi").toString();

    if (!userId.isEmpty()) {
        m_userIdEdit->setText(userId);
    }
    if (!notes.isEmpty()) {
        m_userNoteEdit->setText(notes);
    }
    if (!address.isEmpty()) {
        m_addressEdit->setText(address);
    }
    if (!tip.isEmpty()) {
        setStatus("提示: " + tip);
    } else {
        setStatus("用户信息已更新");
    }
}

void MainWindow::refreshVerificationCode()
{
    if (m_verificationCodeEdit) {
        m_verificationCodeEdit->setText(randomHexGroups({8, 8, 8, 8}));
    }
    if (m_serialEdit) {
        m_serialEdit->setText(randomHexGroups({4, 4, 4, 4, 4, 4, 4}));
    }
}

TicketPrintData MainWindow::collectTicketData() const
{
    TicketPrintData data;
    data.saleIssue        = m_saleIssueEdit->text().trimmed();
    data.flowSerial       = currentFlowSerial();
    data.saleNumber       = m_serialEdit->text();
    data.saleTime         = m_saleTimeEdit->text();
    data.drawNumber       = m_drawNumberEdit->text();
    data.verificationCode = m_verificationCodeEdit->text();
    data.address          = m_addressEdit->text();
    data.playType         = m_playCombo->currentText();
    data.multiplier       = m_priceEdit->text();
    data.activity         = m_activityEdit->text();
    data.printerName      = m_printerCombo ? m_printerCombo->currentText() : QString();
    data.width            = m_widthSpin->value();
    data.rightOffset      = m_rightOffsetSpin->value();
    data.topOffset        = m_topOffsetSpin->value();

    switch (m_activePanel) {
    case 0:
        for (int row = 0; row < 5; ++row) {
            QStringList parts;
            for (int col = 0; col < 3; ++col) {
                const QString v = m_p0Edits.at(row * 3 + col)->text().trimmed();
                if (!v.isEmpty()) parts.append(v);
            }
            if (!parts.isEmpty())
                data.numbers.append(parts.join(" ") + "  数量 " + QString::number(m_p0Spins.at(row)->value()));
        }
        break;
    case 1: {
        QStringList selected;
        for (QLineEdit *edit : m_p1Edits) {
            const QString value = edit->text().trimmed();
            if (!value.isEmpty())
                selected.append(value);
        }
        if (!selected.isEmpty())
            data.numbers.append(selected.join(" ") + "  数量 " + QString::number(m_p1Spin->value()));
        break;
    }
    case 2: {
        const QStringList pos = {"百位", "十位", "个位"};
        for (int row = 0; row < 3; ++row) {
            QStringList sel;
            for (int col = 0; col < 10; ++col) {
                if (!m_p2Edits.at(row * 10 + col)->text().trimmed().isEmpty())
                    sel.append(QString::number(col));
            }
            if (!sel.isEmpty())
                data.numbers.append(pos.at(row) + ":" + sel.join(" "));
        }
        if (!data.numbers.isEmpty())
            data.numbers.append("数量 " + QString::number(m_p2Spin->value()));
        break;
    }
    case 3: {
        QStringList dan;
        for (QLineEdit *e : m_p3DanEdits) if (!e->text().trimmed().isEmpty()) dan.append(e->text().trimmed());
        QStringList tuo;
        for (QLineEdit *e : m_p3TuoEdits) if (!e->text().trimmed().isEmpty()) tuo.append(e->text().trimmed());
        if (!dan.isEmpty() || !tuo.isEmpty()) {
            data.numbers.append("胆:" + dan.join(" ") + "  拖:" + tuo.join(" ")
                + "  数量 " + QString::number(m_p3Spin->value()));
        }
        break;
    }
    case 4: {
        QStringList nums;
        const QList<QLineEdit *> edits = isKuaile8SinglePlay() ? m_p4SingleEdits : m_p4Edits;
        for (QLineEdit *e : edits) if (!e->text().trimmed().isEmpty()) nums.append(e->text().trimmed());
        if (!nums.isEmpty())
            data.numbers.append(nums.join(" ") + "  数量 " + QString::number(m_p4Spin->value()));
        break;
    }
    }

    return data;
}

QString MainWindow::currentFlowSerial() const
{
    const QString today = QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"));
    if (m_settings.value(QStringLiteral("流水号日期")) != today) {
        return QStringLiteral("1");
    }

    const QString stored = m_settings.value(QStringLiteral("流水号")).trimmed();
    if (stored.isEmpty()) {
        return QStringLiteral("1");
    }

    bool ok = false;
    const int value = stored.toInt(&ok);
    return ok && value > 0 ? QString::number(value) : QStringLiteral("1");
}

void MainWindow::advanceFlowSerialAfterPrint()
{
    const QString today = QDate::currentDate().toString(QStringLiteral("yyyy-MM-dd"));
    bool ok = false;
    int next = currentFlowSerial().toInt(&ok);
    if (!ok || next <= 0) {
        next = 1;
    }
    m_settings.setValue(QStringLiteral("流水号日期"), today);
    m_settings.setValue(QStringLiteral("流水号"), QString::number(next + 1));
}

void MainWindow::loadSettings()
{
    if (m_printerCombo) {
        const QString printerName = m_settings.value("打印机名称");
        const int index = printerName.isEmpty() ? -1 : m_printerCombo->findText(printerName);
        if (index >= 0) {
            m_printerCombo->setCurrentIndex(index);
        }
    }
    m_widthSpin->setValue(m_settings.intValue("打印宽度", 803));
    m_rightOffsetSpin->setValue(m_settings.intValue("打印右偏移", 30));
    m_topOffsetSpin->setValue(m_settings.intValue("打印顶偏移", 0));
    m_activityEdit->setText(m_settings.value("活动"));
    if (m_addressEdit)
        m_addressEdit->setText(m_settings.value("地址"));
}

void MainWindow::setStatus(const QString &msg)
{
    statusBar()->showMessage(msg, 5000);
}

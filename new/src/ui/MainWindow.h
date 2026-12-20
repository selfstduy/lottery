#pragma once

#include <QMainWindow>
#include <QList>

#include "db/SettingsRepository.h"
#include "net/ApiClient.h"
#include "print/TicketData.h"

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QNetworkAccessManager;
class QPlainTextEdit;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QDialog;

class DatabaseManager;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(DatabaseManager &databaseManager, QWidget *parent = nullptr);

private slots:
    void saveSettings();
    void previewTicket();
    void printTicket();
    void switchPanel(int panelIndex);
    void refreshTicketPrice();
    void refreshTicketMetadata();
    void loginAccount();
    void queryUser();
    void joinGroupPurchase();
    void showPrintHistoryWindow();
    void handleApiResponse(const QString &endpoint, const ApiResponse &response);

private:
    QWidget *createPrintTab();

    QWidget *buildPanel0();
    QWidget *buildPanel1();
    QWidget *buildPanel2();
    QWidget *buildPanel3();
    QWidget *buildPanel4();

    QVariantMap commonApiFields() const;
    TicketPrintData collectTicketData() const;
    QVariantMap saveAddressFields() const;
    QVariantMap printUploadFields() const;
    QVariantMap groupPurchaseFields(int shareCount) const;
    QStringList flatNumberData() const;
    QStringList currentGroupPurchaseNumbers() const;
    int currentStakeCount() const;
    int panel1StakeCount() const;
    QString panel1ValidationError() const;
    int panel3StakeCount() const;
    QString panel3ValidationError() const;
    bool isKuaile8SinglePlay() const;
    int kuaile8SingleRequiredCount() const;
    int kuaile8FushiRequiredCount() const;
    QString panel4ValidationError() const;
    void updateKuaile8PanelMode();
    int currentCompensationAmount() const;
    QList<QJsonObject> responseRecords(const QJsonDocument &document) const;
    int panel0StakeCount() const;
    QString panel0ValidationError() const;
    void applyDrawNotice(const QJsonDocument &document);
    void applyUserData(const QJsonObject &data);
    void refreshVerificationCode();
    void loadSettings();
    QString currentFlowSerial() const;
    void advanceFlowSerialAfterPrint();
    void setStatus(const QString &msg);
    void clearCurrentPanel();

    SettingsRepository m_settings;
    ApiClient m_apiClient;
    QNetworkAccessManager *m_drawNetwork = nullptr;

    QStackedWidget *m_inputStack = nullptr;
    QComboBox    *m_playCombo   = nullptr;
    int           m_activePanel = 0;

    // shared top controls
    QLineEdit *m_userIdEdit       = nullptr;
    QLineEdit *m_userNoteEdit     = nullptr;
    QComboBox *m_printerCombo     = nullptr;
    QSpinBox  *m_widthSpin        = nullptr;
    QSpinBox  *m_rightOffsetSpin  = nullptr;
    QSpinBox  *m_topOffsetSpin    = nullptr;
    QLineEdit *m_serialEdit       = nullptr;
    QCheckBox *m_quantityDefaultCheck = nullptr;
    QCheckBox *m_clearPlayCheck   = nullptr;
    QLineEdit *m_activityEdit     = nullptr;

    // shared bottom controls
    QLineEdit *m_priceEdit        = nullptr;
    QLineEdit *m_drawNumberEdit   = nullptr;
    QCheckBox *m_redeemCheck      = nullptr;
    QLineEdit *m_saleIssueEdit    = nullptr;
    QLineEdit *m_salePeriodEdit   = nullptr;
    QLineEdit *m_saleTimeEdit     = nullptr;
    QCheckBox *m_autoTimeCheck    = nullptr;
    QLineEdit *m_verificationCodeEdit = nullptr;
    QLineEdit *m_addressEdit      = nullptr;

    // panel 0: 3D单选/组选/2D  5 rows × (3 edits + 1 spin)
    QList<QLineEdit *> m_p0Edits;   // 15 items  [row*3+col]
    QList<QSpinBox *>  m_p0Spins;   // 5  items

    // panel 1: 3D组选复式  10 edits + 1 spin
    QList<QLineEdit *> m_p1Edits;   // 10 items
    QSpinBox *m_p1Spin = nullptr;

    // panel 2: 3D复式  30 edits (百*10 + 十*10 + 个*10) + 1 spin
    QList<QLineEdit *> m_p2Edits;   // 30 items
    QSpinBox *m_p2Spin = nullptr;

    // panel 3: 3D胆拖  2 胆 + 9 拖 + 1 spin
    QList<QLineEdit *> m_p3DanEdits;  // 2
    QList<QLineEdit *> m_p3TuoEdits;  // 9
    QSpinBox *m_p3Spin = nullptr;

    // panel 4: 快乐8复式  single/fushi edits + 1 spin
    QLabel *m_p4TitleLabel = nullptr;
    QLineEdit *m_p4TitleEdit = nullptr;
    QWidget *m_p4SingleWidget = nullptr;
    QWidget *m_p4GridWidget = nullptr;
    QWidget *m_p4QuantityWidget = nullptr;
    QGridLayout *m_p4NumGrid = nullptr;
    QHBoxLayout *m_p4QuantityLayout = nullptr;
    QList<QLineEdit *> m_p4SingleEdits; // 4 items for 选一/二/三/四单式
    QList<QLabel *> m_p4SinglePlusLabels;
    QList<QLineEdit *> m_p4Edits;   // 11 items for 选二/三/四/五复式
    QSpinBox *m_p4Spin = nullptr;
};

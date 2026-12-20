#pragma once

#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>

struct ApiResponse
{
    bool networkOk = false;
    int httpStatus = 0;
    QByteArray rawBody;
    QJsonDocument json;
    QString status;
    QString message;
    QString error;
};

Q_DECLARE_METATYPE(ApiResponse)

class ApiClient : public QObject
{
    Q_OBJECT

public:
    explicit ApiClient(QObject *parent = nullptr);

    void setBaseUrl(const QString &baseUrl);
    QString baseUrl() const;

    QNetworkReply *post(const QString &endpoint, const QVariantMap &fields);
    QStringList coreEndpoints() const;
    static ApiResponse parseReply(QNetworkReply *reply, const QByteArray &body);

signals:
    void responseReady(const QString &endpoint, const ApiResponse &response);

private:
    QUrl endpointUrl(const QString &endpoint) const;
    static QByteArray encodeForm(const QVariantMap &fields);

    QNetworkAccessManager m_manager;
    QString m_baseUrl;
};

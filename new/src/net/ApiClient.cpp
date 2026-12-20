#include "net/ApiClient.h"

#include <QCryptographicHash>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QVariant>
#include <QtGlobal>

namespace {
const char kBackendBaseUrl[] = "http://127.0.0.1:8000/ASA";
// secret = MD5(Machine_code + banben + timestamp + global_type + SECRET_KEY)
} // namespace

ApiClient::ApiClient(QObject *parent)
    : QObject(parent)
    , m_baseUrl(qEnvironmentVariable("PRINTER_API_URL", QString::fromLatin1(kBackendBaseUrl)))
{
}

void ApiClient::setBaseUrl(const QString &baseUrl)
{
    m_baseUrl = baseUrl.trimmed();
}

QString ApiClient::baseUrl() const
{
    return m_baseUrl;
}

QStringList ApiClient::coreEndpoints() const
{
    return {
        "/zhanghao_denglu.php",
        "/chaxunyonghu.php",
        "/baocundizhi.php",
        "/huoqulishiliebiao.php",
        "/dayinhemai.php",
        "/zuixin_dayin.php",
        "/tongji.php",
        "/hemaifuzhi.php",
        "/hemaikehuliebiao.php",
        "/hemaishanchu.php",
        "/gaojichaxun.php",
        "/gaojitongji.php",
        "/yujingchaxun.php",
        "/piliangchaid.php",
        "/zuixin_hemaijiagou.php",
        "/zuixin_hemaishanchurenyuan.php",
        "/zuixin_paoshouzhushu.php",
        "/zuixin_shanchulishi.php"
    };
}

QNetworkReply *ApiClient::post(const QString &endpoint, const QVariantMap &fields)
{
    QVariantMap finalFields = fields;
    if (finalFields.contains("Machine_code")) {
        const QString payload = finalFields.value("Machine_code").toString()
            + finalFields.value("banben").toString()
            + finalFields.value("timestamp").toString()
            + finalFields.value("global_type").toString()
            + qEnvironmentVariable("PRINTER_CLIENT_SECRET");
        finalFields.insert("secret", QString::fromLatin1(
            QCryptographicHash::hash(payload.toUtf8(), QCryptographicHash::Md5).toHex()));
    }

    QNetworkRequest request(endpointUrl(endpoint));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    request.setHeader(QNetworkRequest::UserAgentHeader, "ASA-Clean-Client/0.1");

    QNetworkReply *reply = m_manager.post(request, encodeForm(finalFields));
    connect(reply, &QNetworkReply::finished, this, [this, reply, endpoint]() {
        const QByteArray body = reply->readAll();
        const ApiResponse response = parseReply(reply, body);
        emit responseReady(endpoint, response);
        reply->deleteLater();
    });
    return reply;
}

ApiResponse ApiClient::parseReply(QNetworkReply *reply, const QByteArray &body)
{
    ApiResponse response;
    response.networkOk = reply->error() == QNetworkReply::NoError;
    response.httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    response.rawBody = body;

    if (!response.networkOk) {
        response.error = reply->errorString();
    }

    QJsonParseError parseError;
    response.json = QJsonDocument::fromJson(body, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        if (response.error.isEmpty()) {
            response.error = parseError.errorString();
        }
        return response;
    }

    if (response.json.isObject()) {
        const QJsonObject object = response.json.object();
        response.status = object.value("status").toVariant().toString();
        response.message = object.value("msg").toString();
        if (response.message.isEmpty()) {
            response.message = object.value("message").toString();
        }
    }

    return response;
}

QUrl ApiClient::endpointUrl(const QString &endpoint) const
{
    QString base = m_baseUrl;
    while (base.endsWith('/')) {
        base.chop(1);
    }

    QString path = endpoint;
    if (!path.startsWith('/')) {
        path.prepend('/');
    }

    return QUrl(base + path);
}

QByteArray ApiClient::encodeForm(const QVariantMap &fields)
{
    QUrlQuery query;
    for (auto it = fields.cbegin(); it != fields.cend(); ++it) {
        query.addQueryItem(it.key(), it.value().toString());
    }
    return query.query(QUrl::FullyEncoded).toUtf8();
}
